#include "diag.h"
#ifdef __APPLE__
#include <xlocale.h>
#endif
#include "port_libc.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <unistd.h>
#include <limits.h>
int portSigEmpty(uint64_t *bits) { if (!bits) {errno=22;return -1;} *bits=0; return 0; }
static int change_signal(uint64_t *bits,int signo,int add) {
    if (!bits || signo<1 || signo>64) {errno=EINVAL;return -1;}
    uint64_t mask=UINT64_C(1)<<(signo-1);
    if (add) *bits |= mask;
    else *bits &= ~mask;
    return 0;
}
int portSigAdd(uint64_t *bits,int signo) {return change_signal(bits,signo,1);}
int portSigDel(uint64_t *bits,int signo) {return change_signal(bits,signo,0);}
int portSigFill(uint64_t *bits) {
    if (!bits) {errno=EINVAL;return -1;}
    *bits=UINT64_MAX;return 0;
}
size_t portCheckedStrlen(const char *text,size_t capacity) {
    if (capacity==SIZE_MAX) return strlen(text);
    size_t n=strnlen(text,capacity);
    if (n==capacity) abort();
    return n;
}
static void check_fd(int fd,size_t size) {
    if (fd<0 || fd>=1024 || ((unsigned)fd/64+1)*8>size) abort();
}
void portFdSet(int fd,void *set,size_t size) {
    check_fd(fd,size); ((uint64_t *)set)[fd/64]|=UINT64_C(1)<<(fd%64);
}
int portFdIsset(int fd,const void *set,size_t size) {
    check_fd(fd,size); return (((const uint64_t *)set)[fd/64]>>(fd%64))&1;
}
void portAssert(const char *file,int line,const char *fn,const char *expr) {
    diag_log("GUEST_ASSERT %s:%d: %s: %s",file ? file : "",line,fn ? fn : "",expr ? expr : ""); abort();
}
void portStackFail(void) { diag_log("GUEST_STACK_CHECK_FAILED caller=%p",__builtin_return_address(0)); abort(); }
int portAtfork(void (*a)(void),void (*b)(void),void (*c)(void),void *dso) {
    /* There is no fork in the console process. Callbacks will never be needed. */
    (void)a;(void)b;(void)c;(void)dso; return 0;
}
void portAbortMessage(const char *s) { if (s) diag_log("GUEST_ABORT_MESSAGE %s",s); }
void portOpenLog(const char *name,int options,int facility) { (void)name;(void)options;(void)facility; }
void portSyslog(int priority,const char *fmt,...) {
    char text[512]; va_list ap; va_start(ap,fmt); vsnprintf(text,sizeof(text),fmt,ap); va_end(ap);
    diag_log("SYSLOG %d %s",priority,text);
}
void portCloseLog(void) { fflush(stderr); }
int portStrerrorR(int err,char *dst,size_t cap) {
    const char *s=strerror(err);
    if (!cap) return 34;
    size_t len=strlcpy(dst,s ? s : "Unknown error",cap);
    return len<cap ? 0 : 34;
}
char *portErrString(int err,char *dst,size_t cap) {
    if (cap) { portStrerrorR(err,dst,cap); return dst; }
    return strerror(err);
}
typedef struct { uint64_t ino; int64_t off; uint16_t reclen; uint8_t type; char name[256]; } GuestDirent;
_Static_assert(offsetof(GuestDirent,name)==19,"Bionic dirent64");
/* macOS leaves "._name" AppleDouble files and .DS_Store on FAT cards it
 * copies to. The game never sees them: Unity's first-launch copy of
 * Managed/ into files/il2cpp failed on "._Resources" and stopped with a
 * "Not enough storage space" dialog (black screen). */
static int mac_metadata(const char *name) {
    return (name[0]=='.' && name[1]=='_') || !strcmp(name,".DS_Store");
}
void *portReadDir(DIR *dir) {
    static _Thread_local GuestDirent out;
    struct dirent *entry;
    do entry=readdir(dir); while (entry && mac_metadata(entry->d_name));
    if (!entry) return NULL;
    size_t n=strnlen(entry->d_name,sizeof(out.name));
    if (n>=sizeof(out.name)) { errno=36; return NULL; }
    out=(GuestDirent){.ino=entry->d_ino,.reclen=(uint16_t)((19+n+1+7)&~7u),.type=entry->d_type};
    memcpy(out.name,entry->d_name,n+1);
    return &out;
}
/* UTC is the port's local timezone, matching its gmtime adapter. */
GTm *portLocaltimeR(const time_t *s,GTm *out) { return guestGmtimeR(s,out); }
GTm *portLocaltime(const time_t *s) { return guestGmtime(s); }
static struct tm native_tm(const GTm *g) {
    return (struct tm){.tm_sec=g->sec,.tm_min=g->min,.tm_hour=g->hour,.tm_mday=g->day,
        .tm_mon=g->month,.tm_year=g->year,.tm_wday=g->weekday,.tm_yday=g->yearday,.tm_isdst=0};
}
time_t portMktime(GTm *g) {
    /* Normalize months, then count days in Gregorian 400-year cycles. */
    int64_t year=(int64_t)g->year+1900, month=g->month;
    year+=month/12;
    month%=12;
    if (month<0) { month+=12; --year; }
    if (month<2) --year;
    int64_t era=(year>=0 ? year : year-399)/400;
    int64_t y=year-era*400;
    int64_t march_month=(month+10)%12;
    int64_t days=era*146097+y*365+y/4-y/100+(153*march_month+2)/5+g->day-1-719468;
    time_t epoch=((days*24+g->hour)*60+g->min)*60+g->sec;
    if (!guestGmtimeR(&epoch,g)) { errno=75; return -1; }
    return epoch;
}
size_t portStrftime(char *out,size_t cap,const char *fmt,const GTm *g) {
    struct tm t=native_tm(g);
    return strftime(out,cap,fmt,&t);
}
size_t portStrftimeL(char *out,size_t cap,const char *fmt,const GTm *g,locale_t loc) {
    struct tm t=native_tm(g);
    return strftime_l(out,cap,fmt,&t,loc);
}
static const int locale_categories[]={LC_CTYPE,LC_NUMERIC,LC_TIME,LC_COLLATE,LC_MONETARY,LC_MESSAGES,LC_ALL};
char *portSetLocale(int c,const char *name) {
    if ((unsigned)c>=sizeof(locale_categories)/sizeof(*locale_categories)) {errno=22;return NULL;}
    return setlocale(locale_categories[c],name);
}
locale_t portNewLocale(int mask,const char *name,locale_t base) {
    const int masks[]={LC_CTYPE_MASK,LC_NUMERIC_MASK,LC_TIME_MASK,LC_COLLATE_MASK,LC_MONETARY_MASK,LC_MESSAGES_MASK};
    int native=0;
    for (unsigned i=0;i<6;i++) if (mask&(1<<i)) native|=masks[i];
    if (mask==0x1fbf || mask==0x7fffffff) native=LC_ALL_MASK;
    else if (mask&~63) { errno=22; return (locale_t)0; }
    return newlocale(native,name,base);
}
int portProcId(void) { return 1; }
int portThreadId(void) {
    static atomic_int next=2;
    static _Thread_local int id;
    if (!id) id=atomic_fetch_add(&next,1);
    return id;
}
char *portBasename(char *path) {
    if (!path || !*path) return ".";
    char *end=path+strlen(path);
    while (end>path+1 && end[-1]=='/') --end;
    if (*end) *end=0;
    while (end>path && end[-1]!='/') --end;
    return *end ? end : path;
}
