#include "diag.h"
#include "extra_imports.h"
#include "port_signals.h"
#include "guest_files.h"
#include "platform.h"
#include "compat.h"
#include "final_imports.h"
#include <sys/stat.h>
#include "port_libc.h"
#include <limits.h>
#include <pthread.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdarg.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

/* libnx file APIs take paths. Support the Android current-directory constant
 * and absolute paths, and report unsupported relative directory descriptors. */
static int path_supported(int fd,const char *path) {
    if (!path) {errno=14;return 0;}
    if (*path=='/' || !strncmp(path,"sdmc:/",6) || fd==-100) return 1;
    errno=95;
    return 0;
}
int nxOpenAt(int fd,const char *path,int flags,...) {
    if (!path_supported(fd,path)) return -1;
    if (!(flags&0100)) return gfOpen(path,flags);
    va_list ap;va_start(ap,flags);
    unsigned mode=va_arg(ap,unsigned);
    va_end(ap);
    return gfOpen(path,flags,mode);
}
int nxUnlinkAt(int fd,const char *path,int flags) {
    if (!path_supported(fd,path)) return -1;
    if (flags==0x200) return rmdir(path);
    if (flags) {errno=22;return -1;}
    return unlink(path);
}
void *nxMemalign(size_t alignment,size_t size) {
    if (!alignment || (alignment & (alignment-1))) {errno=22;return NULL;}
    void *result=NULL;
    int rc=guestAlignedAlloc(&result,alignment<sizeof(void *)?sizeof(void *):alignment,size);
    if (rc) errno=rc;
    return result;
}
int nxGetStack(const PortAttr *attr,void **base,size_t *size) {
    if (!attr || !base || !size) return 22;
    *base=attr->base;*size=attr->size;
    return 0;
}
int nxGetThreadAttr(uintptr_t id,PortAttr *out) {
    if (!out) return 22;
    if (id!=guestThreadSelf()) return 95;
    void *base;size_t size;
#ifdef __SWITCH__
    MemoryInfo info;
    u32 page;
    if (R_FAILED(svcQueryMemory(&info,&page,(uintptr_t)&info))) return 22;
    base=(void *)(uintptr_t)info.addr;size=info.size;
#else
    size=pthread_get_stacksize_np(pthread_self());
    base=(char *)pthread_get_stackaddr_np(pthread_self())-size;
#endif
    *out=(PortAttr){.base=base,.size=size};
    return 0;
}

typedef struct Dtor { void (*fn)(void *);void *arg; struct Dtor *next; } Dtor;
static int dtor_key,dtor_error;
static pthread_once_t dtor_once=PTHREAD_ONCE_INIT;
static void run_dtors(void *p) {
    Dtor *node=p;
    while (node) {
        Dtor *next=node->next;
        guestSetSpecific(dtor_key,next);
        node->fn(node->arg);
        free(node);
        node=guestGetSpecific(dtor_key);
    }
}
static void init_dtors(void) {dtor_error=guestKeyCreate(&dtor_key,run_dtors);}
int nxThreadAtExit(void (*fn)(void *),void *arg,void *dso) {
    (void)dso; /* Guest modules remain resident for the process lifetime. */
    pthread_once(&dtor_once,init_dtors);
    if (dtor_error || !fn) return -1;
    Dtor *node=malloc(sizeof(*node));
    if (!node) return -1;
    *node=(Dtor){fn,arg,guestGetSpecific(dtor_key)};
    if (!guestSetSpecific(dtor_key,node)) return 0;
    free(node);return -1;
}
/* Offline profile never creates a socket. Match the existing descriptor adapters. */
ssize_t nxRecvFrom(int fd,void *buf,size_t len,int flags,void *addr,unsigned *n) {
    (void)fd;(void)buf;(void)len;(void)flags;(void)addr;(void)n;errno=9;return -1;
}
ssize_t nxRecvMsg(int fd,void *msg,int flags) {
    (void)fd;(void)msg;(void)flags;errno=9;return -1;
}
ssize_t nxSendMsg(int fd,const void *msg,int flags) {
    (void)fd;(void)msg;(void)flags;errno=9;return -1;
}
int nxNameInfo(const void *addr,unsigned len,char *h,size_t hn,char *s,size_t sn,int f) {
    (void)addr;(void)len;(void)h;(void)hn;(void)s;(void)sn;(void)f;return 4;
}
int nxHostName(char *out,size_t size) {
    static const char name[]="localhost";
    if (size<sizeof(name)) {errno=36;return -1;}
    memcpy(out,name,sizeof(name));return 0;
}

int nxGetAffinity(int tid,size_t size,void *out) {
    if (tid!=0 && tid!=portThreadId()) {errno=3;return -1;}
    if (!out || size<sizeof(uint64_t)) {errno=22;return -1;}
#ifdef __SWITCH__
    s32 preferred;
    uint64_t mask;
    if (R_FAILED(svcGetThreadCoreMask(&preferred,&mask,threadGetCurHandle()))) {errno=1;return -1;}
    memset(out,0,size);
    memcpy(out,&mask,sizeof(mask));return 0;
#else
    errno=95;return -1;
#endif
}
int nxSetAffinity(int tid,size_t size,const void *in) {
    if (tid!=0 && tid!=portThreadId()) {errno=3;return -1;}
    if (!in || !size) {errno=22;return -1;}
    unsigned mask=0;
    memcpy(&mask,in,size<sizeof(mask)?size:sizeof(mask));
    for (size_t i=sizeof(mask);i<size;++i)
        if (((const unsigned char *)in)[i]) {errno=22;return -1;}
    if (!mask) {errno=22;return -1;}
#ifdef __SWITCH__
    if (R_SUCCEEDED(svcSetThreadCoreMask(threadGetCurHandle(),-1,mask))) return 0;
    errno=22;return -1;
#else
    errno=95;return -1;
#endif
}

int nxFchmodAt(int fd,const char *path,unsigned mode,int flags) {
    if (!path_supported(fd,path)) return -1;
    if (flags) {errno=95;return -1;}
    return chmod(path,(mode_t)mode);
}
NxHandler nxSignal(int signo,NxHandler handler) {
    PortAction action={.handler=handler},old;
    if (portAction(signo,&action,&old)) return (NxHandler)(intptr_t)-1;
    return old.handler;
}
/* Cross-thread signals are delivered at the target's next safe point
 * (port_signals.c): this is how Boehm's GC stops and restarts threads. */
int nxThreadKill(uintptr_t id,int sig) {
    if (sig==6 && id==guestThreadSelf()) abort();
    return psig_kill(id,sig);
}
