#include "apk_assets.h"
#include "guest_dl.h"
#include "group.h"
#include "aaudio.h"
#include "guest_modules.h"
#include "diag.h"
#include <limits.h>
#ifdef __SWITCH__
#include <EGL/egl.h>
#endif
#include <stdatomic.h>
#include <string.h>
#include <stdio.h>

/* Virtual handles for the providers actually compiled into this NRO. */
typedef struct { const char *name; atomic_uint refs; } Provider;
static Provider providers[]={{"libc.so",0},{"libm.so",0},{"libz.so",0},{"liblog.so",0},{"libdl.so",0},{"libandroid.so",0},{"libEGL.so",0}
#ifdef __SWITCH__
    ,{"libGLESv2.so",0},{"libGLESv3.so",0},{"libaaudio.so",0}
#endif
};
static _Thread_local char message[192];
static _Thread_local int error_pending;
static void fail(const char *reason,const char *name) {
    snprintf(message,sizeof(message),"%s: %.120s",reason,name ? name : "");
    error_pending=1;
}
char *gDlError(void) {
    if (!error_pending) return NULL;
    error_pending=0;
    return message;
}
const void *jni_vm(void);
void *gDlOpen(const char *name,int flags) {
    if (!(flags & 3) || !name) { fail("unsupported open",name); diag_log("DLOPEN_FAIL name=%s flags=0x%x reason=flags",name ? name : "(null)",flags); return NULL; }
    void *module=guest_module_open(name);
    if (!module) {
        /* Unity plugins ask for "libswappywrapper" or "swappywrapper":
         * Android's linker accepts both, so try the canonical lib<x>.so. */
        const char *b=strrchr(name,'/');
        b=b ? b+1 : name;
        size_t n=strlen(b);
        char canon[160];
        snprintf(canon,sizeof(canon),"%s%s%s",strncmp(b,"lib",3) ? "lib" : "",b,
                 n>3 && !strcmp(b+n-3,".so") ? "" : ".so");
        if (strcmp(canon,b)) module=guest_module_open(canon);
    }
    if (module) {
        diag_log("DLOPEN_MODULE name=%s",name);
        /* Android's System.loadLibrary runs the library's JNI_OnLoad: without
         * it IL2CPP logs "Java VM not initialized" and C# AndroidJNI fails. */
        static void *loaded[16]; static unsigned count;
        int seen=0;
        for (unsigned i=0;i<count;++i) seen|=loaded[i]==module;
        const char *b=strrchr(name,'/'); b=b ? b+1 : name;
        if (!seen && count<16) {
            loaded[count++]=module;
            int (*onload)(const void *,void *)=strstr(b,"unity") ? NULL : (int (*)(const void *,void *))guest_module_sym(module,"JNI_OnLoad");
            if (onload && jni_vm()) {
                int v=onload(jni_vm(),NULL);
                diag_log("MODULE_JNI_ONLOAD name=%s version=0x%x",b,v);
            }
        }
        return module;
    }
    {
        const char *b=strrchr(name,'/');
        if (b) name=b+1;
    }
    for (size_t i=0;i<sizeof(providers)/sizeof(providers[0]);i++) {
        Provider *p=providers+i;
        if (strcmp(name,p->name)) continue;
        unsigned n=atomic_load(&p->refs);
        while (n!=UINT_MAX) {
            if (atomic_compare_exchange_weak(&p->refs,&n,n+1)) {
                if (!n) diag_log("DLOPEN_PROVIDER name=%s",name);
                return p;
            }
        }
        break;
    }
    diag_log("DLOPEN_FAIL name=%s reason=unknown",name);
    fail("provider unavailable",name); return NULL;
}
static Provider *provider_for(void *handle) {
    for (size_t i=0;i<sizeof(providers)/sizeof(providers[0]);i++)
        if (handle==providers+i) return providers+i;
    return NULL;
}
void *gDlSym(void *handle,const char *name) {
    if (guest_module_handle(handle)) {
        void *sym=guest_module_sym(handle,name);
        if (sym) return sym;
        static unsigned misses;
        if (misses++<32) diag_log("DLSYM_MODULE_MISS name=%s",name ? name : "(null)");
        fail("symbol unavailable",name); return NULL;
    }
    Provider *p=provider_for(handle);
    if (p && name && atomic_load(&p->refs)) {
#ifdef __SWITCH__
        if ((!strcmp(p->name,"libGLESv2.so") || !strcmp(p->name,"libGLESv3.so")) &&
            name[0]=='g' && name[1]=='l' && name[2]>='A' && name[2]<='Z') {
            void *entry=(void *)eglGetProcAddress(name);
            if (entry) return entry;
        }
#endif
        if (!strcmp(p->name,"libaaudio.so")) {
            void *entry=aaudio_symbol(name);
            if (entry) return entry;
        }
        if (!strcmp(p->name,"libandroid.so")) {
            void *asset=apk_asset_symbol(name);
            if (asset) return asset;
        }
        void *ptr=lookup_host_symbol(p->name,name);
        if (ptr) return ptr;
    }
    fail("symbol unavailable",name); return NULL;
}
int gDlClose(void *handle) {
    if (guest_module_handle(handle)) return 0;   /* game libraries stay mapped */
    Provider *p=provider_for(handle);
    if (p) {
        unsigned n=atomic_load(&p->refs);
        while (n) if (atomic_compare_exchange_weak(&p->refs,&n,n-1)) return 0;
    }
    fail("invalid handle","dlclose"); return -1;
}
int verify_guest_dl(FILE *log) {
    void *h=gDlOpen("libm.so",2);
    double (*pow_fn)(double,double)=(void *)gDlSym(h,"pow");
    int ok=h && pow_fn && pow_fn(3,3)==27 && !gDlSym(h,"absent") && gDlError() && !gDlError();
    int closed=gDlClose(h);
    ok=ok && !closed && !gDlSym(h,"pow") && gDlError()!=NULL && !gDlError();
    fprintf(log,"LIBDL_PROVIDER_RESULT passed=%d\n",ok);
    return ok ? 0 : 29;
}
