#include "port_signals.h"
#include "final_imports.h"
#include "diag.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

/* Bionic arm64 values. */
enum { SA_SIGINFO_=4, SA_NODEFER_=0x40000000, SA_RESETHAND_=(int)0x80000000,
       L_EINVAL=22, L_ESRCH=3, L_EINTR=4, SIGABRT_=6, MAX_THREADS=192 };

typedef struct {
    _Atomic uintptr_t id;          /* pthread_self of the owner, 0 when free */
    _Atomic uint64_t pending;      /* bit sig-1 */
    _Atomic uint64_t blocked;
    _Atomic uint32_t kick;         /* bumped by psig_kill: wakes psig_suspend / psig_sleep_ns */
    void *_Atomic wait_addr;       /* futex word the owner sleeps on */
    volatile int *_Atomic attention;
} SigThread;
static SigThread threads[MAX_THREADS];
static _Thread_local SigThread *self_rec;
_Thread_local volatile int psig_attention;
_Thread_local int psig_registered;
static atomic_uint stat_kills, stat_deliveries, stat_threads;

static uint64_t bit(int sig) { return 1ULL<<(sig-1); }
static uintptr_t self_id(void) { return (uintptr_t)pthread_self(); }

/* The calling thread's record, created on first use: every thread Boehm
 * knows has called pthread_self through the port before being signalled. */
static SigThread *self(void) {
    if (self_rec) return self_rec;
    uintptr_t me=self_id();
    for (int i=0;i<MAX_THREADS;++i)
        if (atomic_load(&threads[i].id)==me) { self_rec=threads+i; break; }
    for (int i=0;!self_rec && i<MAX_THREADS;++i) {
        uintptr_t idle=0;
        if (atomic_compare_exchange_strong(&threads[i].id,&idle,me)) {
            self_rec=threads+i;
            atomic_fetch_add(&stat_threads,1);
        }
    }
    if (self_rec) {
        atomic_store(&self_rec->pending,0);
        atomic_store(&self_rec->blocked,0);
        atomic_store(&self_rec->wait_addr,NULL);
        atomic_store(&self_rec->attention,&psig_attention);
    }
    return self_rec;
}
void psig_register_slow(void) { psig_registered=self()!=NULL; }
static SigThread *find(uintptr_t id) {
    for (int i=0;i<MAX_THREADS;++i) if (atomic_load(&threads[i].id)==id) return threads+i;
    return NULL;
}
void psig_thread_end(void) {
    SigThread *r=self_rec;
    if (!r) return;
    atomic_store(&r->attention,NULL);
    atomic_store(&r->id,0);
    self_rec=NULL;
    psig_registered=0;
}

static void wake(SigThread *r) {
    volatile int *flag=atomic_load(&r->attention);
    if (flag) *flag=1;
    atomic_fetch_add(&r->kick,1);
#ifdef __SWITCH__
    svcSignalToAddress((void *)&r->kick,SignalType_Signal,0,-1);
    void *w=atomic_load(&r->wait_addr);
    if (w) svcSignalToAddress(w,SignalType_Signal,0,-1);   /* a spurious futex wake is allowed */
#endif
}

/* Runs the handler of sig on the calling thread, as the kernel would. */
static void deliver(SigThread *r,int sig) {
    PortAction a;
    if (portAction(sig,NULL,&a)) return;
    uintptr_t h=(uintptr_t)a.handler;
    if (h==1) return;                         /* SIG_IGN */
    if (!h) {                                 /* SIG_DFL */
        if (sig==SIGABRT_) abort();
        static atomic_int told;
        if (!atomic_exchange(&told,1)) diag_log("SIGNAL_DEFAULT_IGNORED sig=%d",sig);
        return;
    }
    atomic_fetch_add(&stat_deliveries,1);
    uint64_t saved=atomic_load(&r->blocked);
    atomic_store(&r->blocked,saved|a.mask|((a.flags & SA_NODEFER_) ? 0 : bit(sig)));
    if (a.flags & SA_RESETHAND_) { PortAction dfl={0}; portAction(sig,&dfl,NULL); }
    int saved_errno=errno;
    if (a.flags & SA_SIGINFO_) {
        /* siginfo_t (128 bytes) and a zeroed ucontext: Boehm reads neither. */
        _Alignas(16) unsigned char info[128]={0};
        _Alignas(16) unsigned char context[1024]={0};
        int32_t head[3]={sig,0,-6};           /* si_signo, si_errno, si_code=SI_TKILL */
        memcpy(info,head,sizeof(head));
        void (*action)(int,void *,void *);
        memcpy(&action,&a.handler,sizeof(action));   /* sa_sigaction shares the slot */
        action(sig,info,context);
    } else a.handler(sig);
    errno=saved_errno;
    atomic_store(&r->blocked,saved);
}
/* Delivers the lowest pending unblocked signal; returns it, or 0. */
static int deliver_one(SigThread *r) {
    uint64_t ready=atomic_load(&r->pending) & ~atomic_load(&r->blocked);
    if (!ready) return 0;
    int sig=__builtin_ctzll(ready)+1;
    atomic_fetch_and(&r->pending,~bit(sig));
    deliver(r,sig);
    return sig;
}
void psig_safepoint_slow(void) {
    SigThread *r=self();
    psig_attention=0;
    if (!r) return;
    while (deliver_one(r)) {}
    if (atomic_load(&r->pending) & ~atomic_load(&r->blocked)) psig_attention=1;
}

int psig_kill(uintptr_t id,int sig) {
    if (sig<0 || sig>64) return L_EINVAL;
    SigThread *me=self();
    SigThread *r=id==self_id() ? me : find(id);
    if (!r) return L_ESRCH;
    if (!sig) return 0;
    unsigned n=atomic_fetch_add(&stat_kills,1);
    if (n<4) diag_log("SIGNAL_KILL sig=%d self=%d n=%u",sig,r==me,n+1);
    atomic_fetch_or(&r->pending,bit(sig));
    if (r==me) { psig_safepoint_slow(); return 0; }   /* raise semantics: before returning */
    wake(r);
    return 0;
}
int psig_raise(int sig) {
    int rc=psig_kill(self_id(),sig);
    if (rc) { errno=rc; return -1; }
    return 0;
}
int psig_sigmask(int how,const uint64_t *set,uint64_t *old) {
    SigThread *r=self();
    if (set && (how<0 || how>2)) return L_EINVAL;
    if (!r) { if (old) *old=0; return 0; }
    uint64_t cur=atomic_load(&r->blocked);
    if (old) *old=cur;
    if (set) {
        uint64_t next=how==0 ? cur|*set : how==1 ? cur&~*set : *set;
        atomic_store(&r->blocked,next);
        if (atomic_load(&r->pending) & ~next) psig_safepoint_slow();   /* unblocked: delivered now */
    }
    return 0;
}

/* Sleeps on the thread's kick word: psig_kill wakes it at once. */
static void nap(SigThread *r,uint32_t seen,int64_t ns) {
#ifdef __SWITCH__
    svcWaitForAddress((void *)&r->kick,ArbitrationType_WaitIfEqual,(s32)seen,ns);
#else
    (void)r; (void)seen;
    if (ns>200000) ns=200000;
    struct timespec ts={0,(long)ns}; nanosleep(&ts,NULL);
#endif
}
int psig_suspend(const uint64_t *mask) {
    SigThread *r=self();
    if (!mask) { errno=14; return -1; }
    if (!r) { errno=L_EINTR; return -1; }
    uint64_t saved=atomic_load(&r->blocked);
    atomic_store(&r->blocked,*mask);
    for (;;) {
        uint32_t seen=atomic_load(&r->kick);
        if (deliver_one(r)) break;
        nap(r,seen,2000000);
    }
    atomic_store(&r->blocked,saved);
    psig_attention=(atomic_load(&r->pending) & ~saved) ? 1 : 0;
    errno=L_EINTR;
    return -1;
}

void psig_wait_begin(void *address) {
    SigThread *r=self();
    if (r) atomic_store(&r->wait_addr,address);
}
void psig_wait_end(void) {
    SigThread *r=self_rec;
    if (r) atomic_store(&r->wait_addr,NULL);
}
static int64_t mono_ns(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (int64_t)t.tv_sec*1000000000LL+t.tv_nsec;
}
void psig_sleep_ns(int64_t ns) {
    SigThread *r=self();
    int64_t end=mono_ns()+(ns>0 ? ns : 0);
    for (;;) {
        psig_safepoint();
        int64_t left=end-mono_ns();
        if (left<=0) return;
        if (!r) { struct timespec ts={left/1000000000LL,(long)(left%1000000000LL)}; nanosleep(&ts,NULL); return; }
        uint32_t seen=atomic_load(&r->kick);
        if (atomic_load(&r->pending) & ~atomic_load(&r->blocked)) continue;
        nap(r,seen,left);
    }
}

void psig_stats(unsigned *kills,unsigned *deliveries,unsigned *count) {
    if (kills) *kills=atomic_load(&stat_kills);
    if (deliveries) *deliveries=atomic_load(&stat_deliveries);
    if (count) *count=atomic_load(&stat_threads);
}
