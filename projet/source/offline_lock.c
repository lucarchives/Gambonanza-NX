#include "offline_lock.h"
#include <limits.h>
#include <time.h>
_Static_assert(sizeof(GuestRwLock)==56,"Bionic LP64 rwlock layout");
static void pause_waiter(void) {
    const struct timespec delay={.tv_nsec=1000000};
    nanosleep(&delay,NULL);
}
int guestRwInit(GuestRwLock *lock,const long *attr) {
    if (attr && *attr) return 95;
    atomic_init(&lock->state,0);
    return 0;
}
int guestRwRead(GuestRwLock *lock) {
    for (;;) {
        int value=atomic_load_explicit(&lock->state,memory_order_relaxed);
        if (value==INT_MAX) return 11;
        if (value<0) pause_waiter();
        else if (atomic_compare_exchange_weak_explicit(&lock->state,&value,value+1,
                     memory_order_acquire,memory_order_relaxed)) return 0;
    }
}
int guestRwWrite(GuestRwLock *lock) {
    for (;;) {
        int idle=0;
        if (atomic_compare_exchange_weak_explicit(&lock->state,&idle,-1,
                memory_order_acquire,memory_order_relaxed)) return 0;
        pause_waiter();
    }
}
int guestRwUnlock(GuestRwLock *lock) {
    int value=atomic_load_explicit(&lock->state,memory_order_relaxed);
    while (value) {
        int next=value<0 ? 0 : value-1;
        if (atomic_compare_exchange_weak_explicit(&lock->state,&value,next,
                memory_order_release,memory_order_relaxed)) return 0;
    }
    return 1;
}
int verify_rwlock(FILE *log) {
    GuestRwLock lock={0};
    int ok=!guestRwInit(&lock,NULL) && !guestRwRead(&lock) && !guestRwRead(&lock)
           && !guestRwUnlock(&lock) && !guestRwUnlock(&lock) && !guestRwWrite(&lock)
           && !guestRwUnlock(&lock) && atomic_load(&lock.state)==0;
    fprintf(log,"RWLOCK_BASIC passed=%d\n",ok);
    return ok ? 0 : 21;
}
