#define _GNU_SOURCE 1
#include "group.h"
#include "guest_modules.h"
#include "unity_runtime.h"
#include "guest_dl.h"
#include "compat.h"
#include "platform.h"
#include "offline_lock.h"
#include "guest_sync.h"
#include "guest_services.h"
#include "guest_files.h"
#include "guest_utf.h"
#include "posix_tail.h"
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <stdlib.h>
#include <ctype.h>
#include <sys/types.h>
_Static_assert(sizeof(off_t)==8,"64-bit stream offsets required");
#include <math.h>
#include <strings.h>
#include <wchar.h>
#include <time.h>
#include <zlib.h>
#include <stddef.h>
_Static_assert(sizeof(z_stream)==112 && offsetof(z_stream, opaque)==80, "z_stream LP64 layout");
#include <string.h>

typedef struct {
    unsigned owner, provider;
    uint32_t slot, value;
    int64_t addend;
} Binding;
#include "port_os.h"
#include "standard_streams.h"
#include "port_memory.h"
#include "unity_runtime.h"
#include "mobile.h"
#include "mobile_loop.h"
#include "port_threads.h"
#include "diag.h"
#include "port_signals.h"
#include "extra_imports.h"
#include "offline_net.h"
#include "port_libc.h"
#include <pthread.h>
#include <libgen.h>
#include <sys/stat.h>
#include <utime.h>
#include <wctype.h>
#include <setjmp.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif
_Static_assert(sizeof(jmp_buf)<=256,"Bionic arm64 jump buffer capacity");
#ifdef __SWITCH__
#include <switch/display/native_window.h>
#include <EGL/egl.h>
#include <stdatomic.h>
static atomic_uint guest_swaps;
unsigned unity_swap_count(void) { return atomic_load(&guest_swaps); }
static EGLBoolean counted_swap(EGLDisplay d, EGLSurface s) {
    EGLBoolean ok=eglSwapBuffers(d,s);
    unsigned n=ok ? atomic_fetch_add(&guest_swaps,1)+1 : 0;
    if (!ok || n<=3) diag_log("EGL_SWAP ok=%u count=%u error=0x%x",ok,n,ok ? 0 : eglGetError());
    return ok;
}
/* EGL set-up calls are logged with their results (diag.c). */
static EGLDisplay logged_get_display(EGLNativeDisplayType id) {
    EGLDisplay d=eglGetDisplay(id); diag_log("EGL_GET_DISPLAY result=%p",d); return d;
}
static EGLBoolean logged_initialize(EGLDisplay d,EGLint *major,EGLint *minor) {
    EGLBoolean ok=eglInitialize(d,major,minor);
    diag_log("EGL_INITIALIZE ok=%u version=%d.%d error=0x%x",ok,major ? *major : -1,minor ? *minor : -1,ok ? 0 : eglGetError());
    return ok;
}
/* uGUI's Mask component clips with the stencil buffer: without stencil
 * bits, masked UI (the gachapon's middle "PRENDRE" button) is not drawn.
 * Window configs are asked for 8 stencil bits; Unity's own request is used
 * unchanged if no config has them. */
static EGLBoolean logged_choose_config(EGLDisplay d,const EGLint *attr,EGLConfig *cfg,EGLint size,EGLint *count) {
    EGLint want_depth=-1,want_stencil=-1,surface=EGL_WINDOW_BIT,n=0;
    for (const EGLint *p=attr;p && *p!=EGL_NONE && n<62;p+=2,n+=2) {
        if (p[0]==EGL_DEPTH_SIZE) want_depth=p[1];
        if (p[0]==EGL_STENCIL_SIZE) want_stencil=p[1];
        if (p[0]==EGL_SURFACE_TYPE) surface=p[1];
    }
    EGLBoolean ok=EGL_FALSE; int forced=0;
    if (attr && want_stencil<8 && (surface & EGL_WINDOW_BIT)) {
        EGLint copy[66]; int k=0;
        for (const EGLint *p=attr;*p!=EGL_NONE && k<60;p+=2)
            if (p[0]!=EGL_STENCIL_SIZE) { copy[k++]=p[0]; copy[k++]=p[1]; }
        copy[k++]=EGL_STENCIL_SIZE; copy[k++]=8; copy[k]=EGL_NONE;
        EGLint got=0;
        ok=eglChooseConfig(d,copy,cfg,size,&got);
        if (ok && got>0) { forced=1; if (count) *count=got; }
    }
    if (!forced) ok=eglChooseConfig(d,attr,cfg,size,count);
    diag_log("EGL_CHOOSE_CONFIG ok=%u count=%d want_depth=%d want_stencil=%d forced_stencil=%d",
             ok,count ? *count : -1,want_depth,want_stencil,forced);
    return ok;
}
static EGLContext logged_create_context(EGLDisplay d,EGLConfig c,EGLContext share,const EGLint *attr) {
    EGLContext ctx=eglCreateContext(d,c,share,attr);
    diag_log("EGL_CREATE_CONTEXT result=%p share=%p error=0x%x",ctx,share,ctx ? 0 : eglGetError());
    return ctx;
}
/* Mesa sizes a Switch window surface only when its first buffer is
 * dequeued, so EGL_WIDTH/EGL_HEIGHT read 0 right after creation. Unity
 * takes the screen size from that query once and then rendered into a
 * 0x0 viewport ("Camera rect 0 0 0 0"): answer with the NWindow size. */
static EGLBoolean sized_query_surface(EGLDisplay d,EGLSurface s,EGLint attr,EGLint *value) {
    EGLBoolean ok=eglQuerySurface(d,s,attr,value);
    if (ok && value && (attr==EGL_WIDTH || attr==EGL_HEIGHT) && *value<=0) {
        u32 w=0,h=0;
        NWindow *win=nwindowGetDefault();
        if (nwindowIsValid(win) && R_SUCCEEDED(nwindowGetDimensions(win,&w,&h)) && w && h) {
            EGLint pb=0;
            /* Pbuffers keep their own size: only window surfaces are fixed. */
            if (!eglQuerySurface(d,s,EGL_LARGEST_PBUFFER,&pb) || !pb) *value=(EGLint)(attr==EGL_WIDTH ? w : h);
        }
    }
    static atomic_uint logged;
    if (attr==EGL_WIDTH || attr==EGL_HEIGHT) {
        if (atomic_fetch_add(&logged,1)<8)
            diag_log("EGL_QUERY_SURFACE surface=%p %s=%d ok=%u",s,attr==EGL_WIDTH ? "width" : "height",value ? *value : -1,ok);
    }
    return ok;
}
/* The guest's sleeps are safe points: a thread sleeping in Unity code still
 * answers Boehm's stop-the-world signal at once (port_signals.c). */
static int guest_nanosleep(const struct timespec *req,struct timespec *rem) {
    if (!req || req->tv_nsec<0 || req->tv_nsec>=1000000000L || req->tv_sec<0) { errno=22; return -1; }
    int64_t ns=(int64_t)req->tv_sec*1000000000LL+req->tv_nsec;
    if (ns<=0) { psig_safepoint(); sched_yield(); }
    else psig_sleep_ns(ns);
    if (rem) *rem=(struct timespec){0,0};
    return 0;
}
static int guest_usleep(unsigned us) {
    struct timespec t={us/1000000,(long)(us%1000000)*1000};
    return guest_nanosleep(&t,NULL);
}
static int guest_sched_yield(void) { psig_safepoint(); return sched_yield(); }
static EGLSurface logged_window_surface(EGLDisplay d,EGLConfig c,EGLNativeWindowType w,const EGLint *attr) {
    EGLSurface s=eglCreateWindowSurface(d,c,w,attr);
    EGLint sw=0,sh=0;
    if (s) { eglQuerySurface(d,s,EGL_WIDTH,&sw); eglQuerySurface(d,s,EGL_HEIGHT,&sh); }
    diag_log("EGL_WINDOW_SURFACE result=%p window=%p size=%dx%d error=0x%x",s,(void *)w,sw,sh,s ? 0 : eglGetError());
    /* The framebuffer Unity draws into: uGUI masks need its stencil bits. */
    EGLint r=0,g=0,b=0,a=0,depth=0,stencil=0,samples=0;
    eglGetConfigAttrib(d,c,EGL_RED_SIZE,&r); eglGetConfigAttrib(d,c,EGL_GREEN_SIZE,&g);
    eglGetConfigAttrib(d,c,EGL_BLUE_SIZE,&b); eglGetConfigAttrib(d,c,EGL_ALPHA_SIZE,&a);
    eglGetConfigAttrib(d,c,EGL_DEPTH_SIZE,&depth); eglGetConfigAttrib(d,c,EGL_STENCIL_SIZE,&stencil);
    eglGetConfigAttrib(d,c,EGL_SAMPLES,&samples);
    diag_log("EGL_WINDOW_CONFIG rgba=%d%d%d%d depth=%d stencil=%d samples=%d",r,g,b,a,depth,stencil,samples);
    return s;
}
static EGLSurface logged_pbuffer(EGLDisplay d,EGLConfig c,const EGLint *attr) {
    EGLSurface s=eglCreatePbufferSurface(d,c,attr);
    diag_log("EGL_PBUFFER_SURFACE result=%p error=0x%x",s,s ? 0 : eglGetError());
    return s;
}
static EGLBoolean logged_make_current(EGLDisplay d,EGLSurface draw,EGLSurface read,EGLContext ctx) {
    EGLBoolean ok=eglMakeCurrent(d,draw,read,ctx);
    static atomic_uint calls;
    if (atomic_fetch_add(&calls,1)<12 || !ok)
        diag_log("EGL_MAKE_CURRENT ok=%u draw=%p ctx=%p error=0x%x",ok,draw,ctx,ok ? 0 : eglGetError());
    return ok;
}
/* File access by the guest: failures, and the first writes, go to boot.log. */
static atomic_uint file_logs;
static int file_log_ok(void) { return atomic_fetch_add(&file_logs,1)<200; }
/* Unity's own data under persistentDataPath/Unity (Analytics event
 * archives, PerformanceReporting) only feeds online services the port
 * never reaches: writes there are refused (EACCES) to spare the SD card.
 * The game's saves (files/save.*, settings.json) are not affected. */
static int discarded_write(const char *p) {
    if (!p || !strstr(p,"/files/Unity/")) return 0;
    static atomic_uint logged;
    if (atomic_fetch_add(&logged,1)<6) diag_log("FILE_WRITE_DISCARDED path=%s",p);
    errno=13; /* EACCES */
    return 1;
}
static FILE *logged_fopen(const char *p,const char *mode) {
    if (mode && strpbrk(mode,"wa+") && discarded_write(p)) return NULL;
    char rbuf[512]; const char *rp=gf_redirect(p,rbuf,sizeof(rbuf));
    FILE *f=fopen(rp,mode);
    int e=errno;
    if ((!f || (mode && strpbrk(mode,"wa+"))) && file_log_ok()) diag_log("FILE_FOPEN path=%s mode=%s ok=%d errno=%d",p ? p : "(null)",mode ? mode : "",f!=NULL,f ? 0 : e);
    errno=e;
    return f;
}
static int logged_mkdir(const char *p,mode_t m) {
    if (discarded_write(p)) return -1;
    int rc=mkdir(p,m), e=errno;
    if (file_log_ok()) diag_log("FILE_MKDIR path=%s rc=%d errno=%d",p ? p : "(null)",rc,rc ? e : 0);
    errno=e; return rc;
}
static int logged_access(const char *p,int m) {
    char rbuf[512]; const char *rp=gf_redirect(p,rbuf,sizeof(rbuf));
    int rc=access(rp,m), e=errno;
    if (rc && file_log_ok()) diag_log("FILE_ACCESS path=%s mode=%d errno=%d",p ? p : "(null)",m,e);
    errno=e; return rc;
}
static DIR *logged_opendir(const char *p) {
    char rbuf[512]; const char *rp=gf_redirect(p,rbuf,sizeof(rbuf));
    DIR *d=opendir(rp); int e=errno;
    if (!d && file_log_ok()) diag_log("FILE_OPENDIR path=%s errno=%d",p ? p : "(null)",e);
    errno=e; return d;
}
/* POSIX rename replaces an existing destination; the SD card's FAT
 * driver refuses with EEXIST. The game saves through "save.x.tmp" ->
 * "save.x", so .NET threw "IOException: File exists" and the save (and
 * the Play button behind it) failed. Replace a regular file by hand. */
static int logged_rename(const char *a,const char *b) {
    int rc=rename(a,b), e=errno;
    int replaced=0;
    if (rc && a && b && strcmp(a,b)) {
        struct stat src, dst;
        if (!stat(a,&src) && !stat(b,&dst) && S_ISREG(dst.st_mode) && S_ISREG(src.st_mode)) {
            if (!unlink(b)) { rc=rename(a,b); e=errno; replaced=1; }
        } else if (!stat(a,&src) && !stat(b,&dst) && S_ISDIR(src.st_mode) && S_ISDIR(dst.st_mode)) {
            /* An empty destination directory is replaced too. */
            if (!rmdir(b)) { rc=rename(a,b); e=errno; replaced=1; }
        }
    }
    static atomic_uint logged;
    if ((rc || replaced) && atomic_fetch_add(&logged,1)<40)
        diag_log("FILE_RENAME from=%s to=%s rc=%d replaced=%d errno=%d",a ? a : "(null)",b ? b : "(null)",rc,replaced,rc ? e : 0);
    errno=e; return rc;
}
static int logged_stat(const char *p,GStat *out) {
    int rc=gfStat(p,out), e=errno;
    if (rc && file_log_ok()) diag_log("FILE_STAT path=%s errno=%d",p ? p : "(null)",e);
    errno=e; return rc;
}
static int logged_open(const char *p,int flags,...) {
    va_list ap; va_start(ap,flags); unsigned mode=va_arg(ap,unsigned); va_end(ap);
    if (((flags & 3) || (flags & 0x40)) && discarded_write(p)) return -1;   /* write access or O_CREAT */
    int fd=gfOpen(p,flags,mode), e=errno;
    if ((fd<0 || (flags & 3)) && file_log_ok()) diag_log("FILE_OPEN path=%s flags=0x%x fd=%d errno=%d",p ? p : "(null)",flags,fd,fd<0 ? e : 0);
    errno=e; return fd;
}
static char *redirected_realpath(const char *p,char *out) {
    char rbuf[512]; const char *rp=gf_redirect(p,rbuf,sizeof(rbuf));
    char *r=realpath(rp,out);
    if (!r && file_log_ok()) diag_log("FILE_REALPATH path=%s errno=%d",p ? p : "(null)",errno);
    return r;
}
#define realpath redirected_realpath
static ssize_t logged_write(int fd,const void *b,size_t n) {
    ssize_t r=write(fd,b,n); int e=errno;
    if (r<0 || (size_t)r!=n) { if (file_log_ok()) diag_log("FILE_WRITE fd=%d want=%zu got=%zd errno=%d",fd,n,r,r<0 ? e : 0); }
    errno=e; return r;
}
static ssize_t logged_read(int fd,void *b,size_t n) {
    ssize_t r=read(fd,b,n); int e=errno;
    if (r<0 && file_log_ok()) diag_log("FILE_READ fd=%d want=%zu errno=%d",fd,n,e);
    errno=e; return r;
}
static off_t logged_lseek(int fd,off_t o,int w) {
    off_t r=lseek(fd,o,w); int e=errno;
    if (r<0 && file_log_ok()) diag_log("FILE_LSEEK fd=%d off=%lld whence=%d errno=%d",fd,(long long)o,w,e);
    errno=e; return r;
}
static int logged_unlink(const char *p) {
    int rc=unlink(p), e=errno;
    if (file_log_ok()) diag_log("FILE_UNLINK path=%s rc=%d errno=%d",p ? p : "(null)",rc,rc ? e : 0);
    errno=e; return rc;
}
static int logged_rmdir(const char *p) {
    int rc=rmdir(p), e=errno;
    if (file_log_ok()) diag_log("FILE_RMDIR path=%s rc=%d errno=%d",p ? p : "(null)",rc,rc ? e : 0);
    errno=e; return rc;
}
static int logged_remove(const char *p) {
    int rc=remove(p), e=errno;
    if (file_log_ok()) diag_log("FILE_REMOVE path=%s rc=%d errno=%d",p ? p : "(null)",rc,rc ? e : 0);
    errno=e; return rc;
}
static int logged_ftruncate(int fd,off_t n) {
    int rc=ftruncate(fd,n), e=errno;
    if (rc && file_log_ok()) diag_log("FILE_FTRUNCATE fd=%d len=%lld errno=%d",fd,(long long)n,e);
    errno=e; return rc;
}
static int logged_fsync(int fd) {
    int rc=fsync(fd), e=errno;
    if (rc && file_log_ok()) diag_log("FILE_FSYNC fd=%d errno=%d",fd,e);
    errno=e; return rc;
}
#define write logged_write
#define read logged_read
#define lseek logged_lseek
#define unlink logged_unlink
#define rmdir logged_rmdir
#define remove logged_remove
#define ftruncate logged_ftruncate
#define fsync logged_fsync
static void logged_abort(void) {
    diag_log("GUEST_ABORT caller=%p",__builtin_return_address(0));
    abort();
}
static void logged_exit(int code) {
    diag_log("GUEST_EXIT code=%d caller=%p",code,__builtin_return_address(0));
    exit(code);
}
#define abort logged_abort
#define exit logged_exit
#define fopen logged_fopen
#define mkdir logged_mkdir
#define access logged_access
#define opendir logged_opendir
#define rename logged_rename
#define gfStat logged_stat
#define gfOpen logged_open
#define eglSwapBuffers counted_swap
#define eglGetDisplay logged_get_display
#define eglInitialize logged_initialize
#define eglChooseConfig logged_choose_config
#define eglCreateContext logged_create_context
#define eglCreateWindowSurface logged_window_surface
#define eglCreatePbufferSurface logged_pbuffer
#define eglMakeCurrent logged_make_current
#define eglQuerySurface sized_query_surface
#define nanosleep guest_nanosleep
#define usleep guest_usleep
#define sched_yield guest_sched_yield
#define EGL_ADDRESS(fn) ((uintptr_t)&fn)
#else
#define EGL_ADDRESS(fn) ((uintptr_t)0)
#endif
#include "binding_plan.inc"
#undef fopen
#undef abort
#undef exit
#undef write
#undef read
#undef lseek
#undef unlink
#undef rmdir
#undef remove
#undef ftruncate
#undef fsync
#undef realpath
#undef mkdir
#undef access
#undef opendir
#undef rename
#undef gfStat
#undef gfOpen
#undef eglSwapBuffers
#undef eglGetDisplay
#undef eglInitialize
#undef eglChooseConfig
#undef eglCreateContext
#undef eglCreateWindowSurface
#undef eglCreatePbufferSurface
#undef nanosleep
#undef usleep
#undef sched_yield
#undef eglMakeCurrent

typedef struct {
    uint8_t *data;
    size_t size;
    uint64_t low;
    uint8_t *staged;     /* heap copy, kept after the image moved */
} Image;
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
static Image images[COUNT(names)];

void *lookup_host_symbol(const char *provider,const char *name) {
    for (size_t i=0;i<COUNT(host_functions);i++)
        if (!strcmp(host_names[i],name) && !strcmp(host_providers[i],provider))
            return (void *)host_functions[i];
    return NULL;
}

int retain_image(const char *path,uint8_t *data,size_t size,uint64_t low) {
    const char *name=strrchr(path,'/');
    name=name ? name+1 : path;
    for (size_t i=0;i<COUNT(names);i++) {
        if (!strcmp(name,names[i]) && !images[i].data) {
            images[i]=(Image){data,size,low,NULL};
            return 0;
        }
    }
    return 1;
}

static uint8_t *address(Image *image,uint64_t va,size_t length) {
    if (!image->data || va<image->low) return NULL;
    uint64_t offset=va-image->low;
    if (offset>image->size || length>image->size-offset) return NULL;
    return image->data+offset;
}

/* PT_PHDR must be backed by the staged image. Some modules begin above zero. */
static int module_phdr(size_t i,PortPhdrInfo *out) {
    Image *im=&images[i];
    if (!im->data || im->size<64 || memcmp(im->data,"\177ELF",4)) return 0;
    uint64_t off;
    uint16_t count,stride;
    memcpy(&off,im->data+32,8); memcpy(&stride,im->data+54,2); memcpy(&count,im->data+56,2);
    if (stride!=56 || off>im->size || count>(im->size-off)/56) return 0;
    *out=(PortPhdrInfo){(uintptr_t)im->data-im->low,names[i],im->data+off,count};
    return 1;
}
int portIteratePhdr(int (*callback)(PortPhdrInfo *,size_t,void *),void *data) {
    for (size_t i=0;i<COUNT(images);++i) {
        PortPhdrInfo info;
        if (module_phdr(i,&info)) {
            int rc=callback(&info,sizeof(info),data);
            if (rc) return rc;
        }
    }
    return 0;
}
int portDlAddr(const void *p,PortDlInfo *out) {
    for (size_t i=0;i<COUNT(images);++i) {
        PortPhdrInfo info;
        if (!module_phdr(i,&info)) continue;
        for (unsigned j=0;j<info.phnum;++j) {
            const uint8_t *ph=(const uint8_t *)info.phdr+56*j;
            uint32_t type; uint64_t va,n;
            memcpy(&type,ph,4); memcpy(&va,ph+16,8); memcpy(&n,ph+40,8);
            uintptr_t start=info.base+va;
            if (type==1 && (uintptr_t)p>=start && (uintptr_t)p-start<n) {
                *out=(PortDlInfo){names[i],(void *)info.base,NULL,NULL};
                return 1;
            }
        }
    }
    return 0;
}

#include "math_checks.inc"
#include "zlib_slots.inc"

static int check_inflate(FILE *log) {
    static const unsigned char compressed[] = {0x78, 0x9c, 0x73, 0x4f, 0xcc, 0x4d, 0xca, 0xcf, 0x4b, 0xcc, 0xab, 0x4a, 0x54, 0x30, 0xd0, 0x33, 0x53, 0x4, 0x0, 0x2b, 0xa4, 0x4, 0xd4};
    char output[32] = {0};
    z_stream stream = {0};
    stream.next_in = (Bytef *)compressed;
    stream.avail_in = sizeof(compressed);
    stream.next_out = (Bytef *)output;
    stream.avail_out = sizeof(output);
    int (*init)(z_streamp, int, const char *, int);
    int (*step)(z_streamp, int);
    int (*end)(z_streamp);
    uintptr_t funcs[3];
    for (size_t i = 0; i < COUNT(funcs); ++i) {
        uint8_t *slot = address(&images[1], z_slots[i], sizeof(funcs[i]));
        if (!slot) return 10;
        memcpy(&funcs[i], slot, sizeof(funcs[i]));
    }
    memcpy(&init, &funcs[0], sizeof(init));
    memcpy(&step, &funcs[1], sizeof(step));
    memcpy(&end, &funcs[2], sizeof(end));
    fputs("ZLIB_STREAM_ENTER\n", log);
    diag_flush(log);
    int rc = init(&stream, 15, ZLIB_VERSION, sizeof(stream));
    if (rc != Z_OK) {
        fprintf(log, "ZLIB_INIT_ERROR rc=%d\n", rc);
        return 11;
    }
    rc = step(&stream, Z_FINISH);
    int ok = rc == Z_STREAM_END && stream.total_out == 15 && !memcmp(output, "Gambonanza 0.6!", 15);
    int closed = end(&stream);
    fprintf(log, "ZLIB_STREAM_RESULT inflate=%d end=%d content_ok=%d\n", rc, closed, ok);
    return ok && closed == Z_OK ? 0 : 12;
}

#include "stream_slots.inc"

static int check_stream(FILE *log, const char *path) {
    uintptr_t functions[COUNT(stream_slots)];
    for (size_t i = 0; i < COUNT(stream_slots); ++i) {
        uint8_t *slot = address(&images[1], stream_slots[i], sizeof(uintptr_t));
        if (!slot) return 14;
        memcpy(&functions[i], slot, sizeof(uintptr_t));
    }
    FILE *(*open_stream)(const char *,const char *) = (void *)functions[0];
    size_t (*read_stream)(void *,size_t,size_t,FILE *) = (void *)functions[1];
    int (*seek_stream)(FILE *,off_t,int) = (void *)functions[2];
    off_t (*tell_stream)(FILE *) = (void *)functions[3];
    int (*close_stream)(FILE *) = (void *)functions[4];
    fputs("UNITY_STREAM_ENTER\n", log);
    diag_flush(log);
    FILE *stream = open_stream(path, "rb");
    if (!stream) return 15;
    unsigned char header[4];
    int ok = read_stream(header,1,4,stream)==4 && !memcmp(header,"PK\003\004",4)
             && tell_stream(stream)==4 && seek_stream(stream,0,SEEK_SET)==0
             && tell_stream(stream)==0;
    int closed = close_stream(stream);
    fprintf(log,"UNITY_STREAM_RESULT passed=%d\n",ok && closed==0);
    return ok && closed==0 ? 0 : 16;
}

#include "platform_slots.inc"

int check_platform(FILE *log, const char *path) {
    uintptr_t f[COUNT(platform_slots)];
    for (size_t i=0;i<COUNT(f);++i) {
        uint8_t *slot=address(&images[1],platform_slots[i],sizeof(f[i]));
        if (!slot) return 20;
        memcpy(&f[i],slot,sizeof(f[i]));
    }
    int (*duplicate)(int)=(void *)f[0];
    ssize_t (*read_bytes)(int,void *,size_t)=(void *)f[1];
    int (*close_fd)(int)=(void *)f[2];
    off_t (*seek_fd)(int,off_t,int)=(void *)f[3];
    int (*clock_time)(int,struct timespec *)=(void *)f[4];
    int (*wall_time)(GuestTimeval *,void *)=(void *)f[5];
    int (*page_size)(void)=(void *)f[6];
    FILE **out=(FILE **)f[7];
    FILE *stream=fopen(path,"rb");
    if (!stream) return 20;
    int fd=duplicate(fileno(stream));
    char signature[4];
    int io_ok=fd>=0 && read_bytes(fd,signature,4)==4 && !memcmp(signature,"PK\003\004",4)
              && seek_fd(fd,0,SEEK_SET)==0;
    if (fd>=0 && close_fd(fd)) io_ok=0;
    if (fclose(stream)) io_ok=0;
    struct timespec begin, end;
    GuestTimeval wall;
    int clock_ok=!clock_time(1,&begin) && !clock_time(1,&end)
        && (end.tv_sec>begin.tv_sec || (end.tv_sec==begin.tv_sec && end.tv_nsec>=begin.tv_nsec))
        && !wall_time(&wall,NULL) && wall.seconds>0 && wall.microseconds>=0 && wall.microseconds<1000000;
    int (*parse_ip)(int,const char *,void *)=(void *)f[8];
    const char *(*print_ip)(int,const void *,char *,unsigned)=(void *)f[9];
    unsigned char binary[16];
    char printed[48];
    int ip_ok=parse_ip(2,"192.0.2.1",binary)==1 && binary[0]==192 && binary[3]==1
        && print_ip(2,binary,printed,sizeof(printed)) && !strcmp(printed,"192.0.2.1")
        && parse_ip(10,"::1",binary)==1 && binary[15]==1
        && print_ip(10,binary,printed,sizeof(printed)) && !strcmp(printed,"::1")
        && parse_ip(2,"invalid",binary)==0;
    fprintf(log,"IP_CONVERSION_RESULT optional=1 passed=%d\n",ip_ok);
    int page=page_size();
    int ok=io_ok && clock_ok && page>0 && !(page & (page-1)) && out && portStream(*out)==stdout;
    fprintf(log,"PLATFORM_RESULT fd=%d clocks=%d page=%d stdout=%d passed=%d\n",
            io_ok,clock_ok,page,out && portStream(*out)==stdout,ok);
    return ok ? 0 : 20;
}

int bind_group(FILE *log, const char *path) {
    platform_streams_init();
    size_t own[COUNT(names)]={0}, cross[COUNT(names)]={0}, host[COUNT(names)]={0};
    for (size_t i=0;i<COUNT(names);i++)
        if (!images[i].data) return 1;
    size_t target_only=0;
    for (size_t i=0;i<COUNT(plan);i++) {
        Binding b=plan[i];
        if (b.owner>=COUNT(names) || b.provider>COUNT(names)+1) return 2;
        uint8_t *dst=address(&images[b.owner],b.slot,8);
        if (!dst) return 3;
        uintptr_t target;
        if (b.provider==COUNT(names)+1) {
            if (b.value || b.addend) return 4;
            target=0;
        } else if (b.provider==COUNT(names)) {
            if (b.value>=COUNT(host_functions) || b.addend) return 4;
            target=host_functions[b.value];
#ifndef __SWITCH__
            if (!target && !strcmp(host_providers[b.value],"libEGL.so")) { ++target_only; continue; }
#endif
            if (!target) return 4;
            host[b.owner]++;
        } else {
            int64_t effective=(int64_t)b.value+b.addend;
            uint8_t *ptr=address(&images[b.provider],(uint64_t)effective,1);
            if (!ptr) {
                fprintf(log,"BAD_SYMBOL_ADDRESS %s slot=%x\n",names[b.owner],b.slot);
                return 5;
            }
            target=(uintptr_t)ptr;
            if (b.owner==b.provider) own[b.owner]++; else cross[b.owner]++;
        }
        memcpy(dst,&target,sizeof(target));
        uintptr_t readback=0;
        memcpy(&readback,dst,sizeof(readback));
        if (readback!=target) return 6;
    }
    for (size_t i=0;i<COUNT(names);i++)
        fprintf(log,"BOUND %s self=%zu dependency=%zu host=%zu\n",names[i],own[i],cross[i],host[i]);
    fprintf(log,"GROUP_BIND_COMPLETE modules=%zu slots=%zu target_only=%zu\n",COUNT(names),COUNT(plan)-target_only,target_only);
    diag_mark(log,"bind");
    int rc = check_math(log);
    if (!rc) rc = check_inflate(log);
    if (!rc) rc = check_stream(log,path);
    if (!rc) rc = checkFinalImports(log);
    return rc;
}

int prepare_bound_unity(FILE *log) {
    int rc=prepare_unity_runtime(log,images[1].data,images[1].size);
    if (!rc) guest_module_adopt(names[1],unity_runtime_base());
    return rc;
}
size_t staged_count(void) { return COUNT(names); }
const char *staged_name(size_t i) { return i<COUNT(names) ? names[i] : ""; }
const uint8_t *staged_data(size_t i,size_t *size,uint64_t *low) {
    if (i>=COUNT(names)) return NULL;
    *size=images[i].size; *low=images[i].low;
    return images[i].staged ? images[i].staged : images[i].data;
}
void staged_moved(size_t i,uint8_t *dest) {
    if (i>=COUNT(names) || images[i].staged) return;
    images[i].staged=images[i].data;
    images[i].data=dest;
}

void release_group(void) {
    for (size_t i=0;i<COUNT(images);i++) {
        free(images[i].staged ? images[i].staged : images[i].data);
        images[i]=(Image){0};
    }
}

typedef struct { const char *report; size_t symbols,slots; } Evidence;
#include "dependencies.inc"
_Static_assert(COUNT(evidence)==COUNT(names),"dependency report and modules differ");

void report_dependencies(FILE *log) {
    for (size_t i=0;i<COUNT(names);i++) {
        fprintf(log,"DEPENDENCY_BATCH module=%s unique=%zu slots=%zu\n",
                names[i], evidence[i].symbols, evidence[i].slots);
        fputs(evidence[i].report,log);
    }
    fputs("DEPENDENCY_BATCH_END\n",log);
    diag_flush(log);
}

int pending_library(const char *requested,size_t *symbols,size_t *slots) {
    const char *base=strrchr(requested,'/');
    base=base ? base+1 : requested;
    for (size_t i=0;i<COUNT(names);i++) {
        if (images[i].data && !strcmp(names[i],base)) {
            *symbols=evidence[i].symbols;
            *slots=evidence[i].slots;
            return 1;
        }
    }
    return 0;
}
