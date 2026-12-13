#include "mobile_loop.h"
#include "port_signals.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <pthread.h>
#include <poll.h>
#include <time.h>
#include <errno.h>
int portPoll(struct pollfd *,unsigned,int);
typedef struct Watch {
    int fd,id,events;
    uint64_t generation;
    MobileFdCallback callback;
    void *data;
    struct Watch *next;
} Watch;
typedef struct Frame {
    MobileFrameCallback callback;
    void *data;
    struct Frame *next;
} Frame;
struct MobileLoop {
    atomic_uint refs;
    pthread_mutex_t lock;
    int allow_ids,wake;
    uint64_t generation;
    Watch *watches;
    Frame *first,*last;
    int64_t frame_time;
};
static pthread_key_t key;
static pthread_once_t once=PTHREAD_ONCE_INIT;
static int key_error;
static void drop(void *l) { ALooper_release(l); }
static void make_key(void) { key_error=pthread_key_create(&key,drop); }
static int64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (int64_t)t.tv_sec*1000000000+t.tv_nsec;
}
MobileLoop *ALooper_forThread(void) {
    pthread_once(&once,make_key);
    return key_error ? NULL : pthread_getspecific(key);
}
MobileLoop *ALooper_prepare(int opts) {
    MobileLoop *l=ALooper_forThread();
    if (l || key_error) return l;
    l=calloc(1,sizeof(*l));
    if (!l) return NULL;
    if (pthread_mutex_init(&l->lock,NULL)) { free(l); return NULL; }
    atomic_init(&l->refs,1);
    l->allow_ids=opts&1;
    if (pthread_setspecific(key,l)) { ALooper_release(l); return NULL; }
    return l;
}
void ALooper_acquire(MobileLoop *l) { if (l) atomic_fetch_add(&l->refs,1); }
void ALooper_release(MobileLoop *l) {
    if (!l || atomic_fetch_sub(&l->refs,1)!=1) return;
    while (l->watches) { Watch *w=l->watches; l->watches=w->next; free(w); }
    while (l->first) { Frame *f=l->first; l->first=f->next; free(f); }
    pthread_mutex_destroy(&l->lock);
    free(l);
}
void ALooper_wake(MobileLoop *l) {
    if (l) { pthread_mutex_lock(&l->lock); l->wake=1; pthread_mutex_unlock(&l->lock); }
}
static Watch **find_watch(MobileLoop *l,int fd) {
    Watch **p=&l->watches;
    while (*p && (*p)->fd!=fd) p=&(*p)->next;
    return p;
}
int ALooper_addFd(MobileLoop *l,int fd,int id,int events,MobileFdCallback cb,void *data) {
    if (!l || fd<0 || (!cb && (id<0 || !l->allow_ids))) return -1;
    pthread_mutex_lock(&l->lock);
    Watch **p=find_watch(l,fd);
    if (!*p) *p=calloc(1,sizeof(**p));
    int ok=*p!=NULL;
    if (ok) **p=(Watch){fd,id,events,++l->generation,cb,data,(*p)->next};
    pthread_mutex_unlock(&l->lock);
    return ok ? 1 : -1;
}
int ALooper_removeFd(MobileLoop *l,int fd) {
    if (!l) return -1;
    pthread_mutex_lock(&l->lock);
    Watch **p=find_watch(l,fd);
    int existed=*p!=NULL;
    if (*p) { Watch *old=*p; *p=old->next; free(old); }
    pthread_mutex_unlock(&l->lock);
    return existed;
}
MobileLoop *AChoreographer_getInstance(void) { return ALooper_forThread(); }
void AChoreographer_postFrameCallback64(MobileLoop *l,MobileFrameCallback cb,void *data) {
    if (!l || !cb) return;
    Frame *f=malloc(sizeof(*f));
    if (!f) return;
    *f=(Frame){cb,data,NULL};
    pthread_mutex_lock(&l->lock);
    if (l->last) l->last->next=f;
    else { l->first=f; l->frame_time=now_ns()+16666667; }
    l->last=f;
    pthread_mutex_unlock(&l->lock);
}
int ALooper_pollOnce(int ms,int *fd,int *events,void **data) {
    MobileLoop *l=ALooper_forThread();
    if (!l) return -4;
    int64_t deadline=now_ns()+(int64_t)ms*1000000;
    for (;;) {
        int64_t now=now_ns();
        pthread_mutex_lock(&l->lock);
        if (l->first && now>=l->frame_time) {
            Frame *f=l->first; l->first=l->last=NULL;
            pthread_mutex_unlock(&l->lock);
            while (f) { Frame *next=f->next; f->callback(now,f->data); free(f); f=next; }
            return -2;
        }
        if (l->wake) { l->wake=0; pthread_mutex_unlock(&l->lock); return -1; }
        for (Watch *w=l->watches;w;w=w->next) {
            /* portPoll speaks Android bits (1 in, 4 out, 8 err, 16 hup, 32 nval)
             * and also sees the port's in-process pipes. */
            struct pollfd p={w->fd,0,0};
            if (w->events&1) p.events|=1;
            if (w->events&2) p.events|=4;
            int rc=portPoll(&p,1,0);
            if (rc<0 && errno!=EINTR) continue;
            if (rc<=0) continue;
            int ready=((p.revents&1)?1:0)|((p.revents&4)?2:0)|
                ((p.revents&8)?4:0)|((p.revents&16)?8:0)|((p.revents&32)?16:0);
            Watch saved=*w;
            pthread_mutex_unlock(&l->lock);
            if (!saved.callback) {
                if (fd) *fd=saved.fd;
                if (events) *events=ready;
                if (data) *data=saved.data;
                return saved.id;
            }
            if (!saved.callback(saved.fd,ready,saved.data)) {
                pthread_mutex_lock(&l->lock);
                Watch **owner=find_watch(l,saved.fd);
                if (*owner && (*owner)->generation==saved.generation) {
                    Watch *old=*owner; *owner=old->next; free(old);
                }
                pthread_mutex_unlock(&l->lock);
            }
            return -2;
        }
        pthread_mutex_unlock(&l->lock);
        if (ms>=0 && now>=deadline) return -3;
        psig_sleep_ns(1000000);   /* safe point: the looper lock is not held */
    }
}
