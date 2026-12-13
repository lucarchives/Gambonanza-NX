#include "port_threads.h"
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include "diag.h"
#include "port_signals.h"
#ifdef __SWITCH__
#include <switch.h>
#endif
_Static_assert(sizeof(PortAttr)==56 && offsetof(PortAttr,size)==16,"Bionic LP64 thread attributes");
int portAttrInit(PortAttr *a) { *a=(PortAttr){0}; return 0; }
int portAttrDestroy(PortAttr *a) { *a=(PortAttr){0}; return 0; }
int portAttrDetach(PortAttr *a,int detach) {
    if (detach!=0 && detach!=1) return 22;
    a->flags=(a->flags&~1u)|(unsigned)detach;
    return 0;
}
int portAttrStack(PortAttr *a,size_t size) {
    if (size<16384 || size>INT_MAX) return 22;
    a->size=size;
    return 0;
}
static uintptr_t guest_guard;
static void init_guard(void) {
#ifdef __SWITCH__
    guest_guard=randomGet64();
#else
    guest_guard=((uintptr_t)rand()<<32)^(uintptr_t)rand();
#endif
    guest_guard&=~(uintptr_t)0xff; /* zero low byte, as Bionic does */
}
uintptr_t portGuestGuard(void) {
    static pthread_once_t once=PTHREAD_ONCE_INIT;
    pthread_once(&once,init_guard);
    return guest_guard;
}
/* Every guest thread gets a Bionic-style thread pointer block, as the main
 * thread does in relocate.c: Android code reads its guard at tp+0x28. */
typedef struct { void *(*fn)(void *); void *arg; } GuestStart;
static void *guest_start(void *p) {
    GuestStart s=*(GuestStart *)p;
    free(p);
    _Alignas(16) uintptr_t tls[16]={0};
    tls[5]=portGuestGuard();
#ifdef __SWITCH__
    __asm__ volatile ("msr tpidr_el0,%0"::"r"(tls):"memory");
#endif
    diag_thread_begin((uintptr_t)s.fn);
    psig_register();
    void *result=s.fn(s.arg);
    psig_thread_end();
    diag_thread_end();
#ifdef __SWITCH__
    __asm__ volatile ("msr tpidr_el0,%0"::"r"((uintptr_t)0):"memory");
#endif
    return result;
}
int portCreate(uintptr_t *out,const PortAttr *a,void *(*fn)(void *),void *arg) {
    pthread_attr_t native;
    pthread_t t;
    int rc=pthread_attr_init(&native);
    if (rc) return rc;
    if (a) {
        if (a->base || a->policy || a->priority || (a->flags & ~1u)) rc=95;
        if (!rc && a->size) rc=pthread_attr_setstacksize(&native,a->size);
        if (!rc) rc=pthread_attr_setdetachstate(&native,a->flags&1 ? PTHREAD_CREATE_DETACHED : PTHREAD_CREATE_JOINABLE);
    }
    GuestStart *start=NULL;
    if (!rc && !(start=malloc(sizeof(*start)))) rc=12;
    if (!rc) { start->fn=fn; start->arg=arg; rc=pthread_create(&t,&native,guest_start,start); }
    if (rc) free(start);
    pthread_attr_destroy(&native);
    if (!rc) *out=(uintptr_t)t;
    return rc;
}
