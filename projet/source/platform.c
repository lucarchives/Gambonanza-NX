#include "diag.h"
#include "port_signals.h"
#include <stdatomic.h>
#include "platform.h"
#include "final_imports.h"
#include <limits.h>
#include <stdlib.h>
#include <errno.h>
#include <stdatomic.h>
#include <pthread.h>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <pthread.h>
#endif

FILE *guest_stdin, *guest_stdout, *guest_stderr;
void platform_streams_init(void) {
    guest_stdin=(FILE *)portStandardFiles[0];
    guest_stdout=(FILE *)portStandardFiles[1];
    guest_stderr=(FILE *)portStandardFiles[2];
}

/* Android log lines (Unity's Debug.Log, IL2CPP errors) go to boot.log:
 * all warnings and errors, and the first 3000 other lines. */
int guestLogWrite(int priority,const char *tag,const char *text) {
    static atomic_uint lines;
    if (priority>=5 || atomic_fetch_add(&lines,1)<3000)
        diag_log("ALOG %c %s: %s","??VDIWEF"[priority>=0 && priority<8 ? priority : 0],tag ? tag : "",text ? text : "");
    return 1;
}
int guestLogVprint(int priority,const char *tag,const char *fmt,va_list args) {
    char text[1024];
    if (vsnprintf(text,sizeof(text),fmt,args)<0) return -1;
    return guestLogWrite(priority,tag,text);
}
int guestLogPrint(int priority,const char *tag,const char *fmt,...) {
    va_list args;
    va_start(args,fmt);
    int rc=guestLogVprint(priority,tag,fmt,args);
    va_end(args);
    return rc;
}

uintptr_t guestThreadSelf(void) {
    psig_register();   /* Boehm signals threads it learnt from pthread_self */
    return (uintptr_t)pthread_self();
}

int guestThreadEqual(uintptr_t first, uintptr_t second) {
    return first==second;
}

/* Multiplex Android keys over one platform TLS slot. The generation prevents
 * values from a deleted key from resurfacing when a slot is reused. */
enum { GUEST_KEYS = 256 };
typedef void (*KeyDestructor)(void *);
typedef struct { int key; void *value; } ThreadValue;
typedef struct { ThreadValue values[GUEST_KEYS]; } ThreadValues;
static struct { int key, active; KeyDestructor destroy; } keys[GUEST_KEYS];
static pthread_mutex_t keys_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t backing_once = PTHREAD_ONCE_INIT;
static int backing_error;
#ifdef __SWITCH__
static int backing_key;
#else
static pthread_key_t backing_key;
#endif

static ThreadValues *thread_values(void) {
#ifdef __SWITCH__
    return threadTlsGet(backing_key);
#else
    return pthread_getspecific(backing_key);
#endif
}
static int set_thread_values(ThreadValues *values) {
#ifdef __SWITCH__
    threadTlsSet(backing_key, values);
    return 0;
#else
    return pthread_setspecific(backing_key, values);
#endif
}
static void release_thread_values(void *ptr) {
    ThreadValues *values = ptr;
    set_thread_values(values);
    for (int pass = 0; pass < 4; ++pass) {
        int invoked = 0;
        for (int i = 0; i < GUEST_KEYS; ++i) {
            ThreadValue *entry = &values->values[i];
            if (!entry->value) continue;
            pthread_mutex_lock(&keys_lock);
            KeyDestructor destroy = keys[i].active && keys[i].key == entry->key ? keys[i].destroy : NULL;
            pthread_mutex_unlock(&keys_lock);
            void *value = entry->value;
            entry->value = NULL;
            if (destroy) { destroy(value); invoked = 1; }
        }
        if (!invoked) break;
    }
    set_thread_values(NULL);
    free(values);
}
static void init_backing(void) {
#ifdef __SWITCH__
    backing_key = threadTlsAlloc(release_thread_values);
    if (backing_key < 0) backing_error = EAGAIN;
#else
    backing_error = pthread_key_create(&backing_key, release_thread_values);
#endif
    for (int i = 0; i < GUEST_KEYS; ++i) keys[i].key = i + GUEST_KEYS;
}
int guestKeyCreate(int *key, KeyDestructor destructor) {
    pthread_once(&backing_once, init_backing);
    if (backing_error) return backing_error;
    pthread_mutex_lock(&keys_lock);
    int rc = EAGAIN;
    for (int i = 0; i < GUEST_KEYS; ++i) {
        if (keys[i].active || keys[i].key < 0) continue;
        keys[i].active = 1;
        keys[i].destroy = destructor;
        *key = keys[i].key;
        rc = 0;
        break;
    }
    pthread_mutex_unlock(&keys_lock);
    return rc;
}
int guestKeyDelete(int key) {
    if (key < GUEST_KEYS) return EINVAL;
    int i = key % GUEST_KEYS;
    pthread_mutex_lock(&keys_lock);
    int valid = keys[i].active && keys[i].key == key;
    if (valid) {
        keys[i].active = 0;
        keys[i].destroy = NULL;
        keys[i].key = key <= INT_MAX - GUEST_KEYS ? key + GUEST_KEYS : -1;
    }
    pthread_mutex_unlock(&keys_lock);
    return valid ? 0 : EINVAL;
}
int guestSetSpecific(int key, const void *value) {
    if (key < GUEST_KEYS) return EINVAL;
    int i = key % GUEST_KEYS;
    pthread_mutex_lock(&keys_lock);
    int valid = keys[i].active && keys[i].key == key;
    pthread_mutex_unlock(&keys_lock);
    if (!valid) return EINVAL;
    ThreadValues *v = thread_values();
    if (!v) {
        if (!value) return 0;
        v = calloc(1, sizeof(*v));
        if (!v) return ENOMEM;
        int rc = set_thread_values(v);
        if (rc) { free(v); return rc; }
    }
    v->values[i] = (ThreadValue){key, (void *)value};
    return 0;
}
void *guestGetSpecific(int key) {
    if (key < GUEST_KEYS) return NULL;
    int i = key % GUEST_KEYS;
    pthread_mutex_lock(&keys_lock);
    int valid = keys[i].active && keys[i].key == key;
    pthread_mutex_unlock(&keys_lock);
    if (!valid) return NULL;
    ThreadValues *v = thread_values();
    return v && v->values[i].key == key ? v->values[i].value : NULL;
}

typedef struct {
    int key;
    uintptr_t parent;
    int identity_ok;
    int isolated;
    atomic_int destroyed;
} TlsTest;
static void test_destructor(void *value) {
    TlsTest *test=value;
    atomic_fetch_add(&test->destroyed,1);
}
static void worker(void *arg) {
    TlsTest *test=arg;
    uintptr_t self=guestThreadSelf();
    test->identity_ok=self && guestThreadEqual(self,guestThreadSelf()) &&
        !guestThreadEqual(self,test->parent);
    test->isolated=guestGetSpecific(test->key)==NULL &&
        !guestSetSpecific(test->key,test) && guestGetSpecific(test->key)==test;
}
#ifndef __SWITCH__
static void *worker_host(void *arg) { worker(arg); return NULL; }
#endif

int platform_thread_test(FILE *log) {
    int batch[128], created = 0;
    for (; created < 128; ++created)
        if (guestKeyCreate(&batch[created], NULL)) break;
    int passed = created == 128;
    for (int i = 0; i < created; ++i)
        if (guestSetSpecific(batch[i], &batch[i])) passed = 0;
    for (int i = 0; i < created; ++i) {
        if (guestGetSpecific(batch[i]) != &batch[i]) passed = 0;
        if (guestKeyDelete(batch[i])) passed = 0;
    }
    fprintf(log, "TLS_KEY_BATCH count=%d passed=%d\n", created, passed);
    if (!passed) return 19;
    TlsTest test={.parent=guestThreadSelf()};
    if (guestKeyCreate(&test.key,test_destructor)) return 19;
    int ok=!guestSetSpecific(test.key,&test);
#ifdef __SWITCH__
    Thread t;
    Result rc=threadCreate(&t,worker,&test,NULL,0x10000,0x2c,-2);
    if (R_SUCCEEDED(rc)) {
        rc=threadStart(&t);
        if (R_SUCCEEDED(rc)) rc=threadWaitForExit(&t);
        threadClose(&t);
    }
    ok=ok && R_SUCCEEDED(rc);
#else
    pthread_t t;
    int rc=pthread_create(&t,NULL,worker_host,&test);
    if (!rc) rc=pthread_join(t,NULL);
    ok=ok && !rc;
#endif
    fprintf(log,"THREAD_IDENTITY passed=%d\n",test.parent!=0 && test.identity_ok);
    ok=ok && test.parent && test.identity_ok && test.isolated && atomic_load(&test.destroyed)==1 && guestGetSpecific(test.key)==&test;
    guestSetSpecific(test.key,NULL);
    if (guestKeyDelete(test.key)) ok=0;
    fprintf(log,"TLS_THREAD_RESULT isolated=%d destructors=%d passed=%d\n",
            test.isolated,atomic_load(&test.destroyed),ok);
    return ok ? 0 : 19;
}

#include <errno.h>
#include <stddef.h>
#include <sys/time.h>
#include <unistd.h>
_Static_assert(sizeof(time_t)==8 && sizeof(struct timespec)==16 &&
               offsetof(struct timespec,tv_nsec)==8,"Android LP64 time ABI");

int guestPageSize(void) {
#ifdef __SWITCH__
    return 0x1000;
#else
    return getpagesize();
#endif
}
int guestTimeval(GuestTimeval *value, void *zone) {
    struct timeval native;
    int rc=gettimeofday(&native,zone);
    if (!rc && value) {
        value->seconds=native.tv_sec;
        value->microseconds=native.tv_usec;
    }
    return rc;
}
static int translate_clock(int id, clockid_t *native) {
    switch (id) {
        case 0: *native=CLOCK_REALTIME; return 0;
        case 1: *native=CLOCK_MONOTONIC; return 0;
#ifdef CLOCK_PROCESS_CPUTIME_ID
        case 2: *native=CLOCK_PROCESS_CPUTIME_ID; return 0;
#endif
#ifdef CLOCK_THREAD_CPUTIME_ID
        case 3: *native=CLOCK_THREAD_CPUTIME_ID; return 0;
#endif
        default: errno=EINVAL; return -1;
    }
}
int guestClockTime(int clock, struct timespec *value) {
    clockid_t native;
    return translate_clock(clock,&native) ? -1 : clock_gettime(native,value);
}
int guestClockRes(int clock, struct timespec *value) {
    clockid_t native;
    return translate_clock(clock,&native) ? -1 : clock_getres(native,value);
}

#include <sys/socket.h>
#include <arpa/inet.h>
static int host_family(int family) {
    switch (family) {
        case 2: return AF_INET;
        case 10: return AF_INET6;
        default: errno=EAFNOSUPPORT; return -1;
    }
}
int guestInetPton(int family,const char *src,void *dst) {
    int native=host_family(family);
    return native<0 ? -1 : inet_pton(native,src,dst);
}
const char *guestInetNtop(int family,const void *src,char *dst,unsigned capacity) {
    int native=host_family(family);
    return native<0 ? NULL : inet_ntop(native,src,dst,capacity);
}
