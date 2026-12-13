#include "guest_services.h"
#include "diag.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
struct GProp { const char *name,*value; };
static const GProp props[]={
    {"ro.product.cpu.abi","arm64-v8a"},
    {"ro.product.cpu.abilist64","arm64-v8a"},
    {"ro.product.cpu.abilist","arm64-v8a"},
    /* FMOD picks AAudio only when the SDK level says 27+; others read it too. */
    {"ro.build.version.sdk","33"},
    {"ro.build.version.release","13"},
    {"ro.product.manufacturer","Nintendo"},
    {"ro.product.brand","Nintendo"},
    {"ro.product.model","Switch"},
    {"ro.product.device","nx"},
    {"ro.hardware","nx"},
    {"ro.board.platform","tegra"},
    {"ro.build.type","user"},
    {"ro.debuggable","0"},
    {"ro.kernel.qemu","0"},
    {"ro.opengles.version","196610"},
    {"ro.sf.lcd_density","237"},
    {"af.resampler.quality","4"}
};

const GProp *gpFind(const char *name) {
    for (size_t i=0;i<sizeof(props)/sizeof(props[0]);i++)
        if (!strcmp(name,props[i].name)) return &props[i];
    return NULL;
}
int gpRead(const GProp *p,char *name,char *value) {
    if (name) strcpy(name,p->name);
    strcpy(value,p->value);
    return (int)strlen(value);
}
int gpGet(const char *name,char *value) {
    const GProp *p=gpFind(name);
    if (!p) {
        static unsigned misses;
        if (misses++<24) diag_log("SYSPROP_MISS name=%s",name ? name : "(null)");
        value[0]=0; return 0;
    }
    return gpRead(p,NULL,value);
}
_Static_assert(sizeof(GTm)==56 && offsetof(GTm,offset)==40 && offsetof(GTm,zone)==48,"LP64 struct tm");
GTm *guestGmtimeR(const time_t *epoch,GTm *out) {
    struct tm t;
    if (!gmtime_r(epoch,&t)) return NULL;
    *out=(GTm){t.tm_sec,t.tm_min,t.tm_hour,t.tm_mday,t.tm_mon,t.tm_year,
        t.tm_wday,t.tm_yday,0,0,"GMT"};
    return out;
}
GTm *guestGmtime(const time_t *epoch) {
    static _Thread_local GTm t;
    return guestGmtimeR(epoch,&t);
}
size_t guestMbMax(void) { return 4; }
int guestServiceTest(FILE *log) {
    char name[32],value[92];
    const GProp *p=gpFind("ro.product.cpu.abi");
    int properties=p && gpRead(p,name,value)==9 && !strcmp(name,"ro.product.cpu.abi")
        && !strcmp(value,"arm64-v8a") && gpGet("nx.absent",value)==0 && !*value;
    const time_t leap=951782400;
    GTm t;
    int utc=guestGmtimeR(&leap,&t) && t.year==100 && t.month==1 && t.day==29
        && t.hour==0 && t.offset==0 && !strcmp(t.zone,"GMT");
    fprintf(log,"SERVICES_BATCH properties=%d utc=%d\n",properties,utc);
    return properties && utc ? 0 : 25;
}

#include <errno.h>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <sys/utsname.h>
#endif
int guestUname(GuestUtsName *out) {
    if (!out) { errno=EFAULT; return -1; }
    GuestUtsName result={0};
#ifdef __SWITCH__
    unsigned version=hosversionGet();
    strcpy(result.system,"Horizon");
    strcpy(result.node,"localhost");
    snprintf(result.release,sizeof result.release,"%u.%u.%u",
             HOSVER_MAJOR(version),HOSVER_MINOR(version),HOSVER_MICRO(version));
    strcpy(result.version,result.release);
    strcpy(result.machine,"aarch64");
#else
    struct utsname host;
    if (uname(&host)) return -1;
    snprintf(result.system,sizeof result.system,"%.64s",host.sysname);
    snprintf(result.node,sizeof result.node,"%.64s",host.nodename);
    snprintf(result.release,sizeof result.release,"%.64s",host.release);
    snprintf(result.version,sizeof result.version,"%.64s",host.version);
    snprintf(result.machine,sizeof result.machine,"%.64s",host.machine);
#endif
    *out=result;
    return 0;
}
