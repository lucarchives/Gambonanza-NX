#pragma once
/* Cross-thread signals for the guest, delivered at safe points.
 *
 * Horizon has no asynchronous signals. IL2CPP's Boehm GC stops the world by
 * sending SIGPWR to every registered thread (pthread_kill); each thread runs
 * the handler, which pushes its registers, records its stack pointer, posts a
 * semaphore and waits in sigsuspend for the restart signal (SIGXCPU).
 *
 * Here pthread_kill marks the signal pending for the target and wakes it if it
 * sleeps in one of the port's waits. The target runs the handler itself the
 * next time it reaches a safe point: any wait of the port (mutex, condition,
 * semaphore, futex, sleep, poll, pipe) or the frame loop. A safe point is a
 * call boundary of the guest, so its live pointers are on its stack or in
 * callee-saved registers, which the handler pushes: what Boehm needs.
 * Safe points are only placed where the port holds none of its own locks. */
#include <stdint.h>

int psig_kill(uintptr_t thread,int sig);           /* pthread_kill: errno-style result */
int psig_raise(int sig);                            /* raise: 0 or -1 with errno */
int psig_sigmask(int how,const uint64_t *set,uint64_t *old);
int psig_suspend(const uint64_t *mask);             /* always -1, errno EINTR */
void psig_thread_end(void);                         /* the calling thread is leaving */
/* Makes the calling thread reachable by psig_kill. Called by pthread_self
 * (guestThreadSelf) and at guest thread start: Boehm learns a thread's id
 * from pthread_self before it ever signals it. */
void psig_register_slow(void);
extern _Thread_local int psig_registered;
static inline void psig_register(void) { if (!psig_registered) psig_register_slow(); }

/* Runs pending, unblocked handlers of the calling thread. */
void psig_safepoint_slow(void);
extern _Thread_local volatile int psig_attention;
static inline void psig_safepoint(void) { if (psig_attention) psig_safepoint_slow(); }

/* Waits that a signal must be able to interrupt. */
void psig_wait_begin(void *address);   /* futex word the thread sleeps on */
void psig_wait_end(void);
/* Sleeps up to ns, running handlers that arrive meanwhile; returns early only
 * if wake_if_pending and a signal was delivered. */
void psig_sleep_ns(int64_t ns);

/* Counters for boot.log. */
void psig_stats(unsigned *kills,unsigned *deliveries,unsigned *threads);
