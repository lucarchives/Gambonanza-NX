#include "diag.h"
#include "compat.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <errno.h>
#ifdef __SWITCH__
#include <malloc.h>
#include <switch.h>
#else
#include <sched.h>
#endif
_Static_assert(sizeof(int)==4, "Bionic pthread_once_t must be 32-bit");
int bionicOnce(int *control, void (*initialize)(void)) {
    if (!control || !initialize) return 22;
    for (;;) {
        int state = __atomic_load_n(control,__ATOMIC_ACQUIRE);
        if (state==2) return 0;
        if (state!=0 && state!=1) return 22;
        if (state==0) {
            int expected=0;
            if (__atomic_compare_exchange_n(control,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
                initialize();
                __atomic_store_n(control,2,__ATOMIC_RELEASE);
                return 0;
            }
        }
#ifdef __SWITCH__
        svcSleepThread(100000); // Wait without starving the initializer on another thread.
#else
        sched_yield();
#endif
    }
}

typedef struct ExitEntry {
    void (*function)(void *);
    void *argument, *dso;
    struct ExitEntry *next;
} ExitEntry;
static ExitEntry *head;
static atomic_flag guard = ATOMIC_FLAG_INIT;
static void lock(void) { while (atomic_flag_test_and_set_explicit(&guard, memory_order_acquire)) {} }
static void unlock(void) { atomic_flag_clear_explicit(&guard, memory_order_release); }
int bionicAtExit(void (*function)(void *), void *argument, void *dso) {
    if (!function) return -1;
    ExitEntry *entry = malloc(sizeof(*entry));
    if (!entry) return -1;
    *entry = (ExitEntry){function, argument, dso, NULL};
    lock(); entry->next = head; head = entry; unlock();
    return 0;
}
void bionicFinalize(void *dso) {
    for (;;) {
        lock();
        ExitEntry **link = &head;
        while (*link && dso && (*link)->dso != dso) link = &(*link)->next;
        ExitEntry *entry = *link;
        if (entry) *link = entry->next;
        unlock();
        if (!entry) return;
        // Remove before callback; no registry lock is held across guest code.
        void (*function)(void *) = entry->function;
        void *argument = entry->argument;
        free(entry);
        function(argument);
    }
}

int guestAlignedAlloc(void **out, size_t alignment, size_t bytes) {
    if (alignment < sizeof(void *) || (alignment & (alignment - 1))) return 22;
#ifdef __SWITCH__
    void *p = memalign(alignment, bytes ? bytes : 1);
    if (!p) { diag_log("ALIGNED_ALLOC_FAIL alignment=0x%zx bytes=0x%zx", alignment, bytes); return 12; }
    *out = p;
    return 0;
#else
    return posix_memalign(out, alignment, bytes);
#endif
}

#include <math.h>

void *guestMemrchr(const void *start, int byte, size_t count) {
    const unsigned char *data = start;
    while (count) {
        --count;
        if (data[count] == (unsigned char)byte) return (void *)(data + count);
    }
    return NULL;
}
void guestSincos(double angle, double *sine, double *cosine) {
    *sine = sin(angle);
    *cosine = cos(angle);
}
void guestSincosf(float angle, float *sine, float *cosine) {
    *sine = sinf(angle);
    *cosine = cosf(angle);
}
