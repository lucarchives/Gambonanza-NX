#include "port_os.h"
#include "port_libc.h"
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <limits.h>
#include <pthread.h>
#include <time.h>
#include "diag.h"
#include "port_pipe.h"
#include "port_signals.h"
#ifdef __SWITCH__
#include <switch.h>
/* Linux futex on Horizon address arbitration. Unity's Baselib builds its
 * semaphores and locks on FUTEX_WAIT / FUTEX_WAKE. */
static long futex_call(int *word,int op,int val,const struct timespec *ts) {
    int cmd=op & 0x7f;
    if (!word || ((uintptr_t)word & 3)) { errno=22; return -1; }
    if (cmd==0 || cmd==9) {
        s64 ns=-1;
        if (ts) {
            if (ts->tv_nsec<0 || ts->tv_nsec>=1000000000L || ts->tv_sec<0) { errno=22; return -1; }
            ns=(s64)ts->tv_sec*1000000000LL+ts->tv_nsec;
            if (cmd==9) {
                struct timespec now;
                clock_gettime((op & 256) ? CLOCK_REALTIME : CLOCK_MONOTONIC,&now);
                ns-=(s64)now.tv_sec*1000000000LL+now.tv_nsec;
                if (ns<0) ns=0;
            }
        }
        /* Waited in slices of at most 20 ms with safe points between them, and
         * psig_kill signals the word: Boehm's stop-the-world reaches the thread
         * (a spurious futex wake is allowed, callers check their condition). */
        struct timespec start; clock_gettime(CLOCK_MONOTONIC,&start);
        s64 begin=(s64)start.tv_sec*1000000000LL+start.tv_nsec;
        diag_wait_enter("futex",word);
        for (;;) {
            psig_safepoint();
            s64 slice=20000000;
            if (ns>=0) {
                struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
                s64 left=ns-((s64)t.tv_sec*1000000000LL+t.tv_nsec-begin);
                if (left<=0) { diag_wait_leave(); errno=110; return -1; }
                if (left<slice) slice=left;
            }
            psig_wait_begin(word);
            Result rc=svcWaitForAddress(word,ArbitrationType_WaitIfEqual,(s64)val,slice);
            psig_wait_end();
            if (R_SUCCEEDED(rc)) { diag_wait_leave(); psig_safepoint(); return 0; }
            if (rc==KERNELRESULT(InvalidState)) { diag_wait_leave(); errno=11; return -1; }
            if (rc!=KERNELRESULT(TimedOut)) { diag_wait_leave(); errno=4; return -1; }
        }
    }
    if (cmd==1 || cmd==10) {
        Result rc=svcSignalToAddress(word,SignalType_Signal,0,val<=0 || val==INT_MAX ? -1 : val);
        if (R_FAILED(rc)) { errno=22; return -1; }
        return 0;
    }
    static int reported;
    if (!reported) { reported=1; diag_log("FUTEX_UNSUPPORTED op=%d",op); }
    errno=38; return -1;
}
#endif
unsigned portUid(void) { return 10000; }
unsigned long portAux(unsigned long tag) {
    if (tag==6) return 4096;
    if (tag==11 || tag==12 || tag==13 || tag==14) return portUid();
    if (tag==16) return 3; /* AArch64 FP and ASIMD */
    if (tag==26 || tag==23) return 0;
    errno=2; return 0;
}
long portSysconf(int name) {
    switch (name) {
    case 0x27: case 0x28: return 4096; /* Bionic _SC_PAGE_SIZE / _SC_PAGESIZE */
    case 0x60: case 0x61: return 3; /* cores 0-2 run applications */
    case 0x62: case 0x63: { /* _SC_PHYS_PAGES / _SC_AVPHYS_PAGES */
        uint64_t total=0, used=0;
#ifdef __SWITCH__
        svcGetInfo(&total,InfoType_TotalMemorySize,CUR_PROCESS_HANDLE,0);
        svcGetInfo(&used,InfoType_UsedMemorySize,CUR_PROCESS_HANDLE,0);
#endif
        if (!total) total=3ULL<<30;
        return (long)((name==0x62 ? total : total-used)/4096);
    }
    default: errno=22; return -1;
    }
}
long portSyscall(long n,...) {
    switch (n) {
    case 172: return portProcId();
    case 174: case 175: case 176: case 177: return portUid();
    case 178: return portThreadId();
    case 122: return 0; /* sched_setaffinity: the kernel schedules threads itself */
#ifdef __SWITCH__
    case 98: {
        va_list ap; va_start(ap,n);
        int *word=va_arg(ap,int *); int op=va_arg(ap,int); int val=va_arg(ap,int);
        const struct timespec *ts=va_arg(ap,const struct timespec *);
        va_end(ap);
        return futex_call(word,op,val,ts);
    }
#endif
    default: {
        static unsigned char seen[512];
        if (n>=0 && n<512 && !seen[n]) { seen[n]=1; diag_log("SYSCALL_UNSUPPORTED nr=%ld",n); }
        errno=38; return -1;
    }
    }
}
static _Thread_local char thread_name[16];
int portPrctl(int op,...) {
    va_list ap; va_start(ap,op);
    int rc=0;
    if (op==15) { strlcpy(thread_name,va_arg(ap,const char *),sizeof(thread_name)); diag_thread_name(thread_name); }
    else if (op==16) memcpy(va_arg(ap,char *),thread_name,sizeof(thread_name));
    else { errno=22; rc=-1; }
    va_end(ap); return rc;
}
int portPriority(int kind,unsigned who) {
    if (kind!=0 || (who && who!=(unsigned)portThreadId() && who!=(unsigned)portProcId())) { errno=3; return -1; }
    return 0;
}
int portSetPriority(int kind,unsigned who,int priority) {
    if (portPriority(kind,who)<0) return -1;
    if (!priority) return 0;
    errno=13;return -1;
}
int portFcntl(int fd,int cmd,...) {
    va_list ap;
    switch (cmd) {
    case 1: return fcntl(fd,F_GETFD);
    case 2: va_start(ap,cmd); {int v=va_arg(ap,int);va_end(ap);return fcntl(fd,F_SETFD,v&1 ? FD_CLOEXEC : 0);}
    case 0: va_start(ap,cmd); {int v=va_arg(ap,int);va_end(ap);return fcntl(fd,F_DUPFD,v);}
    case 3: {
        int pf=port_pipe_getfl(fd); if (pf!=-2) return pf;
        int f=fcntl(fd,F_GETFL); if (f<0) return -1;
        return (f&O_ACCMODE)|((f&O_APPEND)?02000:0)|((f&O_NONBLOCK)?04000:0);
    }
    case 4: va_start(ap,cmd); {int v=va_arg(ap,int);va_end(ap);
        int pr=port_pipe_setfl(fd,v&04000); if (pr!=-2) return pr;
        return fcntl(fd,F_SETFL,((v&02000)?O_APPEND:0)|((v&04000)?O_NONBLOCK:0));}
    default: errno=22;return -1;
    }
}
int portIoctl(int fd,unsigned long request,...) {
    (void)fd;(void)request;errno=25;return -1;
}
int portFnmatch(const char *pat,const char *path,int flags) {
    int f=0; /* Android uses BSD flag values. */
    if (flags&1) f|=FNM_NOESCAPE;
    if (flags&2) f|=FNM_PATHNAME;
    if (flags&4) f|=FNM_PERIOD;
#ifdef FNM_LEADING_DIR
    if (flags&8) f|=FNM_LEADING_DIR;
#endif
#ifdef FNM_CASEFOLD
    if (flags&16) f|=FNM_CASEFOLD;
#endif
    return fnmatch(pat,path,f) ? 1 : 0;
}
/* Pipe ends are checked here; other fds (sockets) go to the real poll(). */
static int poll_pipes(struct pollfd *guest,unsigned n,int *others) {
    int ready=0; *others=0;
    for (unsigned i=0;i<n;++i) {
        int r=port_pipe_ready(guest[i].fd,guest[i].events);
        if (r<0) { if (guest[i].fd>=0) ++*others; continue; }
        guest[i].revents=(short)r;
        if (r) ++ready;
    }
    return ready;
}
static int poll_real(struct pollfd *guest,unsigned n,int ms);
int portPoll(struct pollfd *guest,unsigned n,int ms) {
    if (n>65536) {errno=22;return -1;}
    int others=0, pipes=0;
    for (unsigned i=0;i<n;++i) if (port_pipe_is(guest[i].fd)) ++pipes;
    if (!pipes) return poll_real(guest,n,ms);
    struct timespec t0; clock_gettime(CLOCK_MONOTONIC,&t0);
    for (;;) {
        int ready=poll_pipes(guest,n,&others);
        if (others) {
            /* Mixed set: give the non-pipe fds a zero-timeout look. */
            struct pollfd *rest=calloc(n,sizeof(*rest));
            if (!rest) return -1;
            for (unsigned i=0;i<n;++i) rest[i]=port_pipe_is(guest[i].fd) ? (struct pollfd){-1,0,0} : guest[i];
            int rc=poll_real(rest,n,0);
            if (rc>0) for (unsigned i=0;i<n;++i) if (!port_pipe_is(guest[i].fd)) { guest[i].revents=rest[i].revents; if (rest[i].revents) ++ready; }
            free(rest);
        }
        if (ready || !ms) return ready;
        struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
        long long spent=(t.tv_sec-t0.tv_sec)*1000LL+(t.tv_nsec-t0.tv_nsec)/1000000;
        if (ms>0 && spent>=ms) return 0;
        psig_sleep_ns(1000000);   /* safe point for pthread_kill signals */
    }
}
static int poll_real(struct pollfd *guest,unsigned n,int ms) {
    struct pollfd *fds=calloc(n?n:1,sizeof(*fds));
    if (!fds) return -1;
    for (unsigned i=0;i<n;++i) {
        fds[i].fd=guest[i].fd;
        fds[i].events=((guest[i].events&1)?POLLIN:0)|((guest[i].events&2)?POLLPRI:0)|((guest[i].events&4)?POLLOUT:0);
    }
    int rc=poll(fds,n,ms);
    if (rc>=0) for (unsigned i=0;i<n;++i) {
        short f=fds[i].revents;
        guest[i].revents=((f&POLLIN)?1:0)|((f&POLLPRI)?2:0)|((f&POLLOUT)?4:0)|
            ((f&POLLERR)?8:0)|((f&POLLHUP)?16:0)|((f&POLLNVAL)?32:0);
    }
    free(fds); return rc;
}
int portSelect(int n,uint64_t *rd,uint64_t *wr,uint64_t *ex,void *timeout) {
    struct GTimeout {int64_t sec,usec;} *t=timeout;
    if (n<0 || n>1024 || (t && (t->sec<0 || t->usec<0 || t->usec>=1000000))) {errno=22;return -1;}
    fd_set r,w,x;
    FD_ZERO(&r);FD_ZERO(&w);FD_ZERO(&x);
    for (int i=0;i<n;++i) {
        uint64_t b=UINT64_C(1)<<(i%64);
        int a=rd && (rd[i/64]&b), c=wr && (wr[i/64]&b), d=ex && (ex[i/64]&b);
        if (i>=FD_SETSIZE && (a||c||d)) {errno=22;return -1;}
        if (a) FD_SET(i,&r);
        if (c) FD_SET(i,&w);
        if (d) FD_SET(i,&x);
    }
    struct timeval tv={0};
    if (t) {tv.tv_sec=t->sec; tv.tv_usec=t->usec;}
    int rc=select(n>FD_SETSIZE?FD_SETSIZE:n,rd?&r:NULL,wr?&w:NULL,ex?&x:NULL,t?&tv:NULL);
    if (rc>=0) for (int i=0;i<n;++i) {
        uint64_t b=~(UINT64_C(1)<<(i%64));
        if (rd && (i>=FD_SETSIZE || !FD_ISSET(i,&r))) rd[i/64]&=b;
        if (wr && (i>=FD_SETSIZE || !FD_ISSET(i,&w))) wr[i/64]&=b;
        if (ex && (i>=FD_SETSIZE || !FD_ISSET(i,&x))) ex[i/64]&=b;
    }
    return rc;
}
/* Free space of the SD card in 4 KiB blocks, whatever path the guest names. */
void portFreeSpace(const char *path,struct statvfs *v) {
    int rc=statvfs(path ? path : "sdmc:/",v);
    if (rc || !v->f_blocks) rc=statvfs("sdmc:/",v);
    unsigned long long unit=v->f_frsize ? v->f_frsize : v->f_bsize ? v->f_bsize : 1;
    unsigned long long total=rc ? 0 : (unsigned long long)v->f_blocks*unit, avail=rc ? 0 : (unsigned long long)v->f_bavail*unit;
    if (!total) { total=32ULL<<30; avail=16ULL<<30; }   /* unknown: claim plenty */
    static unsigned logged;
    if (logged++<16) diag_log("STATFS path=%s rc=%d total=%llu avail=%llu",path ? path : "(null)",rc,total,avail);
    memset(v,0,sizeof(*v));
    v->f_bsize=v->f_frsize=4096;
    v->f_blocks=total/4096; v->f_bfree=v->f_bavail=avail/4096;
    v->f_files=1<<20; v->f_ffree=v->f_favail=1<<19; v->f_namemax=255;
}
int portStatfs(const char *path,void *out) {
    struct statvfs v;
    portFreeSpace(path,&v);
    struct Fs {int64_t type,bsize,blocks,bfree,bavail,files,ffree; int32_t fsid[2]; int64_t namelen,frsize,flags,spare[4];};
    _Static_assert(sizeof(struct Fs)==120,"Linux arm64 statfs");
    *(struct Fs *)out=(struct Fs){.bsize=v.f_bsize,.blocks=v.f_blocks,.bfree=v.f_bfree,
        .bavail=v.f_bavail,.files=v.f_files,.ffree=v.f_ffree,.namelen=v.f_namemax,.frsize=v.f_frsize};
    return 0;
}
typedef struct {char *name,*password;unsigned uid,gid;char *gecos,*dir,*shell;} GuestUser;
int portGetPwR(unsigned uid,void *record,char *buf,size_t cap,void **result) {
    static const char values[]="switch\0x\0Switch\0/switch/gambonanza\0";
    *result=NULL;
    if (uid!=portUid()) return 0;
    if (cap<sizeof(values)) return 34;
    memcpy(buf,values,sizeof(values));
    *(GuestUser *)record=(GuestUser){buf,buf+7,uid,uid,buf+9,buf+16,buf+sizeof(values)-1};
    *result=record;return 0;
}
void *portGetPw(unsigned uid) {
    static _Thread_local GuestUser u;
    static _Thread_local char buf[64];
    void *out=NULL;portGetPwR(uid,&u,buf,sizeof(buf),&out);return out;
}
