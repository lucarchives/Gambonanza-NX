#include "posix_tail.h"
#include "port_signals.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
void portFreeSpace(const char *path,struct statvfs *v);
#include <sys/time.h>
#include <pthread.h>
#include "diag.h"

/* Linux values seen by the guest. */
enum { L_EBADF=9, L_EFAULT=14, L_EINVAL=22, L_ERANGE=34, L_ENOSYS=38, L_EINTR=4 };
enum { L_AT_FDCWD=-100, L_AT_SYMLINK_NOFOLLOW=0x100 };
#define L_UTIME_NOW  ((1L<<30)-1)
#define L_UTIME_OMIT ((1L<<30)-2)

/* "C" locale: every numeric field is CHAR_MAX, so their order is irrelevant. */
NxLconv *nxLocaleConv(void) {
    static NxLconv c;
    if (!c.decimal_point) {
        c=(NxLconv){".","","","","","","","","","",{0}};
        memset(c.numeric,CHAR_MAX,sizeof(c.numeric));
    }
    return &c;
}

/* Thread names are informative only; Bionic limits them to 15 bytes. */
int nxSetThreadName(uintptr_t thread,const char *name) {
    (void)thread;
    if (!name) return L_EFAULT;
    if (strlen(name)>15) return L_ERANGE;
    if (thread==(uintptr_t)pthread_self()) diag_thread_name(name);
    return 0;
}

/* Real per-thread masks and sigsuspend: signals sent by pthread_kill are
 * delivered at safe points (port_signals.c). */
int nxThreadSigmask(int how,const uint64_t *set,uint64_t *old) {
    return psig_sigmask(how,set,old);
}
int nxSigSuspend(const uint64_t *mask) {
    if (!mask) { errno=L_EFAULT; return -1; }
    return psig_suspend(mask);
}

/* newlib cannot recover a directory from a descriptor. */
void *nxFdOpenDir(int fd) {
    errno=(fd<0 || fcntl(fd,F_GETFD)<0) ? L_EBADF : L_ENOSYS;
    return NULL;
}

long nxPathConf(const char *path,int name) {
    static const long limits[]={1,255,255,255,4096,4096,1,1,0};
    struct stat s;
    if (!path) { errno=L_EFAULT; return -1; }
    if (stat(path,&s)) return -1;
    if (name<0 || name>=(int)(sizeof(limits)/sizeof(*limits))) { errno=L_EINVAL; return -1; }
    return limits[name];
}

int nxStatvfs(const char *path,NxStatvfs *out) {
    struct statvfs v;
    if (!path || !out) { errno=L_EFAULT; return -1; }
    portFreeSpace(path,&v);
    *out=(NxStatvfs){.bsize=v.f_bsize,.frsize=v.f_frsize,.blocks=v.f_blocks,.bfree=v.f_bfree,
        .bavail=v.f_bavail,.files=v.f_files,.ffree=v.f_ffree,.favail=v.f_favail,
        .fsid=v.f_fsid,.flag=v.f_flag,.namemax=v.f_namemax ? v.f_namemax : 255};
    return 0;
}

static int valid_time(const NxTimespec *t) {
    return t->nsec==L_UTIME_NOW || t->nsec==L_UTIME_OMIT || (t->nsec>=0 && t->nsec<1000000000);
}

int nxUtimensAt(int dirfd,const char *path,const NxTimespec *times,int flags) {
    if (!path) return nxFutimens(dirfd,times);
    if (flags & ~L_AT_SYMLINK_NOFOLLOW) { errno=L_EINVAL; return -1; }
    if (path[0]!='/' && !strchr(path,':') && dirfd!=L_AT_FDCWD) { errno=L_ENOSYS; return -1; }
    if (times && (!valid_time(times) || !valid_time(times+1))) { errno=L_EINVAL; return -1; }
    struct stat s;
    if (stat(path,&s)) return -1;
    struct timeval now, tv[2];
    gettimeofday(&now,NULL);
    for (int i=0;i<2;++i) {
        long ns=times ? times[i].nsec : L_UTIME_NOW;
        if (ns==L_UTIME_NOW) tv[i]=now;
        else if (ns==L_UTIME_OMIT) tv[i]=(struct timeval){i ? s.st_mtime : s.st_atime,0};
        else tv[i]=(struct timeval){(time_t)times[i].sec,ns/1000};
    }
    return utimes(path,tv);
}

/* Like fdopendir, newlib has no descriptor-to-path mapping. */
int nxFutimens(int fd,const NxTimespec *times) {
    (void)times;
    errno=(fd<0 || fcntl(fd,F_GETFD)<0) ? L_EBADF : L_ENOSYS;
    return -1;
}
