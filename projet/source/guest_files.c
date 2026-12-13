#include "apk_assets.h"
#include "guest_files.h"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdarg.h>
#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
_Static_assert(sizeof(GStat)==128 && offsetof(GStat,size)==48 && offsetof(GStat,access)==72,"Bionic stat layout");
static void transfer(GStat *out,const struct stat *s) {
    *out=(GStat){.dev=s->st_dev,.ino=s->st_ino,.mode=s->st_mode,.links=s->st_nlink,
        .uid=s->st_uid,.gid=s->st_gid,.rdev=s->st_rdev,.size=s->st_size,
        .blocksize=s->st_blksize,.blocks=s->st_blocks,
#ifdef __APPLE__
        .access=s->st_atimespec,.modify=s->st_mtimespec,.change=s->st_ctimespec
#else
        .access=s->st_atim,.modify=s->st_mtim,.change=s->st_ctim
#endif
    };
}
/* Unity names files inside the APK as "<apk path>/assets/...". The APK's
 * assets are extracted beside it on the SD card (apk/assets/...), so those
 * paths are redirected there. */
#define APK_PATH "sdmc:/switch/gambonanza/game.apk"
#define APK_TREE "sdmc:/switch/gambonanza/apk"
#define SYS_TREE "sdmc:/switch/gambonanza/sys"
const char *gf_redirect(const char *p,char *buf,size_t cap) {
    if (!p) return p;
    /* Linux system files Unity reads for cores and memory ("Cores = 0,
     * Memory = 0mb" in 0.49): served from files written by gf_sys_init. */
    if (!strcmp(p,"/proc/cpuinfo") || !strcmp(p,"/proc/meminfo")) {
        if ((size_t)snprintf(buf,cap,"%s/%s",SYS_TREE,p+6)<cap) return buf;
    }
    if (!strncmp(p,"/sys/devices/system/cpu",23) && (p[23]=='/' || !p[23])) {
        if ((size_t)snprintf(buf,cap,"%s/cpu%s",SYS_TREE,p+23)<cap) return buf;
    }
    const char *rest=NULL;
    size_t n=sizeof(APK_PATH)-1, m=n-5;      /* without "sdmc:" */
    if (!strncmp(p,APK_PATH,n) && p[n]=='/') rest=p+n;
    else if (!strncmp(p,APK_PATH+5,m) && p[m]=='/') rest=p+m;
    if (!rest || (size_t)snprintf(buf,cap,"%s%s",APK_TREE,rest)>=cap) return p;
    return buf;
}
int gfStat(const char *p,GStat *out) {
    char buf[512]; p=gf_redirect(p,buf,sizeof(buf));
    struct stat s; int rc=stat(p,&s); if (!rc) transfer(out,&s); return rc;
}
int gfLstat(const char *p,GStat *out) {
    char buf[512]; p=gf_redirect(p,buf,sizeof(buf));
    struct stat s; int rc=lstat(p,&s); if (!rc) transfer(out,&s); return rc;
}
int gfFstat(int fd,GStat *out) {
    struct stat s; int rc=fstat(fd,&s); if (!rc) transfer(out,&s); return rc;
}
#ifdef __SWITCH__
#include <switch.h>
#include <sys/iosupport.h>
#include <pthread.h>
/* /dev/urandom and /dev/random: a read-only device filled by the kernel's
 * random source (IL2CPP and Unity seed their generators from it). */
typedef struct { int unused; } RandomFd;
static int random_device=-1;
static pthread_once_t random_once=PTHREAD_ONCE_INIT;
static ssize_t random_read(struct _reent *r,void *h,char *buf,size_t n) { (void)r; (void)h; randomGet(buf,n); return (ssize_t)n; }
static int random_close(struct _reent *r,void *h) { (void)r; (void)h; return 0; }
static int random_stat(struct _reent *r,void *h,struct stat *st) { (void)r; (void)h; memset(st,0,sizeof(*st)); st->st_mode=S_IFCHR|0444; return 0; }
static const devoptab_t random_devoptab={.name="gamborandom",.structSize=sizeof(RandomFd),.read_r=random_read,.close_r=random_close,.fstat_r=random_stat};
static void random_register(void) { random_device=AddDevice(&random_devoptab); }
static int random_open(void) {
    pthread_once(&random_once,random_register);
    if (random_device<0) { errno=ENODEV; return -1; }
    int fd=__alloc_handle(random_device);
    if (fd<0) errno=EMFILE;
    return fd;
}
#endif
int gfOpen(const char *p,int flags,...) {
    /* Linux arm64 uses the arm-specific O_DIRECTORY/NOFOLLOW/LARGEFILE bits. */
    const int accepted=3|0100|0200|01000|02000|04000|040000|0100000|0400000|02000000;
    if ((flags & ~accepted) || (flags & 3)==3) { errno=ENOTSUP; return -1; }
    int native=(flags&3)==2 ? O_RDWR : (flags&3)==1 ? O_WRONLY : O_RDONLY;
    if (flags&0100) native|=O_CREAT;
    if (flags&0200) native|=O_EXCL;
    if (flags&01000) native|=O_TRUNC;
    if (flags&02000) native|=O_APPEND;
    if (flags&04000) native|=O_NONBLOCK;
    if (flags&040000) native|=O_DIRECTORY;
    if (flags&0100000) native|=O_NOFOLLOW;
    if (flags&02000000) native|=O_CLOEXEC;
#ifdef __SWITCH__
    if (p && (!strcmp(p,"/dev/urandom") || !strcmp(p,"/dev/random")) && !(flags&3)) return random_open();
#endif
    if (!flags && apk_is_path(p)) return apk_open_fd();
    char buf[512]; p=gf_redirect(p,buf,sizeof(buf));
    if (!(flags&0100)) return open(p,native);
    va_list ap; va_start(ap,flags);
    unsigned mode=va_arg(ap,unsigned); va_end(ap);
    return open(p,native,(mode_t)mode);
}
int guest_file_test(FILE *log,const char *p) {
    GStat a,b;
    int fd=gfOpen(p,0);
    int ok=fd>=0 && !gfFstat(fd,&a) && !gfStat(p,&b) && a.size==b.size
           && a.size==86891020 && S_ISREG(a.mode);
    if (fd>=0 && close(fd)) ok=0;
    fprintf(log,"FILE_ABI_BATCH passed=%d\n",ok);
    return ok ? 0 : 26;
}

/* The guest uses Linux sendfile(out, in, offset, count). Copy at most
 * one chunk per call, as a short successful transfer is permitted. */
ssize_t gfSendfile(int out,int in,off_t *offset,size_t count) {
    struct stat input;
    if (fstat(in,&input)<0) return -1;
    if (!S_ISREG(input.st_mode)) { errno=EINVAL; return -1; }
    int flags=fcntl(out,F_GETFL);
    if (flags<0) return -1;
    if (flags&O_APPEND) { errno=EINVAL; return -1; }
    if (!count) return 0;
    unsigned char buffer[8192];
    size_t requested=count<sizeof buffer ? count : sizeof buffer;
    ssize_t n=offset ? guest_read_at(in,buffer,requested,*offset) : read(in,buffer,requested);
    if (n<=0) return n;
    ssize_t sent=write(out,buffer,(size_t)n);
    if (offset) {
        if (sent>0) *offset+=sent;
    } else if (sent<n) {
        int saved=errno;
        if (lseek(in,(sent<0 ? 0 : sent)-n,SEEK_CUR)<0) return -1;
        errno=saved;
    }
    return sent;
}

/* Writes the system files served by gf_redirect: 3 Cortex-A57 cores for
 * applications (cores 0-2) and the process memory as /proc/meminfo. */
static void sys_write(const char *rel,const char *text) {
    char path[160];
    snprintf(path,sizeof(path),"%s/%s",SYS_TREE,rel);
    FILE *f=fopen(path,"w");
    if (f) { fputs(text,f); fclose(f); }
}
void gf_sys_init(unsigned long long total,unsigned long long avail) {
    avail&=~((64ULL<<20)-1);
    mkdir("sdmc:/switch/gambonanza/sys",0777);
    mkdir(SYS_TREE "/cpu",0777);
    char text[2048]; size_t n=0;
    struct stat cst;
    int have_cpuinfo=!stat(SYS_TREE "/cpuinfo",&cst);
    for (int c=0;c<3;++c)
        n+=(size_t)snprintf(text+n,sizeof(text)-n,
            "processor\t: %d\nBogoMIPS\t: 38.40\nFeatures\t: fp asimd evtstrm aes pmull sha1 sha2 crc32\n"
            "CPU implementer\t: 0x41\nCPU architecture: 8\nCPU variant\t: 0x1\nCPU part\t: 0xd07\nCPU revision\t: 1\n\n",c);
    snprintf(text+n,sizeof(text)-n,"Hardware\t: Nintendo Switch (Tegra X1)\n");
    if (!have_cpuinfo) sys_write("cpuinfo",text);
    snprintf(text,sizeof(text),"MemTotal:       %llu kB\nMemFree:        %llu kB\nMemAvailable:   %llu kB\n"
             "Buffers:               0 kB\nCached:                0 kB\nSwapTotal:             0 kB\nSwapFree:              0 kB\n",
             total/1024,avail/1024,avail/1024);
    {   /* Rewritten only when it changes: the free memory is rounded to
         * 64 MB above, so a normal launch leaves the SD card untouched. */
        char old[sizeof(text)]={0};
        FILE *f=fopen(SYS_TREE "/meminfo","r");
        size_t got=f ? fread(old,1,sizeof(old)-1,f) : 0;
        if (f) fclose(f);
        if (got!=strlen(text) || memcmp(old,text,got)) sys_write("meminfo",text);
    }
    /* The CPU files never change: written once (0.3 s on the SD card). */
    struct stat st;
    if (!stat(SYS_TREE "/cpu/cpu2/cpufreq/scaling_cur_freq",&st)) return;
    sys_write("cpu/possible","0-2\n"); sys_write("cpu/present","0-2\n");
    sys_write("cpu/online","0-2\n"); sys_write("cpu/offline","\n"); sys_write("cpu/kernel_max","2\n");
    for (int c=0;c<3;++c) {
        char d[64];
        snprintf(d,sizeof(d),"%s/cpu/cpu%d",SYS_TREE,c); mkdir(d,0777);
        snprintf(d,sizeof(d),"%s/cpu/cpu%d/cpufreq",SYS_TREE,c); mkdir(d,0777);
        snprintf(d,sizeof(d),"cpu/cpu%d/cpu_capacity",c); sys_write(d,"1024\n");
        snprintf(d,sizeof(d),"cpu/cpu%d/online",c); sys_write(d,"1\n");
        snprintf(d,sizeof(d),"cpu/cpu%d/cpufreq/cpuinfo_max_freq",c); sys_write(d,"1020000\n");
        snprintf(d,sizeof(d),"cpu/cpu%d/cpufreq/cpuinfo_min_freq",c); sys_write(d,"1020000\n");
        snprintf(d,sizeof(d),"cpu/cpu%d/cpufreq/scaling_max_freq",c); sys_write(d,"1020000\n");
        snprintf(d,sizeof(d),"cpu/cpu%d/cpufreq/scaling_cur_freq",c); sys_write(d,"1020000\n");
    }
}
