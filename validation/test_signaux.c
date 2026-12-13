/* Host test of port_signals.c with Boehm's stop-the-world protocol:
 * suspend with SIGPWR (handler acks on a semaphore, then sigsuspend until the
 * restart), restart with SIGXCPU. Workers compute, sleep or wait on a guest
 * semaphore; the collector checks that none of them progresses while the
 * world is stopped and that every round completes. */
#include "port_signals.h"
#include "final_imports.h"
#include "guest_sync.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { WORKERS=4, ROUNDS=200, SIG_SUSPEND=30, SIG_RESTART=24 };
static GSem ack, never;
static atomic_uint stop_count;
static atomic_int world_stopped, quit;
static atomic_ulong progress[WORKERS];
static _Thread_local int my_index=-1;
static atomic_int handled_on[WORKERS];
static atomic_int bad_thread;

static void suspend_handler(int sig,void *info,void *ctx) {
    (void)info; (void)ctx;
    if (sig!=SIG_SUSPEND || my_index<0) { atomic_store(&bad_thread,1); return; }
    unsigned mine=atomic_load(&stop_count);
    atomic_fetch_add(&handled_on[my_index],1);
    gsPost(&ack);
    uint64_t mask=~0ULL & ~(1ULL<<(SIG_RESTART-1));
    do { psig_suspend(&mask); } while (atomic_load(&world_stopped) && atomic_load(&stop_count)==mine);
    gsPost(&ack);
}
static void restart_handler(int sig) { if (sig!=SIG_RESTART) atomic_store(&bad_thread,1); }

static void *worker(void *arg) {
    int i=(int)(intptr_t)arg;
    my_index=i;
    psig_register();   /* what pthread_self does in the port */
    while (!atomic_load(&quit)) {
        atomic_fetch_add(&progress[i],1);
        if (i==0) psig_safepoint();                       /* computing, calls into the port */
        else if (i==1) psig_sleep_ns(30000000);           /* long sleeps */
        else if (i==2) {                                  /* blocked on a semaphore */
            struct timespec now; clock_gettime(CLOCK_REALTIME,&now);
            now.tv_nsec+=50000000; if (now.tv_nsec>=1000000000L) { now.tv_nsec-=1000000000L; ++now.tv_sec; }
            gsTimedWait(&never,&now);
        } else { volatile int x=0; for (int k=0;k<10000;++k) x+=k; psig_safepoint(); }
    }
    psig_thread_end();
    return NULL;
}
static void *watchdog(void *arg) {
    (void)arg; struct timespec t={30,0}; nanosleep(&t,NULL);
    printf("SIGNALS timeout: a stop or restart never completed passed=0\n"); fflush(stdout); _exit(1);
}
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1e3+t.tv_nsec/1e6; }

int main(void) {
    gsInit(&ack,0,0); gsInit(&never,0,0);
    PortAction sa={.flags=4|0x10000000,.handler=(void (*)(int))(void *)suspend_handler,.mask=~0ULL};
    PortAction ra={.flags=0x10000000,.handler=restart_handler,.mask=~0ULL};
    portAction(SIG_SUSPEND,&sa,NULL); portAction(SIG_RESTART,&ra,NULL);
    pthread_t t[WORKERS];
    for (int i=0;i<WORKERS;++i) pthread_create(&t[i],NULL,worker,(void *)(intptr_t)i);
    /* Bound the test: a lost signal would otherwise hang it. */
    pthread_t guard; pthread_create(&guard,NULL,watchdog,NULL); pthread_detach(guard);
    struct timespec settle={0,20000000}; nanosleep(&settle,NULL);
    int frozen_ok=1, rounds=0; double worst=0;
    for (int r=0;r<ROUNDS;++r) {
        double t0=now_ms();
        atomic_fetch_add(&stop_count,1); atomic_store(&world_stopped,1);
        for (int i=0;i<WORKERS;++i) if (psig_kill((uintptr_t)t[i],SIG_SUSPEND)) frozen_ok=0;
        for (int i=0;i<WORKERS;++i) gsWait(&ack);
        double stop=now_ms()-t0; if (stop>worst) worst=stop;
        unsigned long before[WORKERS];
        for (int i=0;i<WORKERS;++i) before[i]=atomic_load(&progress[i]);
        struct timespec hold={0,2000000}; nanosleep(&hold,NULL);
        for (int i=0;i<WORKERS;++i) if (atomic_load(&progress[i])!=before[i]) frozen_ok=0;
        atomic_store(&world_stopped,0); atomic_fetch_add(&stop_count,1);
        for (int i=0;i<WORKERS;++i) psig_kill((uintptr_t)t[i],SIG_RESTART);
        for (int i=0;i<WORKERS;++i) gsWait(&ack);
        ++rounds;
    }
    atomic_store(&quit,1);
    for (int i=0;i<WORKERS;++i) pthread_join(t[i],NULL);
    int each=1;
    for (int i=0;i<WORKERS;++i) each&=atomic_load(&handled_on[i])==ROUNDS;
    unsigned kills,delivered,threads; psig_stats(&kills,&delivered,&threads);
    uint64_t mask=0,old=1;
    int mask_ok=!psig_sigmask(2,&mask,&old) && old==0;
    int ok=rounds==ROUNDS && frozen_ok && each && !atomic_load(&bad_thread) && mask_ok;
    printf("SIGNALS rounds=%d frozen=%d each_thread=%d wrong_thread=%d worst_stop_ms=%.2f kills=%u delivered=%u passed=%d\n",
           rounds,frozen_ok,each,atomic_load(&bad_thread),worst,kills,delivered,ok);
    return ok ? 0 : 1;
}
