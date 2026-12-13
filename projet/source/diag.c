#include "group.h"
#include <unistd.h>
#include "diag.h"
#include "port_signals.h"
#include "port_threads.h"
#include "port_memory.h"
#include <stdalign.h>
#include <stdarg.h>
#include <errno.h>
#include <stdatomic.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

enum { MAX_THREADS=96 };
typedef struct {
    atomic_int used;
    uintptr_t entry;
    char name[16];
    const char *_Atomic wait;
    const void *_Atomic object;
    _Atomic int64_t since;
    unsigned index;
} DiagThread;

static FILE *_Atomic out;
static uintptr_t unity_base;
static pthread_mutex_t log_lock=PTHREAD_MUTEX_INITIALIZER;
static DiagThread threads[MAX_THREADS];
static _Thread_local DiagThread *self;
static atomic_uint frame_count, swap_count;

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return (int64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;
}

/* boot.log is fully buffered: writes reach the SD card at most every 200 ms
 * (and from the watchdog), not once per line. A crash still writes the
 * pending bytes first (see the exception handler). */
static atomic_llong last_flush;
int diag_verbose;
void diag_flush(FILE *f) {
    if (!f) return;
    if (!diag_verbose && atomic_load(&frame_count)>=3) return;   /* quiet: no writes while playing */
    int64_t now=now_ms();
    /* SD card wear: every 200 ms while booting (a hang must leave its last
     * lines), then every 10 s from the first frames on (0.55 kept 200 ms for
     * 150 frames and the menu stuttered: D-pad lag right after launch). A crash still writes the
     * pending buffer (__libnx_exception_handler), and so do the exits. */
    int64_t every=atomic_load(&frame_count)<3 ? 1000 : 10000;   /* boot: once a second (the watchdog calls this every 250 ms) */
    if (now-atomic_load(&last_flush)<every) return;
    atomic_store(&last_flush,now);
    int saved=errno;
    fflush(f);
    errno=saved;
}
void diag_mark(FILE *f,const char *stage) {
    static int64_t t0;
    int64_t now=now_ms();
    if (!t0) t0=now;
    if (f) fprintf(f,"BOOT_MS stage=%s ms=%lld\n",stage,(long long)(now-t0));   /* written by the next flush */
}
void diag_log(const char *fmt,...) {
    FILE *f=atomic_load(&out);
    if (!f) return;
    int saved=errno; /* logging must never change what the guest reads */
    va_list ap;
    va_start(ap,fmt);
    pthread_mutex_lock(&log_lock);
    vfprintf(f,fmt,ap);
    fputc('\n',f);
    pthread_mutex_unlock(&log_lock);
    diag_flush(f);
    va_end(ap);
    errno=saved;
}

static DiagThread *claim(uintptr_t entry) {
    for (unsigned i=0;i<MAX_THREADS;++i) {
        int expected=0;
        if (atomic_compare_exchange_strong(&threads[i].used,&expected,1)) {
            DiagThread *t=threads+i;
            t->entry=entry; t->name[0]=0; t->index=i;
            atomic_store(&t->wait,NULL); atomic_store(&t->since,now_ms());
            return t;
        }
    }
    return NULL;
}
void diag_thread_begin(uintptr_t entry) {
    self=claim(entry);
    if (self && entry) {
        if (unity_base && entry>=unity_base && entry<unity_base+0x2000000)
            diag_log("THREAD_START slot=%u unity_off=0x%lx",self->index,(unsigned long)(entry-unity_base));
        else diag_log("THREAD_START slot=%u entry=0x%lx",self->index,(unsigned long)entry);
    }
}
void diag_thread_end(void) {
    if (!self) return;
    diag_log("THREAD_END slot=%u name=%s",self->index,self->name[0] ? self->name : "?");
    atomic_store(&self->used,0);
    self=NULL;
}
void diag_thread_name(const char *name) {
    if (!self) self=claim(0);
    if (!self || !name) return;
    strncpy(self->name,name,sizeof(self->name)-1);
    self->name[sizeof(self->name)-1]=0;
    diag_log("THREAD_NAME slot=%u name=%s",self->index,self->name);
}
void diag_wait_enter(const char *what,const void *object) {
    if (!self) return;
    atomic_store(&self->object,object);
    atomic_store(&self->since,now_ms());
    atomic_store(&self->wait,what);
}
void diag_wait_leave(void) {
    if (self) atomic_store(&self->wait,NULL);
}
void diag_frame(unsigned frames,unsigned swaps) {
    atomic_store(&frame_count,frames);
    atomic_store(&swap_count,swaps);
}

__attribute__((unused)) static void dump_threads(int64_t now) {
    for (unsigned i=0;i<MAX_THREADS;++i) {
        DiagThread *t=threads+i;
        if (!atomic_load(&t->used)) continue;
        const char *w=atomic_load(&t->wait);
        uintptr_t e=t->entry;
        unsigned long off=unity_base && e>=unity_base ? (unsigned long)(e-unity_base) : (unsigned long)e;
        diag_log("WATCHDOG_THREAD slot=%u name=%s entry=%s0x%lx state=%s object=%p for_ms=%lld",
                 i,t->name[0] ? t->name : "?",unity_base && e>=unity_base ? "unity+" : "",off,
                 w ? w : "running",atomic_load(&t->object),
                 (long long)(w ? now-atomic_load(&t->since) : 0));
    }
}

#ifdef __SWITCH__
static void *watchdog(void *arg) {
    (void)arg;
    PadState pad;
    padInitializeAny(&pad);
    unsigned last=atomic_load(&frame_count);
    int64_t changed=now_ms(), last_dump=0, last_beat=now_ms();
    for (;;) {
        svcSleepThread(250000000ULL);
        {   /* push buffered log lines to the SD card */
            FILE *f=atomic_load(&out);
            if (f && !pthread_mutex_trylock(&log_lock)) { diag_flush(f); pthread_mutex_unlock(&log_lock); }
        }
        padUpdate(&pad);
        u64 held=padGetButtons(&pad);
        int64_t now=now_ms();
        unsigned f=atomic_load(&frame_count);
        if (f!=last) { last=f; changed=now; }
        if ((held & HidNpadButton_Plus) && (held & HidNpadButton_Minus)) {
            diag_log("WATCHDOG_USER_EXIT frames=%u swaps=%u",f,atomic_load(&swap_count));
            dump_threads(now);
            FILE *file=atomic_load(&out);
            if (file) fflush(file);
            svcExitProcess();
        }
        if (now-changed>=2000 && now-last_dump>=5000) {
            last_dump=now;
            diag_log("WATCHDOG_STALL frames=%u swaps=%u stalled_ms=%lld",f,atomic_load(&swap_count),
                     (long long)(now-changed));
            dump_threads(now);
        }
        if (now-last_beat>=(f<150 ? 10000 : 60000)) {
            last_beat=now;
            unsigned kills=0,delivered=0,known=0;
            psig_stats(&kills,&delivered,&known);
            diag_log("WATCHDOG_ALIVE frames=%u swaps=%u mapped=0x%zx signals=%u delivered=%u threads=%u",
                     f,atomic_load(&swap_count),portMappedBytes(),kills,delivered,known);
        }
    }
    return NULL;
}
#endif

#ifdef __SWITCH__
/* Crash report written into boot.log by the faulting thread itself, with
 * libunity offsets, then the process ends (libnx user exception handler). */
alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size=sizeof(__nx_exception_stack);
static void where(char *out,size_t n,uint64_t a) {
    if (unity_base && a>=unity_base && a<unity_base+0x2000000) { snprintf(out,n,"unity+0x%lx",(unsigned long)(a-unity_base)); return; }
    /* Other game libraries (libil2cpp.so...), by their program headers. */
    PortDlInfo info;
    if (a && portDlAddr((const void *)(uintptr_t)a,&info) && info.path) {
        const char *name=strncmp(info.path,"lib",3) ? info.path : info.path+3;
        snprintf(out,n,"%.12s+0x%lx",name,(unsigned long)(a-(uintptr_t)info.base));
        return;
    }
    snprintf(out,n,"0x%lx",(unsigned long)a);
}
/* Written with write(2) on the log's descriptor: no stdio or port lock,
 * which the crashing thread may already hold. */
static void crash_line(int fd,const char *fmt,...) {
    char line[256];
    va_list ap; va_start(ap,fmt);
    int n=vsnprintf(line,sizeof(line),fmt,ap);
    va_end(ap);
    if (n<0) return;
    if (n>=(int)sizeof(line)) n=sizeof(line)-1;
    write(fd,line,(size_t)n);
}
void __libnx_exception_handler(ThreadExceptionDump *ctx) {
    FILE *f=atomic_load(&out);
    if (f) {
        int fd=fileno(f);
        /* Pending buffered lines first, straight from newlib's FILE buffer. */
        if (f->_bf._base && f->_p>f->_bf._base) {
            write(fd,f->_bf._base,(size_t)(f->_p-f->_bf._base));
            f->_w+=(int)(f->_p-f->_bf._base);
            f->_p=f->_bf._base;
        }
        char pc[40],lr[40],far[40];
        where(pc,sizeof(pc),ctx->pc.x); where(lr,sizeof(lr),ctx->lr.x); where(far,sizeof(far),ctx->far.x);
        crash_line(fd,"\nCRASH desc=0x%x thread=%s pc=%s lr=%s far=%s esr=0x%x sp=0x%lx\n",ctx->error_desc,
                self && self->name[0] ? self->name : "?",pc,lr,far,ctx->esr,(unsigned long)ctx->sp.x);
        for (int i=0;i<29;i+=4) {
            char regs[200]; int used=snprintf(regs,sizeof(regs),"CRASH_REGS");
            for (int j=i;j<i+4 && j<29 && used<(int)sizeof(regs);++j)
                used+=snprintf(regs+used,sizeof(regs)-(size_t)used," x%d=0x%lx",j,(unsigned long)ctx->cpu_gprs[j].x);
            crash_line(fd,"%s\n",regs);
        }
        /* Frame-pointer chain: return addresses of the callers. */
        uint64_t fp=ctx->fp.x;
        for (int depth=0;depth<16 && fp && !(fp&7);++depth) {
            MemoryInfo info; u32 page;
            if (R_FAILED(svcQueryMemory(&info,&page,fp)) || !(info.perm & Perm_R) || fp+16>info.addr+info.size) break;
            uint64_t next=((uint64_t *)(uintptr_t)fp)[0], ret=((uint64_t *)(uintptr_t)fp)[1];
            char r[40]; where(r,sizeof(r),ret);
            crash_line(fd,"CRASH_FRAME %d %s\n",depth,r);
            if (next<=fp) break;
            fp=next;
        }
        /* Code addresses found on the stack: callers even when x29 is not a
         * frame pointer (optimised Unity code reuses it). */
        {
            uint64_t sp=ctx->sp.x; int shown=0;
            MemoryInfo info; u32 page;
            if (R_SUCCEEDED(svcQueryMemory(&info,&page,sp)) && (info.perm & Perm_R))
                for (uint64_t a=sp;a+8<=info.addr+info.size && a<sp+0x800 && shown<16;a+=8) {
                    uint64_t v=*(uint64_t *)(uintptr_t)a;
                    MemoryInfo ci; u32 cp;
                    if (v<0x1000 || (v&3) || R_FAILED(svcQueryMemory(&ci,&cp,v)) || !(ci.perm & Perm_X)) continue;
                    char r[40]; where(r,sizeof(r),v);
                    crash_line(fd,"CRASH_STACK sp+0x%lx %s\n",(unsigned long)(a-sp),r);
                    ++shown;
                }
        }
        /* Memory the main registers point to. */
        static const int dump_regs[]={0,1,2,19,20,21,22};
        for (size_t k=0;k<sizeof(dump_regs)/sizeof(*dump_regs);++k) {
            uint64_t v=ctx->cpu_gprs[dump_regs[k]].x & ~7ULL;
            MemoryInfo info; u32 page;
            if (v<0x1000 || R_FAILED(svcQueryMemory(&info,&page,v)) || !(info.perm & Perm_R) || v+32>info.addr+info.size) continue;
            const uint64_t *q=(const uint64_t *)(uintptr_t)v;
            crash_line(fd,"CRASH_MEM x%d=0x%lx: %016lx %016lx %016lx %016lx\n",dump_regs[k],(unsigned long)v,
                       (unsigned long)q[0],(unsigned long)q[1],(unsigned long)q[2],(unsigned long)q[3]);
        }
        crash_line(fd,"CRASH_END\n");
    }
    svcExitProcess();
}
#endif

void diag_start(FILE *log,uintptr_t base) {
    unity_base=base;
    atomic_store(&out,log);
    if (!self) { self=claim(0); if (self) strcpy(self->name,"main"); }
    diag_log("DIAG_START unity_base=0x%lx",(unsigned long)base);
#ifdef __SWITCH__
    static int started;
    if (started) return;
    started=1;
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a,0x10000);
    if (pthread_create(&t,&a,watchdog,NULL)) diag_log("WATCHDOG_START_FAILED");
    else pthread_detach(t);
    pthread_attr_destroy(&a);
#endif
}

/* Start-up checks of the primitives Unity's threads rely on. */
long portSyscall(long,...);
static atomic_int futex_word;
static atomic_int futex_woken;
__attribute__((unused)) static uintptr_t seen_guard;
static void *futex_waiter(void *arg) {
    (void)arg;
#ifdef __SWITCH__
    uintptr_t tp;
    __asm__ volatile ("mrs %0,tpidr_el0":"=r"(tp));
    seen_guard=tp ? ((uintptr_t *)tp)[5] : 0;
#endif
    while (atomic_load(&futex_word)==0) portSyscall(98,&futex_word,128,0,NULL,NULL,0);
    atomic_store(&futex_woken,1);
    return NULL;
}
int diag_self_test(void) {
    int ok=1;
    /* A wait on a changed value must return at once with EAGAIN. */
    atomic_store(&futex_word,5);
    long rc=portSyscall(98,&futex_word,128,4,NULL,NULL,0);
    ok&=rc==-1;
    /* A timed wait must time out. */
    struct timespec ts={0,20000000};
    int64_t t0=now_ms();
    rc=portSyscall(98,&futex_word,128,5,&ts,NULL,0);
    int64_t waited=now_ms()-t0;
    ok&=rc==-1 && waited>=15;
    /* A guest thread blocked in FUTEX_WAIT must be woken by FUTEX_WAKE. */
    atomic_store(&futex_word,0);
    uintptr_t th=0;
    int created=!portCreate(&th,NULL,futex_waiter,NULL);
    ok&=created;
    if (created) {
        struct timespec pause={0,30000000};
        nanosleep(&pause,NULL);
        atomic_store(&futex_word,1);
        portSyscall(98,&futex_word,129,1,NULL,NULL,0);
        pthread_join((pthread_t)th,NULL);
        ok&=atomic_load(&futex_woken)==1;
    }
#ifdef __SWITCH__
    int tls_ok=created && seen_guard==portGuestGuard() && seen_guard!=0;
#else
    int tls_ok=1;
#endif
    diag_log("SELF_TEST futex=%d timed_wait_ms=%lld guest_thread_tls=%d passed=%d",
             ok,(long long)waited,tls_ok,ok && tls_ok);
    return ok && tls_ok ? 0 : 1;
}
