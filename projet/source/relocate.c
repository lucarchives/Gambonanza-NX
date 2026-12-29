#include "mobile_loop.h"
#include "apk_assets.h"
#include "relocate.h"
#include <stdatomic.h>
#include <math.h>
#include "player_text.h"
#include "unity_text.h"
#include "unity_runtime.h"
#include "group.h"
#include "port_threads.h"
#include "diag.h"
#include "port_signals.h"
#include <stdlib.h>
#include <setjmp.h>
#include <stdarg.h>
#include <inttypes.h>
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
#include <sys/stat.h>
#include <errno.h>
#endif

/* ELF64 little-endian, supplied by the checksum-pinned Android package. */
static uint64_t read64(const uint8_t *p) { uint64_t v; memcpy(&v,p,8); return v; }
static uint32_t read32(const uint8_t *p) { uint32_t v; memcpy(&v,p,4); return v; }
static uint16_t read16(const uint8_t *p) { uint16_t v; memcpy(&v,p,2); return v; }
static int fits(uint64_t off,uint64_t size,size_t total) {
    return off <= total && size <= total-off;
}

typedef struct {
    const uint8_t *file;
    size_t file_size;
    uint8_t *write;
    uintptr_t base;
    uint64_t low;
    size_t span;
    uint64_t entry;
    size_t relative, local, pending;
} Module;

static int scan_sections(Module *m) {
    uint64_t table=read64(m->file+40);
    unsigned count=read16(m->file+60), stride=read16(m->file+58);
    if (!count || stride<64 || !fits(table,(uint64_t)count*stride,m->file_size)) return 1;
    for (unsigned i=0;i<count;i++) {
        const uint8_t *s=m->file+table+(size_t)i*stride;
        unsigned type=read32(s+4);
        if (type!=4 && type!=11) continue; /* SHT_RELA, SHT_DYNSYM */
        uint64_t pos=read64(s+24), len=read64(s+32);
        if (!fits(pos,len,m->file_size) || read64(s+56)!=24 || len%24) return 2;
        if (type==4 && !(read64(s+8)&2)) continue; /* non-runtime relocations */
        const uint8_t *strings=NULL;
        size_t string_size=0;
        if (type==11) {
            uint32_t link=read32(s+40);
            if (link>=count) return 3;
            const uint8_t *str=m->file+table+link*stride;
            uint64_t begin=read64(str+24), bytes=read64(str+32);
            if (read32(str+4)!=3 || !fits(begin,bytes,m->file_size)) return 3;
            strings=m->file+begin; string_size=bytes;
        }
        const uint8_t *symbols=NULL;
        size_t symbol_count=0;
        if (type==4) {
            uint32_t link=read32(s+40);
            if (link>=count) return 5;
            const uint8_t *sym=m->file+table+(size_t)link*stride;
            uint64_t start=read64(sym+24), bytes=read64(sym+32);
            if (read32(sym+4)!=11 || read64(sym+56)!=24 || bytes%24 ||
                !fits(start,bytes,m->file_size)) return 5;
            symbols=m->file+start;
            symbol_count=bytes/24;
        }
        for (size_t n=0;n<len;n+=24) {
            const uint8_t *r=m->file+pos+n;
            if (type==11) {
                uint32_t name=read32(r);
                if (read16(r+6) && fits(name,sizeof("JNI_OnLoad"),string_size) &&
                    !memcmp(strings+name,"JNI_OnLoad",sizeof("JNI_OnLoad"))) m->entry=read64(r+8);
                continue;
            }
            uint64_t slot=read64(r);
            if (slot<m->low || !fits(slot-m->low,8,m->span)) return 4;
            uint32_t relocation=read32(r+8);
            uint64_t value=m->base + read64(r+16) - m->low;
            if (relocation==1027) m->relative++;
            else {
                uint32_t idx=read32(r+12);
                if (idx>=symbol_count) return 6;
                const uint8_t *sym=symbols+(size_t)idx*24;
                unsigned binding=sym[4]>>4, visibility=sym[5]&3;
                /* Default-visible globals can be interposed at module scope.
                 * Resolve only non-preemptible definitions here. */
                if (!read16(sym+6) || (binding!=0 && visibility==0) ||
                    (relocation!=257 && relocation!=1025 && relocation!=1026) ||
                    (sym[4]&15)==10 || read16(sym+6)>=0xff00) {
                    m->pending++;
                    continue;
                }
                value+=read64(sym+8);
                m->local++;
            }
            memcpy(m->write+(slot-m->low),&value,8);
        }
    }
    return 0;
}

#ifdef __SWITCH__
/* Narrow JNI registration test for the inspected libmain entry point. Its
 * direct calls are AttachCurrentThread, FindClass and RegisterNatives. */
typedef struct { const char *name,*signature; void *function; } Native;
static const void *env_table[236];
static const void **env=env_table;
static FILE *trace;
static uintptr_t active_base;
static size_t active_span;
static int registered;
static int class_token;

static unsigned char (*native_load)(void *,void *,void *);
static const char directory[]="/local/arm64-v8a";
static jmp_buf guest_exit;
static int in_load;
static unsigned requests;
static char loader_error[192];
static void *load_allocation;
static const void *active_vm;
const void *jni_vm(void) { return active_vm; }

/* Each API is logged 20 times at most: some run every frame and only
 * cost CPU time and SD card writes once they are known. */
static void observed(const char *api) {
    static const char *seen[64]; static unsigned counts[64];
    static Mutex lock;
    unsigned n=0;
    mutexLock(&lock);
    for (unsigned i=0;i<64;++i) {
        if (seen[i]==api || !seen[i]) { seen[i]=api; n=++counts[i]; break; }
    }
    mutexUnlock(&lock);
    if (n>20) return;
    fprintf(trace,"RUNTIME_CALL %s%s\n",api,n==20 ? " (further calls not logged)" : "");
    diag_flush(trace);
}
static void *load_copy(void *dst,const void *src,size_t len) {
    observed("libc.memcpy"); return memcpy(dst,src,len);
}
static int load_format(char *dst,size_t cap,const char *fmt,...) {
    observed("libc.snprintf");
    va_list args;
    va_start(args,fmt);
    int rc=vsnprintf(dst,cap,fmt,args);
    va_end(args);
    return rc;
}
static int string_length(void *e,void *s) {
    (void)e; observed("JNI.GetStringUTFLength");
    const char *bytes=s==directory ? directory : pt_bytes(s);
    return bytes ? (int)strlen(bytes) : 0;
}
static const char *string_chars(void *e,void *s,unsigned char *copy) {
    (void)e; observed("JNI.GetStringUTFChars");
    if (copy) *copy=0;
    const char *bytes=s==directory ? directory : pt_bytes(s);
    if (!bytes) fprintf(trace,"UNITY_JNI_NULL_STRING caller=%p\n",__builtin_return_address(0));
    return bytes ? bytes : "";
}
static void release_chars(void *e,void *s,const char *chars) {
    (void)e; (void)s; (void)chars; observed("JNI.ReleaseStringUTFChars");
}
static int get_vm(void *e,void **result) {
    (void)e; observed("JNI.GetJavaVM"); *result=(void*)active_vm; return 0;
}

static void *load_malloc(size_t size) {
    observed("libc.malloc");
    load_allocation=malloc(size);
    if (!load_allocation) { fputs("NATIVE_LOAD_ALLOC_FAILED\n",trace); longjmp(guest_exit,2); }
    return load_allocation;
}
static void load_free(void *p) {
    observed("libc.free");
    if (p==load_allocation) load_allocation=NULL;
    free(p);
}
static void *open_guest(const char *path,int flags) {
    if (!path) return NULL;
    void *h=unity_open(path,flags);
    if (h) {
        ++requests;
        fprintf(trace,"RUNTIME_DLOPEN request=%u path=%s result=opened mode=runtime\n",requests,path);
        diag_flush(trace);
        return h;
    }
    size_t symbols=0,slots=0;
    int present=pending_library(path,&symbols,&slots);
    ++requests;
    snprintf(loader_error,sizeof(loader_error),"module %s: %zu pending symbol names / %zu slots",
             present?"staged":"absent",symbols,slots);
    fputs("LOADER_CAPABILITY executable_unity=0\n",trace);
    fprintf(trace,"RUNTIME_DLOPEN request=%u path=%s flags=%d result=unavailable reason=%s\n",
            requests,path,flags,loader_error);
    diag_flush(trace);
    return NULL;
}
static const char *guest_dlerror(void) { observed("libdl.dlerror"); return loader_error; }
static int try_player(void);
static void *lookup_guest(void *handle, const char *name) {
    if (unity_handle(handle)) {
        const void *symbol=unity_inspect_export(handle,name);
        fprintf(trace,"UNITY_DLSYM name=%s found=%d\n",name ? name : "",symbol!=NULL);
        if (symbol && in_load) {
            int version=start_unity_runtime(trace,active_vm);
            fprintf(trace,"UNITY_START_END version=0x%x lifecycle=pending\n",version);
            diag_flush(trace);
            unity_close(handle);
            longjmp(guest_exit,version==0x10006 && try_player()==0 ? 3 : 2);
        }
        snprintf(loader_error,sizeof(loader_error),"Unity export unavailable for execution");
        return NULL;
    }
    snprintf(loader_error,sizeof(loader_error),"unavailable export: %.96s", name ? name : "");
    return NULL;
}

static int close_guest(void *handle) {
    if (unity_handle(handle)) return unity_close(handle);
    return -1;
}

static int inside(const void *p,size_t n) {
    uintptr_t v=(uintptr_t)p;
    return v>=active_base && fits(v-active_base,n,active_span);
}
static int guest_string(const char *s,const char *expected) {
    return inside(s,strlen(expected)+1) && !strcmp(s,expected);
}
static int attach(void *vm,void **result,void *args) {
    (void)vm; (void)args; *result=&env; return 0;
}
static Thread *load_thread;
/* Lenient bridge: an unimplemented JNI request is logged (a few times per
 * call site) and answered with 0/NULL, so one console run reveals every gap
 * on the path instead of the first one. -DGN_STRICT_JNI restores the stop. */
static Mutex jni_log_lock;
static unsigned jni_log_budget(uintptr_t site) {
    static uintptr_t sites[256]; static unsigned char hits[256];
    mutexLock(&jni_log_lock);
    unsigned i=0;
    while (i<256 && sites[i] && sites[i]!=site) ++i;
    unsigned seen=255;
    if (i<256) { sites[i]=site; seen=hits[i]; if (hits[i]<255) ++hits[i]; }
    mutexUnlock(&jni_log_lock);
    return seen;
}
static void report_unavailable(uintptr_t caller,const char *tag) {
    if (jni_log_budget(caller)>=3) return;
    if (caller>=4 && unity_runtime_code((void *)(caller-4)))
        fprintf(trace,"%s unity_call_va=0x%" PRIxPTR "\n",tag,caller-4-unity_runtime_base());
    else fprintf(trace,"%s host_bridge\n",tag);
    diag_flush(trace);
}
static void missing_jni(void) {
    uintptr_t caller=(uintptr_t)__builtin_return_address(0);
#ifdef GN_STRICT_JNI
    report_unavailable(caller,"UNITY_JNI_API_UNAVAILABLE");
    if (threadGetSelf()!=load_thread) abort();
    longjmp(guest_exit,2);
#else
    report_unavailable(caller,"UNITY_JNI_DEFAULT_RESULT");
#endif
}
static void jni_default_hit(unsigned slot,uintptr_t caller);
#include "jni_defaults.inc"
static void jni_default_hit(unsigned slot,uintptr_t caller) {
    static unsigned char hits[236];
    if (slot>=236 || hits[slot]>=3) return;
    ++hits[slot];
    if (caller>=4 && unity_runtime_code((void *)(caller-4)))
        fprintf(trace,"UNITY_JNI_DEFAULT slot=%u %s unity_call_va=0x%" PRIxPTR "\n",
                slot,jni_slot_names[slot],caller-4-unity_runtime_base());
    else fprintf(trace,"UNITY_JNI_DEFAULT slot=%u %s\n",slot,jni_slot_names[slot]);
    diag_flush(trace);
#ifdef GN_STRICT_JNI
    if (threadGetSelf()!=load_thread) abort();
    longjmp(guest_exit,2);
#endif
}
static int vm_zero(void) { return 0; }
static int get_env(void *vm,void **result,int version) {
    if (version!=0x10006 && version!=0x10004 && version!=0x10002) { *result=NULL;return -3; }
    return attach(vm,result,NULL);
}
typedef struct {
    const char *class_name,*name,*signature;
    void *function;
} UnityNative;
static UnityNative declarations[]={
#include "unity_natives.inc"
};
static size_t declaration_count(void) {return sizeof(declarations)/sizeof(*declarations);}
/* Local references currently supported by this bridge are persistent handles
 * (classes, player, activity and surface). No per-frame objects need freeing. */
static _Thread_local unsigned local_depth;
static int ensure_local(void *e,int capacity) {
    (void)e;
    return capacity < 0 ? -1 : 0;
}
static int push_local(void *e,int capacity) {
    if (ensure_local(e,capacity) || local_depth==UINT32_MAX) return -1;
    /* Logged a few times only: it runs several times per frame and each
     * line ended in an SD card write. */
    static unsigned push_logged;
    if (!local_depth && push_logged<40) { ++push_logged; observed("JNI.PushLocalFrame"); }
    if (pt_push()) return -1;
    ++local_depth;
    return 0;
}
static void *pop_local(void *e,void *result) {
    (void)e;
    if (!local_depth) { observed("PopLocalFrame underflow"); missing_jni(); return result; }
    --local_depth;
    return pt_pop(result);
}
static void *same_ref(void *e,void *ref) {(void)e;return pt_ref(ref,0);}
static void array_pin(void *p);
static int array_free(void *p,int global);
static int array_known(const void *p);
static void *global_ref(void *e,void *ref) {(void)e; if (array_known(ref)) { array_pin(ref); return ref; } return pt_ref(ref,1);}
static void drop_global(void *e,void *ref) {(void)e; if (array_known(ref)) { array_free(ref,1); return; } pt_drop(ref,1);}
static void drop_ref(void *e,void *ref) {(void)e; if (array_known(ref)) { array_free(ref,0); return; } pt_drop(ref,0);}
static unsigned char no_exception(void *e) {(void)e;return 0;}
static void *no_throwable(void *e) {(void)e;return NULL;}
static int version_jni(void *e) {(void)e;return 0x10006;}
static unsigned char same_object(void *e,void *a,void *b) {(void)e;return a==b;}
static int register_unity_methods(void *clazz,const Native *methods,int count) {
    UnityNative *owner=NULL;
    for (size_t j=0;j<declaration_count();j++) {
        if (clazz==declarations+j) {owner=declarations+j;break;}
    }
    if (!owner || !methods || count<0 || (size_t)count>declaration_count()) return -1;
    for (int pass=0;pass<2;++pass) for (int i=0;i<count;++i) {
        size_t j;
        for (j=0;j<declaration_count();++j) {
            UnityNative *n=declarations+j;
            if (!strcmp(n->class_name,owner->class_name) &&
                !strcmp(n->name,methods[i].name) && !strcmp(n->signature,methods[i].signature)) {
                if (!unity_runtime_code(methods[i].function)) return -1;
                if (pass) n->function=methods[i].function;
                break;
            }
        }
        if (j==declaration_count()) {
            fprintf(trace,"UNITY_JNI_DECLARATION_MISSING %.160s %.160s %.160s\n",owner->class_name,methods[i].name,methods[i].signature);
            diag_flush(trace);return -1;
        }
    }
    fprintf(trace,"UNITY_JNI_REGISTER class=%.160s count=%d\n",owner->class_name,count);diag_flush(trace);
    return 0;
}
static char activity_object, surface_object;
static void *find_class(void *,const char *);
static char class_class, loader_class, loader_object, get_loader_id, for_name_id;
static char builder_class,string_class,builder_init,builder_append,builder_string;
typedef struct { const char *name; void *handle; const char *parent; } PlayerType;
static char object_class, activity_class, context_class, wrapper_class, theme_class;
static char surface_class, file_class, files_dir, cache_dir, abstract_builder_class;
static char package_item_class, app_info_class, app_info_object, info_id, source_id, public_source_id;
static char package_name_id, package_path_id, files_id, cache_id, path_id;
static char assets_class, assets_id;
static char class_name_id, load_class_id, current_activity_id;
static char input_event_class, motion_class, key_class, input_device_class;
static const PlayerType player_types[]={
    {"java/lang/Object",&object_class,NULL},
    {"java/lang/Class",&class_class,"java/lang/Object"},
    {"java/lang/ClassLoader",&loader_class,"java/lang/Object"},
    {"java/lang/String",&string_class,"java/lang/Object"},
    {"java/lang/AbstractStringBuilder",&abstract_builder_class,"java/lang/Object"},
    {"java/lang/StringBuilder",&builder_class,"java/lang/AbstractStringBuilder"},
    {"android/content/pm/PackageItemInfo",&package_item_class,"java/lang/Object"},
    {"android/content/pm/ApplicationInfo",&app_info_class,"android/content/pm/PackageItemInfo"},
    {"android/content/res/AssetManager",&assets_class,"java/lang/Object"},
    {"java/io/File",&file_class,"java/lang/Object"},
    {"android/content/Context",&context_class,"java/lang/Object"},
    {"android/content/ContextWrapper",&wrapper_class,"android/content/Context"},
    {"android/view/ContextThemeWrapper",&theme_class,"android/content/ContextWrapper"},
    {"android/app/Activity",&activity_class,"android/view/ContextThemeWrapper"},
    {"android/view/Surface",&surface_class,"java/lang/Object"},
    {"android/view/InputEvent",&input_event_class,"java/lang/Object"},
    {"android/view/MotionEvent",&motion_class,"android/view/InputEvent"},
    {"android/view/KeyEvent",&key_class,"android/view/InputEvent"},
    {"android/view/InputDevice",&input_device_class,"java/lang/Object"}
};
typedef union { void *object; int64_t wide; } PlayerValue;
static char player_object;
#include "input_events.inc"
/* Classes and members the bridge does not model get named stub handles.
 * Stub classes extend java.lang.Object; calls through stub members fall
 * back to the default results above. */
typedef struct { char name[160]; } StubClass;
typedef struct { char owner[96], name[64], sig[160]; } StubMember;
static StubClass stub_classes[384];
static StubMember stub_members[2048];
static unsigned stub_class_count, stub_member_count;
static Mutex stub_lock;
static void *stub_class_named(const char *name) {
    for (unsigned i=0;i<stub_class_count;++i)
        if (!strcmp(stub_classes[i].name,name)) return stub_classes+i;
    return NULL;
}
static void *lookup_class(const char *name) {
    for (size_t i=0;i<sizeof(player_types)/sizeof(*player_types);++i)
        if (!strcmp(player_types[i].name,name)) return player_types[i].handle;
    for (size_t i=0;i<declaration_count();++i)
        if (!strcmp(declarations[i].class_name,name)) return declarations+i;
    mutexLock(&stub_lock);
    void *stub=stub_class_named(name);
    mutexUnlock(&stub_lock);
    return stub;
}
static void *stub_class(const char *name) {
#ifdef GN_STRICT_JNI
    (void)name; return NULL;
#else
    if (!name || strlen(name)>=sizeof(stub_classes[0].name)) return NULL;
    mutexLock(&stub_lock);
    void *cls=stub_class_named(name);
    if (!cls && stub_class_count<sizeof(stub_classes)/sizeof(*stub_classes)) {
        cls=stub_classes+stub_class_count++;
        strcpy(((StubClass *)cls)->name,name);
        fprintf(trace,"UNITY_JNI_STUB_CLASS %s\n",name);diag_flush(trace);
    }
    mutexUnlock(&stub_lock);
    return cls;
#endif
}
static int is_stub_class(void *cls) {
    return (StubClass *)cls>=stub_classes && (StubClass *)cls<stub_classes+stub_class_count;
}
static const char *type_name(void *cls) {
    for (size_t i=0;i<sizeof(player_types)/sizeof(*player_types);++i)
        if (cls==player_types[i].handle) return player_types[i].name;
    for (size_t i=0;i<declaration_count();++i)
        if (cls==declarations+i) return declarations[i].class_name;
    if (is_stub_class(cls)) return ((StubClass *)cls)->name;
    return NULL;
}
static int is_class_handle(void *cls) { return type_name(cls)!=NULL; }
static void *super_class(void *e,void *cls) {
    (void)e;
    for (size_t i=0;i<sizeof(player_types)/sizeof(*player_types);++i)
        if (cls==player_types[i].handle)
            return player_types[i].parent ? lookup_class(player_types[i].parent) : NULL;
    if (cls==lookup_class("com/unity3d/player/UnityPlayerActivity")) return &activity_class;
    if (cls==lookup_class("com/unity3d/player/UnityPlayerForActivityOrService"))
        return lookup_class("com/unity3d/player/UnityPlayer");
    if (cls==lookup_class("com/unity3d/player/UnityPlayer")) return &object_class;
    if (is_stub_class(cls) || (cls && type_name(cls))) return &object_class;
    observed("GetSuperclass unknown hierarchy");missing_jni();return NULL;
}
static unsigned char assignable(void *e,void *sub,void *parent) {
    while (sub) {
        if (sub==parent || parent==&object_class) return 1;
        sub=super_class(e,sub);
    }
    return 0;
}
static void *lookup_binary(const char *name) {
    if (!name) return NULL;
    char *descriptor=strdup(name);
    if (!descriptor) return NULL;
    for (char *p=descriptor;*p;++p) if (*p=='.') *p='/';
    void *result=lookup_class(descriptor);
    free(descriptor);
    return result;
}
/* Java arrays: a header in front of the elements. Arrays are identified by
 * a pointer set and never freed (JNI local references are not tracked);
 * Unity only makes small ones (UnitySendMessage payloads, display data). */
typedef struct { char type; int32_t len; size_t esize; int globals, local_dropped; _Alignas(16) uint8_t data[]; } JArray;
enum { ARRAY_SET=1<<16 };
static JArray *array_set[ARRAY_SET];
static size_t array_count, array_bytes;
static Mutex array_lock;
static size_t array_slot(const void *p) { return ((uintptr_t)p>>4)*2654435761u & (ARRAY_SET-1); }
/* Freed entries leave a tombstone so linear probing still finds later ones. */
#define ARRAY_TOMB ((JArray *)1)
static size_t array_tombs;
static JArray *array_of(const void *p) {
    if (!p || p==ARRAY_TOMB) return NULL;
    for (size_t i=array_slot(p),n=0;n<ARRAY_SET && array_set[i];i=(i+1)&(ARRAY_SET-1),++n)
        if (array_set[i]==p) return array_set[i];
    return NULL;
}
static void array_rehash(void) {
    static JArray *old[ARRAY_SET];
    memcpy(old,array_set,sizeof(old)); memset(array_set,0,sizeof(array_set));
    for (size_t k=0;k<ARRAY_SET;++k) if (old[k] && old[k]!=ARRAY_TOMB) {
        size_t i=array_slot(old[k]);
        while (array_set[i]) i=(i+1)&(ARRAY_SET-1);
        array_set[i]=old[k];
    }
    array_tombs=0;
}
/* DeleteLocalRef / DeleteGlobalRef: arrays used to live forever, and the
 * table refused new ones after ~49k (a few minutes of play). */
static int array_free(void *p,int global) {
    if (!p) return 0;
    mutexLock(&array_lock);
    size_t i=array_slot(p),n=0;
    for (;n<ARRAY_SET && array_set[i] && array_set[i]!=p;i=(i+1)&(ARRAY_SET-1),++n) {}
    JArray *a=n<ARRAY_SET && array_set[i]==p ? array_set[i] : NULL;
    if (a) {
        if (global) { if (a->globals>0) --a->globals; }
        else a->local_dropped=1;
        /* Freed once the local ref is gone and no global ref holds it. */
        if (!a->local_dropped || a->globals>0) a=NULL;
    }
    if (a) {
        array_set[i]=ARRAY_TOMB; --array_count; ++array_tombs; array_bytes-=a->esize*(size_t)a->len;
        if (array_tombs>ARRAY_SET/4) array_rehash();
    }
    int found=n<ARRAY_SET && array_set[i]!=NULL;
    mutexUnlock(&array_lock);
    free(a);
    return found;
}
static int array_known(const void *p) { return array_of(p)!=NULL; }
static void array_pin(void *p) {
    mutexLock(&array_lock);
    JArray *a=array_of(p);
    if (a) ++a->globals;
    mutexUnlock(&array_lock);
}
static size_t elem_size(char t) { return t=='Z'||t=='B' ? 1 : t=='C'||t=='S' ? 2 : t=='I'||t=='F' ? 4 : 8; }
static void *new_array(char type,int32_t len) {
    if (len<0) return NULL;
    size_t es=elem_size(type);
    JArray *a=calloc(1,sizeof(JArray)+es*(size_t)len+1);
    if (!a) return NULL;
    a->type=type; a->len=len; a->esize=es;
    mutexLock(&array_lock);
    if (array_count<ARRAY_SET*3/4) {
        if (array_count+array_tombs>=ARRAY_SET*3/4) array_rehash();
        size_t i=array_slot(a);
        while (array_set[i] && array_set[i]!=ARRAY_TOMB) i=(i+1)&(ARRAY_SET-1);
        if (array_set[i]==ARRAY_TOMB) --array_tombs;
        array_set[i]=a; ++array_count; array_bytes+=es*(size_t)len;
    } else { free(a); a=NULL; }
    mutexUnlock(&array_lock);
    static unsigned logged;
    if (logged++<24 || !a) fprintf(trace,"UNITY_JNI_ARRAY type=%c len=%d count=%zu bytes=%zu%s\n",type,(int)len,array_count,array_bytes,a ? "" : " FULL");
    return a;
}
static int array_length(void *e,void *arr) { (void)e; JArray *a=array_of(arr); return a ? a->len : 0; }
static void *array_elements(void *e,void *arr,unsigned char *copy) { (void)e; if (copy) *copy=0; JArray *a=array_of(arr); return a ? a->data : NULL; }
static void array_release(void *e,void *arr,void *elems,int mode) { (void)e; (void)arr; (void)elems; (void)mode; }
static void array_get_region(void *e,void *arr,int start,int len,void *buf) {
    (void)e; JArray *a=array_of(arr);
    if (a && start>=0 && len>=0 && start+len<=a->len) memcpy(buf,a->data+(size_t)start*a->esize,(size_t)len*a->esize);
}
static void array_set_region(void *e,void *arr,int start,int len,const void *buf) {
    (void)e; JArray *a=array_of(arr);
    if (a && start>=0 && len>=0 && start+len<=a->len) memcpy(a->data+(size_t)start*a->esize,buf,(size_t)len*a->esize);
}
static void *new_object_array(void *e,int len,void *cls,void *init) {
    (void)e; (void)cls;
    JArray *a=new_array('L',len);
    if (a) for (int i=0;i<len;++i) ((void **)a->data)[i]=init;
    return a;
}
static void *object_element(void *e,void *arr,int i) {
    (void)e; JArray *a=array_of(arr);
    return a && a->type=='L' && i>=0 && i<a->len ? ((void **)a->data)[i] : NULL;
}
static void set_object_element(void *e,void *arr,int i,void *v) {
    (void)e; JArray *a=array_of(arr);
    if (a && a->type=='L' && i>=0 && i<a->len) ((void **)a->data)[i]=v;
}
#define NEW_ARRAY(T,C) static void *new_##T##_array(void *e,int len) { (void)e; return new_array(C,len); }
NEW_ARRAY(bool,'Z') NEW_ARRAY(byte,'B') NEW_ARRAY(char,'C') NEW_ARRAY(short,'S')
NEW_ARRAY(int,'I') NEW_ARRAY(long,'J') NEW_ARRAY(float,'F') NEW_ARRAY(double,'D')
static void install_arrays(const void **t) {
    t[171]=(const void *)array_length;
    t[172]=(const void *)new_object_array; t[173]=(const void *)object_element; t[174]=(const void *)set_object_element;
    t[175]=(const void *)new_bool_array; t[176]=(const void *)new_byte_array; t[177]=(const void *)new_char_array;
    t[178]=(const void *)new_short_array; t[179]=(const void *)new_int_array; t[180]=(const void *)new_long_array;
    t[181]=(const void *)new_float_array; t[182]=(const void *)new_double_array;
    for (int i=183;i<=190;++i) t[i]=(const void *)array_elements;
    for (int i=191;i<=198;++i) t[i]=(const void *)array_release;
    for (int i=199;i<=206;++i) t[i]=(const void *)array_get_region;
    for (int i=207;i<=214;++i) t[i]=(const void *)array_set_region;
    t[222]=(const void *)array_elements; t[223]=(const void *)array_release;
}
/* Instances of stub classes (dialog builders, listeners...). */
typedef struct { void *cls; char *text; } StubObject;
static StubObject stub_objects[512];
static unsigned stub_object_next;
static StubObject *stub_object(void *p) {
    StubObject *o=p;
    return o>=stub_objects && o<stub_objects+sizeof(stub_objects)/sizeof(*stub_objects) && o->cls ? o : NULL;
}
static void *new_stub_object(void *cls) {
    mutexLock(&stub_lock);
    StubObject *o=stub_objects+stub_object_next++%(sizeof(stub_objects)/sizeof(*stub_objects));
    free(o->text);
    o->cls=cls; o->text=NULL;
    mutexUnlock(&stub_lock);
    return o;
}
#include "java_bridge.inc"
static void *player_class(void *e,void *object) {
    { void *bc=bridge_class(object); if (bc) return bc; }
    if (stub_object(object)) return stub_object(object)->cls;
    if (array_of(object)) {
        char name[4]={'[',array_of(object)->type,0,0};
        if (name[1]=='L') return stub_class("[Ljava/lang/Object;");
        return stub_class(name);
    }
    if (object && object==apk_asset_manager()) return &assets_class;
    if (object==&app_info_object) return &app_info_class;
    if (object==&surface_object) return &surface_class;
    if (object==&files_dir || object==&cache_dir) return &file_class;
    int text=pt_kind(object);
    if (text==1) return &string_class;
    if (text==2) return &builder_class;
    if (is_class_handle(object)) return &class_class;
    if (object==&loader_object) return &loader_class;
    if (fake_event(object)) return fake_event(object)->kind==2 ? &key_class : &motion_class;
    if (fake_device(object)) return &input_device_class;
    /* getMotionRanges() results: Unity asks each object's class before
     * reading getAxis/getMin/getMax (0.56 answered "unknown object"). */
    if (fake_range(object)) return stub_class("android/view/InputDevice$MotionRange");
    if (object==&pad_range_list || object==&touch_range_list) return stub_class("java/util/ArrayList");
    if (range_iter(object)) return stub_class("java/util/Iterator");
    if (object==&player_object) return find_class(e,"com/unity3d/player/UnityPlayerForActivityOrService");
    if (object==&activity_object) return find_class(e,"com/unity3d/player/UnityPlayerActivity");
    observed("GetObjectClass unknown object");
    missing_jni();
    return &object_class;
}
static unsigned char instance_of(void *e,void *obj,void *cls) {
    return !obj || assignable(e,player_class(e,obj),cls);
}
static void *required_member(void *e,void *clazz,const char *name,const char *sig) {
    (void)e;
    const char *owner=type_name(clazz);
#ifdef GN_STRICT_JNI
    fprintf(trace,"UNITY_JNI_MEMBER_REQUIRED %s %s %s\n",owner ? owner : "?",name,sig);
    missing_jni();
    return NULL;
#else
    if (!owner) owner="?";
    if (!name || !sig) return NULL;
    mutexLock(&stub_lock);
    StubMember *m=NULL;
    for (unsigned i=0;i<stub_member_count && !m;++i)
        if (!strcmp(stub_members[i].owner,owner) && !strcmp(stub_members[i].name,name) &&
            !strcmp(stub_members[i].sig,sig)) m=stub_members+i;
    if (!m && stub_member_count<sizeof(stub_members)/sizeof(*stub_members)) {
        m=stub_members+stub_member_count++;
        snprintf(m->owner,sizeof(m->owner),"%s",owner);
        snprintf(m->name,sizeof(m->name),"%s",name);
        snprintf(m->sig,sizeof(m->sig),"%s",sig);
        fprintf(trace,"UNITY_JNI_STUB_MEMBER %s %s %s\n",owner,name,sig);diag_flush(trace);
    }
    mutexUnlock(&stub_lock);
    return m;
#endif
}
/* A stub member typed java.lang.String yields a real string, never NULL:
 * Unity reads Build.* and similar values with GetStringUTFChars unchecked. */
static void *stub_string(void *member);
static StubMember *stub_member_of(void *p) {
    StubMember *m=p;
    return m>=stub_members && m<stub_members+stub_member_count ? m : NULL;
}
/* First argument of a stub method when it is an object (text is logged). */
static int stub_takes_object(void *method) {
    StubMember *m=stub_member_of(method);
    return m && m->sig[0]=='(' && (m->sig[1]=='L' || m->sig[1]=='[');
}
static void *stub_method_result(void *obj,void *method,void *arg) {
    StubMember *m=stub_member_of(method);
    if (!m) return NULL;
    if (obj) { void *range=range_object(obj,m->name); if (range) return range; }
    const char *text=arg && pt_kind(arg)==1 ? pt_bytes(arg) : NULL;
    if (text) { fprintf(trace,"UNITY_JNI_STUB_TEXT %s.%s \"%.300s\"\n",m->owner,m->name,text); diag_flush(trace); }
    if (!strcmp(m->owner,"android/media/AudioManager") && !strcmp(m->name,"getProperty") && text) {
        /* The Switch mixer: 48 kHz; 256-frame bursts like most Android devices. */
        if (!strcmp(text,"android.media.property.OUTPUT_SAMPLE_RATE")) return pt_string("48000");
        if (!strcmp(text,"android.media.property.OUTPUT_FRAMES_PER_BUFFER")) return pt_string("256");
    }
    if (!strcmp(m->name,"getClass") && !strcmp(m->sig,"()Ljava/lang/Class;")) return player_class(NULL,obj);
    if (!strcmp(m->owner,"java/io/File") && (obj==&files_dir || obj==&cache_dir)) {
        const char *path=obj==&files_dir ? "/switch/gambonanza/files" : "/switch/gambonanza/cache";
        if (!strcmp(m->name,"getParent")) return pt_string("/switch/gambonanza");
        if (!strcmp(m->name,"getName")) return pt_string(obj==&files_dir ? "files" : "cache");
        if (!strcmp(m->name,"getCanonicalPath") || !strcmp(m->name,"toString") || !strcmp(m->name,"getAbsolutePath") ||
            !strcmp(m->name,"getPath")) return pt_string(path);
    }
    if (!strcmp(m->owner,"android/content/res/AssetManager") && !strcmp(m->name,"open") && text) {
        char *content=apk_asset_text(text);
        fprintf(trace,"UNITY_JNI_ASSET_OPEN %s %s\n",text,content ? "ok" : "missing");
        if (!content) return NULL;
        StubObject *o=new_stub_object(stub_class("java/io/InputStream"));
        o->text=content;
        return o;
    }
    if (!strcmp(m->owner,"java/util/Scanner") && !strcmp(m->name,"next") && stub_object(obj)) {
        StubObject *o=stub_object(obj);
        if (o->text) { fprintf(trace,"UNITY_JNI_SCANNER_TEXT bytes=%zu\n",strlen(o->text)); return pt_string(o->text); }
    }
    if (!strcmp(m->name,"findLibrary") && text) {
        char path[160];
        size_t tl=strlen(text);
        snprintf(path,sizeof(path),"%s%s%s",strncmp(text,"lib",3) ? "lib" : "",text,
                 tl>3 && !strcmp(text+tl-3,".so") ? "" : ".so");
        fprintf(trace,"UNITY_JNI_FIND_LIBRARY %s -> %s\n",text,path);
        return pt_string(path);
    }
    void *str=stub_string(method);
    if (str) return str;
    /* Builder style: a method returning its own class returns the receiver. */
    const char *ret=strrchr(m->sig,')');
    if (ret && ret[1]=='L' && obj) {
        size_t len=strlen(ret+2);
        if (len && !strncmp(ret+2,m->owner,len-1) && strlen(m->owner)==len-1) return obj;
        /* Unknown object result: hand back an instance of the stub class. */
        char name[160];
        if (len-1<sizeof(name)) {
            memcpy(name,ret+2,len-1); name[len-1]=0;
            void *cls=stub_class(name);
            if (cls && is_stub_class(cls)) return new_stub_object(cls);
        }
    }
    return NULL;
}
static int stub_scalar(void *obj,void *id,void *arg,int64_t *out) {
    StubMember *m=stub_member_of(id);
    if (!m) return 0;
    if (bridge_member(m)) {
        BArgs b; memset(&b,0,sizeof(b)); b.o[0]=arg; b.n=arg ? 1 : 0;
        if (bridge_call(obj,m,&b,out)) return 1;
    }
    const char *n=m->name;
    int handled=1;
    int is_string=!strcmp(m->owner,"java/lang/String") || (obj && pt_kind(obj)==1);
    const char *x=obj==directory ? directory : obj && pt_kind(obj)==1 ? pt_bytes(obj) : NULL;
    const char *y=arg && pt_kind(arg)==1 ? pt_bytes(arg) : NULL;
    if (is_string && !strcmp(n,"equals")) *out=x && y && !strcmp(x,y);
    /* Unity sizes stack buffers with String.length(): 0 overflowed them (0.45). */
    else if (is_string && !strcmp(n,"length")) *out=x ? (int64_t)strlen(x) : 0;
    else if (is_string && !strcmp(n,"isEmpty")) *out=!x || !*x;
    else if (is_string && !strcmp(n,"hashCode")) { int32_t h=0; for (const char *c=x?x:"";*c;++c) h=31*h+(unsigned char)*c; *out=h; }
    else if (is_string && (!strcmp(n,"startsWith") || !strcmp(n,"endsWith") || !strcmp(n,"contains") || !strcmp(n,"indexOf"))) {
        size_t lx=x?strlen(x):0, ly=y?strlen(y):0;
        if (!x || !y) *out=!strcmp(n,"indexOf") ? -1 : 0;
        else if (!strcmp(n,"startsWith")) *out=!strncmp(x,y,ly);
        else if (!strcmp(n,"endsWith")) *out=lx>=ly && !strcmp(x+lx-ly,y);
        else { const char *f=strstr(x,y); *out=!strcmp(n,"contains") ? f!=NULL : (f ? f-x : -1); }
    } else if (!strcmp(n,"exists") || !strcmp(n,"isDirectory") || !strcmp(n,"canRead") || !strcmp(n,"canWrite") ||
               !strcmp(n,"mkdir") || !strcmp(n,"mkdirs") || !strcmp(n,"isExternalStorageEmulated")) *out=1;
    else if (!strcmp(n,"isExternalStorageRemovable") || !strcmp(n,"isExternalStorageLegacy")) *out=0;
    else if (!strcmp(n,"getFreeSpace") || !strcmp(n,"getUsableSpace") || !strcmp(n,"getAvailableBytes") ||
             !strcmp(n,"getFreeBytes")) *out=16LL<<30;
    else if (!strcmp(n,"getTotalSpace") || !strcmp(n,"getTotalBytes")) *out=32LL<<30;
    else handled=0;
    if (handled) { static unsigned logged; if (logged++<64) fprintf(trace,"UNITY_JNI_STUB_SCALAR %s.%s -> %lld\n",m->owner,n,(long long)*out); }
    return handled;
}
/* Scalar answers that need the call's arguments or are geometry: the
 * screen is 1280x720 at 60 Hz (0x0 left every camera rect empty in 0.50). */
static int scalar_args(void *obj,StubMember *m,const BArgs *b,int64_t *out,double *real) {
    const char *n=m->name;
    if (obj && range_scalar(obj,n,out,real)) return 1;
    if (!strcmp(m->owner,"android/content/SharedPreferences") && !strncmp(n,"get",3) && b->n>=2) {
        /* No saved value yet: the default argument, as Android returns. */
        if (!strcmp(n,"getFloat")) { float f; memcpy(&f,&b->v[1],4); double d; memcpy(&d,&b->v[1],8); *real=d; *out=(int64_t)d; (void)f; }
        else *out=b->v[1];
        return 1;
    }
    if (!strcmp(n,"getWidth") || !strcmp(n,"width") || !strcmp(n,"getMeasuredWidth")) { *out=1280; *real=1280; return 1; }
    if (!strcmp(n,"getHeight") || !strcmp(n,"height") || !strcmp(n,"getMeasuredHeight")) { *out=720; *real=720; return 1; }
    if (!strcmp(n,"getRefreshRate")) { *out=60; *real=60.0; return 1; }
    if (!strcmp(n,"getLongVersionCode")) { *out=157; return 1; }
    if (!strcmp(n,"getRotation")) { *out=0; return 1; }
    /* Integer.parseInt / Long.parseLong: FMOD reads the mixer rate this way. */
    if ((!strcmp(m->owner,"java/lang/Integer") && !strcmp(n,"parseInt")) ||
        (!strcmp(m->owner,"java/lang/Long") && !strcmp(n,"parseLong"))) {
        const char *t=b->n>=1 && b->o[0] && pt_kind(b->o[0])==1 ? pt_bytes(b->o[0]) : NULL;
        *out=t ? strtoll(t,NULL,10) : 0; *real=(double)*out;
        fprintf(trace,"UNITY_JNI_PARSE %s \"%s\" -> %lld\n",n,t ? t : "(null)",(long long)*out);
        return 1;
    }
    (void)obj;
    return 0;
}
static int stub_scalar_v(void *obj,void *id,va_list args,int64_t *out,double *real) {
    StubMember *m=stub_member_of(id);
    if (!m) return 0;
    BArgs b; bargs_v(m->sig,args,&b);
    if (bridge_member(m) && bridge_call(obj,m,&b,out)) { *real=(double)*out; return 1; }
    if (scalar_args(obj,m,&b,out,real)) return 1;
    if (stub_scalar(obj,id,b.o[0],out)) { *real=(double)*out; return 1; }
    return 0;
}
static int stub_scalar_a(void *obj,void *id,const PlayerValue *args,int64_t *out,double *real) {
    StubMember *m=stub_member_of(id);
    if (!m) return 0;
    BArgs b; bargs_a(m->sig,args,&b);
    if (bridge_member(m) && bridge_call(obj,m,&b,out)) { *real=(double)*out; return 1; }
    if (scalar_args(obj,m,&b,out,real)) return 1;
    if (stub_scalar(obj,id,b.o[0],out)) { *real=(double)*out; return 1; }
    return 0;
}
/* java.util.Locale follows the console language (System Settings), read once.
 * Unknown or unavailable: English (US). */
typedef struct { const char *language, *country, *tag; } ConsoleLocale;
static const ConsoleLocale *console_locale(void) {
    static const ConsoleLocale table[]={
        [SetLanguage_JA]={"ja","JP","ja-JP"},       [SetLanguage_ENUS]={"en","US","en-US"},
        [SetLanguage_FR]={"fr","FR","fr-FR"},       [SetLanguage_DE]={"de","DE","de-DE"},
        [SetLanguage_IT]={"it","IT","it-IT"},       [SetLanguage_ES]={"es","ES","es-ES"},
        [SetLanguage_ZHCN]={"zh","CN","zh-CN"},     [SetLanguage_KO]={"ko","KR","ko-KR"},
        [SetLanguage_NL]={"nl","NL","nl-NL"},       [SetLanguage_PT]={"pt","PT","pt-PT"},
        [SetLanguage_RU]={"ru","RU","ru-RU"},       [SetLanguage_ZHTW]={"zh","TW","zh-TW"},
        [SetLanguage_ENGB]={"en","GB","en-GB"},     [SetLanguage_FRCA]={"fr","CA","fr-CA"},
        [SetLanguage_ES419]={"es","419","es-419"},  [SetLanguage_ZHHANS]={"zh","CN","zh-CN"},
        [SetLanguage_ZHHANT]={"zh","TW","zh-TW"},   [SetLanguage_PTBR]={"pt","BR","pt-BR"},
    };
    static const ConsoleLocale *chosen;
    if (chosen) return chosen;
    chosen=&table[SetLanguage_ENUS];
    u64 code=0; SetLanguage lang=SetLanguage_ENUS;
    if (R_SUCCEEDED(setInitialize())) {
        if (R_SUCCEEDED(setGetSystemLanguage(&code)) && R_SUCCEEDED(setMakeLanguage(code,&lang)) &&
            (unsigned)lang<sizeof(table)/sizeof(*table) && table[lang].tag) chosen=&table[lang];
        setExit();
    }
    if (trace) fprintf(trace,"CONSOLE_LANGUAGE %s (set=%d)\n",chosen->tag,(int)lang);
    return chosen;
}
static void *stub_string(void *member) {
    StubMember *m=member;
    if (m<stub_members || m>=stub_members+stub_member_count) return NULL;
    const char *sig=strrchr(m->sig,')');
    sig=sig ? sig+1 : m->sig;
    if (strcmp(sig,"Ljava/lang/String;")) return NULL;
    static const struct { const char *name, *value; } known[]={
        {"MANUFACTURER","Nintendo"},{"BRAND","Nintendo"},{"MODEL","Switch"},
        {"DEVICE","nx"},{"PRODUCT","nx"},{"HARDWARE","tegra"},{"BOARD","nx"},
        {"RELEASE","13"},{"CODENAME","REL"},{"INCREMENTAL","1"},{"TYPE","user"},
        {"TAGS","release-keys"},{"FINGERPRINT","Nintendo/nx/nx:13/1/1:user/release-keys"},
        {"versionName","1.5.7"},{"getExternalStorageState","mounted"},{"MEDIA_MOUNTED","mounted"},{"getPackageName","com.strayfawnstudio.gambonanza"},
        {"packageName","com.strayfawnstudio.gambonanza"},
        {"AUDIO_SERVICE","audio"},{"WINDOW_SERVICE","window"},{"DISPLAY_SERVICE","display"},
        {"INPUT_SERVICE","input"},{"VIBRATOR_SERVICE","vibrator"},{"CONNECTIVITY_SERVICE","connectivity"},
        {"PROPERTY_OUTPUT_SAMPLE_RATE","android.media.property.OUTPUT_SAMPLE_RATE"},
        {"PROPERTY_OUTPUT_FRAMES_PER_BUFFER","android.media.property.OUTPUT_FRAMES_PER_BUFFER"},
    };
    const char *value="";
    const ConsoleLocale *loc=console_locale();
    if (!strcmp(m->name,"getLanguage")) value=loc->language;
    else if (!strcmp(m->name,"getCountry")) value=loc->country;
    else if (!strcmp(m->name,"toLanguageTag")) value=loc->tag;
    else for (size_t i=0;i<sizeof(known)/sizeof(*known);++i)
        if (!strcmp(m->name,known[i].name)) { value=known[i].value; break; }
    fprintf(trace,"UNITY_JNI_STUB_STRING %s %s \"%s\"\n",m->owner,m->name,value);
    return pt_string(value);
}
static void *instance_method_id(void *e,void *clazz,const char *name,const char *sig) {
    void *input=input_method_id(clazz,name,sig);
    if (input) return input;
    if (clazz==&class_class && !strcmp(name,"getName") && !strcmp(sig,"()Ljava/lang/String;")) return &class_name_id;
    if (clazz==&loader_class && !strcmp(name,"loadClass") && !strcmp(sig,"(Ljava/lang/String;)Ljava/lang/Class;")) return &load_class_id;
    if (clazz==&file_class && (!strcmp(name,"getAbsolutePath") || !strcmp(name,"getPath")) && !strcmp(sig,"()Ljava/lang/String;")) return &path_id;
    if (clazz==&context_class || clazz==&wrapper_class || clazz==&theme_class ||
        clazz==&activity_class || clazz==lookup_class("com/unity3d/player/UnityPlayerActivity")) {
        if (!strcmp(name,"getAssets") && !strcmp(sig,"()Landroid/content/res/AssetManager;")) return &assets_id;
        if (!strcmp(name,"getApplicationInfo") && !strcmp(sig,"()Landroid/content/pm/ApplicationInfo;")) return &info_id;
        if (!strcmp(name,"getPackageName") && !strcmp(sig,"()Ljava/lang/String;")) return &package_name_id;
        if (!strcmp(name,"getPackageCodePath") && !strcmp(sig,"()Ljava/lang/String;")) return &package_path_id;
        if (!strcmp(name,"getClassLoader") && !strcmp(sig,"()Ljava/lang/ClassLoader;")) return &get_loader_id;
        if (!strcmp(name,"getFilesDir") && !strcmp(sig,"()Ljava/io/File;")) return &files_id;
        if (!strcmp(name,"getCacheDir") && !strcmp(sig,"()Ljava/io/File;")) return &cache_id;
        /* External storage, OBB and data directories all live on the SD card. */
        if ((!strcmp(name,"getExternalFilesDir") && !strcmp(sig,"(Ljava/lang/String;)Ljava/io/File;")) ||
            ((!strcmp(name,"getObbDir") || !strcmp(name,"getDataDir") || !strcmp(name,"getNoBackupFilesDir")) &&
             !strcmp(sig,"()Ljava/io/File;"))) return &files_id;
        if (!strcmp(name,"getExternalCacheDir") && !strcmp(sig,"()Ljava/io/File;")) return &cache_id;
    }
    if (clazz==&builder_class) {
        if (!strcmp(name,"<init>") && !strcmp(sig,"()V")) return &builder_init;
        if (!strcmp(name,"append") && !strcmp(sig,"(Ljava/lang/String;)Ljava/lang/StringBuilder;")) return &builder_append;
        if (!strcmp(name,"toString") && !strcmp(sig,"()Ljava/lang/String;")) return &builder_string;
    }
    if (clazz==&class_class && !strcmp(name,"getClassLoader") && !strcmp(sig,"()Ljava/lang/ClassLoader;"))
        return &get_loader_id;
    return required_member(e,clazz,name,sig);
}
static void *static_method_id(void *e,void *clazz,const char *name,const char *sig) {
    void *input=input_static_method_id(clazz,name,sig);
    if (input) return input;
    if (clazz==&class_class && !strcmp(name,"forName") &&
        !strcmp(sig,"(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;"))
        return &for_name_id;
    return required_member(e,clazz,name,sig);
}
static void *build_with(void *cls,void *method,void *first) {
    if (cls==&builder_class && method==&builder_init) return pt_builder();
    if (is_stub_class(cls)) {
        fprintf(trace,"UNITY_JNI_STUB_NEW %s\n",type_name(cls));
        StubObject *o=new_stub_object(cls);
        /* A wrapper built around a stream (Scanner, readers) keeps its text. */
        StubObject *src=stub_object(first);
        if (src && src->text) o->text=strdup(src->text);
        return o;
    }
    observed("NewObject unsupported");missing_jni();return NULL;
}
static void *build_v(void *e,void *cls,void *method,va_list args) {
    if (bridge_member(stub_member_of(method))) {
        BArgs b; void *out; bargs_v(stub_member_of(method)->sig,args,&b);
        if (bridge_construct(stub_member_of(method),&b,&out)) return out;
    }
    (void)e;return build_with(cls,method,stub_takes_object(method) ? va_arg(args,void *) : NULL);
}
static void *build_object(void *e,void *cls,void *method,...) {
    va_list args;va_start(args,method);void *r=build_v(e,cls,method,args);va_end(args);return r;
}
static void *build_a(void *e,void *cls,void *method,const PlayerValue *args) {
    if (bridge_member(stub_member_of(method))) {
        BArgs b; void *out; bargs_a(stub_member_of(method)->sig,args,&b);
        if (bridge_construct(stub_member_of(method),&b,&out)) return out;
    }
    (void)e;return build_with(cls,method,args && stub_takes_object(method) ? args[0].object : NULL);
}
static void *object_result(void *obj,void *method,void *arg) {
    if (input_method(method)) return input_object(obj,input_method(method));
    if (method==&class_name_id && is_class_handle(obj)) {
        char *name=strdup(type_name(obj));
        if (!name) return NULL;
        for (char *p=name;*p;++p) if (*p=='/') *p='.';
        void *result=pt_string(name);
        free(name);
        return result;
    }
    if (method==&load_class_id && obj==&loader_object) {
        void *result=lookup_binary(pt_bytes(arg));
        if (result) return result;
        const char *wanted=pt_bytes(arg);
        char descriptor[160];
        if (wanted && strlen(wanted)<sizeof(descriptor)) {
            strcpy(descriptor,wanted);
            for (char *p=descriptor;*p;++p) if (*p=='.') *p='/';
            fprintf(trace,"UNITY_JNI_CLASS_REQUIRED %.159s\n",descriptor);
            if ((result=stub_class(descriptor))) return result;
        }
    }
    /* Unix-style absolute paths: Unity treats "sdmc:/..." as relative. libnx
     * resolves "/..." on the SD card, the default device. */
    const char *files="/switch/gambonanza/files", *cache="/switch/gambonanza/cache";
    if (obj==&activity_object) {
        if (method==&assets_id) return apk_asset_manager();
        if (method==&info_id) return &app_info_object;
        if (method==&package_name_id) return pt_string("com.strayfawnstudio.gambonanza");
        if (method==&package_path_id) return pt_string("/switch/gambonanza/game.apk");
        if (method==&files_id || method==&cache_id) {
            const char *path=method==&files_id ? files : cache;
            struct stat st;
            if (mkdir(path,0777) && (errno!=EEXIST || stat(path,&st) || !S_ISDIR(st.st_mode))) return NULL;
            return method==&files_id ? &files_dir : &cache_dir;
        }
    }
    if (method==&path_id && (obj==&files_dir || obj==&cache_dir))
        return pt_string(obj==&files_dir ? files : cache);
    if (method==&get_loader_id && (is_class_handle(obj) || obj==&activity_object)) return &loader_object;
    if (method==&builder_string && pt_kind(obj)==2) return pt_snapshot(obj);
    if (method==&builder_append && pt_append(obj,arg)) return pt_ref(obj,0);
    void *text=stub_method_result(obj,method,arg);
    if (text) return text;
    observed("CallObjectMethod unsupported");missing_jni();return NULL;
}
/* SharedPreferences.getString(key, def): nothing saved yet, so def. */
static int prefs_object(StubMember *m,const BArgs *b,void **out) {
    if (!m || strcmp(m->owner,"android/content/SharedPreferences") || strncmp(m->name,"get",3) || b->n<2) return 0;
    *out=b->o[1]; return 1;
}
static void *call_object_v(void *e,void *obj,void *method,va_list args) {
    { StubMember *pm=stub_member_of(method); BArgs pb; void *po;
      if (pm && !strcmp(pm->owner,"android/content/SharedPreferences")) { bargs_v(pm->sig,args,&pb); if (prefs_object(pm,&pb,&po)) return po; } }
    if (bridge_member(stub_member_of(method))) {
        BArgs b; void *out; bargs_v(stub_member_of(method)->sig,args,&b);
        if (bridge_object_call(obj,stub_member_of(method),&b,&out)) return out;
    }
    (void)e;return object_result(obj,method,(method==&load_class_id || method==&builder_append || stub_takes_object(method))?va_arg(args,void *):NULL);
}
static void *call_object(void *e,void *obj,void *method,...) {
    va_list args;va_start(args,method);void *r=call_object_v(e,obj,method,args);va_end(args);return r;
}
static void *call_object_a(void *e,void *obj,void *method,const PlayerValue *args) {
    { StubMember *pm=stub_member_of(method); BArgs pb; void *po;
      if (pm && !strcmp(pm->owner,"android/content/SharedPreferences")) { bargs_a(pm->sig,args,&pb); if (prefs_object(pm,&pb,&po)) return po; } }
    if (bridge_member(stub_member_of(method))) {
        BArgs b; void *out; bargs_a(stub_member_of(method)->sig,args,&b);
        if (bridge_object_call(obj,stub_member_of(method),&b,&out)) return out;
    }
    (void)e;return object_result(obj,method,(method==&load_class_id || method==&builder_append || stub_takes_object(method)) && args?args[0].object:NULL);
}
static void *new_class_name(void *e,const char *text) {(void)e;return pt_string(text);}
static void *resolve_named(void *e,void *cls,void *method,void *str,void *loader) {
    (void)e;
    const char *name=pt_bytes(str);
    if (cls==&class_class && method==&for_name_id && loader==&loader_object && name) {
        void *result=lookup_binary(name);
        if(result) return result;
        fprintf(trace,"UNITY_JNI_CLASS_REQUIRED %.192s\n",name);
        char descriptor[160];
        if (strlen(name)<sizeof(descriptor)) {
            strcpy(descriptor,name);
            for (char *p=descriptor;*p;++p) if (*p=='.') *p='/';
            if ((result=stub_class(descriptor))) return result;
        }
    }
    observed("Class.forName unknown class or loader");missing_jni();return NULL;
}
/* KeyCharacterMap.load: Unity looks up the character of keys it does not
 * know as gamepad buttons (BUTTON_SELECT among them) and drops the key when
 * the map is NULL. One stub map whose get() answers 0 ("no character"). */
static void *key_character_map(void *method) {
    StubMember *m=stub_member_of(method);
    if (!m || strcmp(m->owner,"android/view/KeyCharacterMap") || strcmp(m->name,"load")) return NULL;
    static void *map;
    if (!map) map=new_stub_object(stub_class("android/view/KeyCharacterMap"));
    return map;
}
static void *static_object_v(void *e,void *cls,void *method,va_list args) {
    if (method==&input_static_get_device) return device_by_id(va_arg(args,int));
    if (method==&input_static_obtain) return copy_event(va_arg(args,void *));
    if (method==&input_static_device_ids) return input_device_ids();
    if (bridge_member(stub_member_of(method))) {
        BArgs b; void *out; bargs_v(stub_member_of(method)->sig,args,&b);
        if (bridge_static_object(stub_member_of(method),&b,&out)) return out;
    }
    if (key_character_map(method)) return key_character_map(method);
    if (method!=&for_name_id) {
        void *text=stub_method_result(NULL,method,stub_takes_object(method) ? va_arg(args,void *) : NULL);
        if (text) return text;
        observed("CallStaticObjectMethodV unsupported"); missing_jni(); return NULL;
    }
    void *str=va_arg(args,void *);
    (void)va_arg(args,int);
    void *loader=va_arg(args,void *);
    return resolve_named(e,cls,method,str,loader);
}
static void *static_object(void *e,void *cls,void *method,...) {
    va_list args;
    va_start(args,method);
    void *result=static_object_v(e,cls,method,args);
    va_end(args);
    return result;
}
static void *static_object_a(void *e,void *cls,void *method,const PlayerValue *args) {
    if (method==&input_static_get_device) return args ? device_by_id((int)args[0].wide) : NULL;
    if (method==&input_static_obtain) return args ? copy_event(args[0].object) : NULL;
    if (method==&input_static_device_ids) return input_device_ids();
    if (bridge_member(stub_member_of(method))) {
        BArgs b; void *out; bargs_a(stub_member_of(method)->sig,args,&b);
        if (bridge_static_object(stub_member_of(method),&b,&out)) return out;
    }
    if (key_character_map(method)) return key_character_map(method);
    if (!args || method!=&for_name_id) {
        void *text=stub_method_result(NULL,method,args && stub_takes_object(method) ? args[0].object : NULL);
        if (text) return text;
        observed("CallStaticObjectMethodA unsupported"); missing_jni(); return NULL;
    }
    return resolve_named(e,cls,method,args[0].object,args[2].object);
}
static void *player_method(const char *owner,const char *name,const char *sig) {
    for (size_t i=0;i<declaration_count();++i) {
        UnityNative *n=declarations+i;
        if (!strcmp(n->class_name,owner) && !strcmp(n->name,name) && !strcmp(n->signature,sig))
            return n->function;
    }
    return NULL;
}
static void *instance_field(void *e,void *cls,const char *name,const char *sig) {
    if (cls==&app_info_class && !strcmp(sig,"Ljava/lang/String;")) {
        if (!strcmp(name,"sourceDir")) return &source_id;
        if (!strcmp(name,"publicSourceDir")) return &public_source_id;
    }
    return required_member(e,cls,name,sig);
}
static void *read_object_field(void *e,void *obj,void *field) {
    (void)e;
    if (obj==&app_info_object && (field==&source_id || field==&public_source_id))
        return pt_string("/switch/gambonanza/game.apk");
    { void *o; if (bridge_object_field(obj,stub_member_of(field),&o)) return o; }
    void *text=stub_string(field);
    if (text) return text;
    observed("GetObjectField unsupported"); missing_jni();return NULL;
}
/* Integer constants Unity and its plugins branch on. 0 for SDK_INT sent them
 * down pre-Android-5 paths (Java Choreographer, legacy storage...). */
static int stub_int(void *field,int64_t *out) {
    StubMember *m=stub_member_of(field);
    if (!m || (strcmp(m->sig,"I") && strcmp(m->sig,"J") && strcmp(m->sig,"F"))) return 0;
    static const struct { const char *name; int value; } known[]={
        {"SDK_INT",33},{"PREVIEW_SDK_INT",0},{"targetSdkVersion",34},{"minSdkVersion",23},
        {"compileSdkVersion",34},{"versionCode",157},
        {"SCREEN_ORIENTATION_UNSPECIFIED",-1},{"SCREEN_ORIENTATION_LANDSCAPE",0},
        {"SCREEN_ORIENTATION_PORTRAIT",1},{"SCREEN_ORIENTATION_USER",2},
        {"SCREEN_ORIENTATION_BEHIND",3},{"SCREEN_ORIENTATION_SENSOR",4},
        {"SCREEN_ORIENTATION_NOSENSOR",5},{"SCREEN_ORIENTATION_SENSOR_LANDSCAPE",6},
        {"SCREEN_ORIENTATION_SENSOR_PORTRAIT",7},{"SCREEN_ORIENTATION_REVERSE_LANDSCAPE",8},
        {"SCREEN_ORIENTATION_REVERSE_PORTRAIT",9},{"SCREEN_ORIENTATION_FULL_SENSOR",10},
        {"SCREEN_ORIENTATION_USER_LANDSCAPE",11},{"SCREEN_ORIENTATION_USER_PORTRAIT",12},
        {"SCREEN_ORIENTATION_FULL_USER",13},{"SCREEN_ORIENTATION_LOCKED",14},
        {"ORIENTATION_PORTRAIT",1},{"ORIENTATION_LANDSCAPE",2},
        {"densityDpi",237},{"widthPixels",1280},{"heightPixels",720},
        {"orientation",2},{"screenLayout",0x13},{"uiMode",0x11},{"touchscreen",3},
        {"keyboard",1},{"keyboardHidden",1},{"hardKeyboardHidden",2},{"navigation",1},
        {"navigationHidden",2},{"colorMode",5},{"x",1280},{"y",720},
        {"left",0},{"top",0},{"right",1280},{"bottom",720},
        {"xdpi",237},{"ydpi",237},{"fontScale",1},{"refreshRate",60},{"density",1},{"scaledDensity",1},
        {"screenWidthDp",864},{"screenHeightDp",486},{"smallestScreenWidthDp",486},
    };
    for (size_t i=0;i<sizeof(known)/sizeof(*known);++i)
        if (!strcmp(m->name,known[i].name)) {
            *out=known[i].value;
            fprintf(trace,"UNITY_JNI_STUB_INT %s.%s -> %d\n",m->owner,m->name,known[i].value);
            return 1;
        }
    return 0;
}
static void (*default_void_v)(void *,void *,void *,va_list);
static void (*default_void_a)(void *,void *,void *,const PlayerValue *);
static void (*default_void)(void *,void *,void *,...);
static void *(*default_from_reflected)(void *,void *);
static void bridge_void_v(void *e,void *obj,void *method,va_list args) {
    StubMember *m=stub_member_of(method);
    if (bridge_member(m)) {
        BArgs b; int64_t r; bargs_v(m->sig,args,&b);
        if (bridge_call(obj,m,&b,&r)) return;
    }
    if (default_void_v) default_void_v(e,obj,method,args);
}
static void bridge_void(void *e,void *obj,void *method,...) {
    va_list args; va_start(args,method); bridge_void_v(e,obj,method,args); va_end(args);
}
static void bridge_void_a(void *e,void *obj,void *method,const PlayerValue *args) {
    StubMember *m=stub_member_of(method);
    if (bridge_member(m)) {
        BArgs b; int64_t r; bargs_a(m->sig,args,&b);
        if (bridge_call(obj,m,&b,&r)) return;
    }
    if (default_void_a) default_void_a(e,obj,method,args);
}
/* CallStaticIntMethod 129/130/131: Integer.parseInt and stubbed statics. */
static int (*default_static_int_v)(void *,void *,void *,va_list);
static int (*default_static_int_a)(void *,void *,void *,const PlayerValue *);
static int static_int_v(void *e,void *cls,void *method,va_list args) {
    int64_t v=0; double r=0;
    va_list copy; va_copy(copy,args);
    int done=stub_scalar_v(NULL,method,copy,&v,&r);
    va_end(copy);
    if (done) return (int)v;
    return default_static_int_v ? default_static_int_v(e,cls,method,args) : 0;
}
static int static_int(void *e,void *cls,void *method,...) {
    va_list args; va_start(args,method); int v=static_int_v(e,cls,method,args); va_end(args); return v;
}
static int static_int_a(void *e,void *cls,void *method,const PlayerValue *args) {
    int64_t v=0; double r=0;
    if (stub_scalar_a(NULL,method,args,&v,&r)) return (int)v;
    return default_static_int_a ? default_static_int_a(e,cls,method,args) : 0;
}
static void *from_reflected(void *e,void *method) {
    if (stub_member_of(method)) return method;
    return default_from_reflected ? default_from_reflected(e,method) : NULL;
}
static int (*default_int_field)(void *,void *,void *);
static int (*default_static_int_field)(void *,void *,void *);
static int64_t (*default_long_field)(void *,void *,void *);
static int64_t (*default_static_long_field)(void *,void *,void *);
static int read_int_field(void *e,void *obj,void *field) {
    int64_t v; if (bridge_int_field(obj,stub_member_of(field),&v) || stub_int(field,&v)) return (int)v;
    return default_int_field ? default_int_field(e,obj,field) : 0;
}
static int read_static_int_field(void *e,void *cls,void *field) {
    int64_t v; if (stub_int(field,&v)) return (int)v;
    return default_static_int_field ? default_static_int_field(e,cls,field) : 0;
}
static float read_float_field(void *e,void *obj,void *field) {
    (void)e; (void)obj; int64_t v; return stub_int(field,&v) ? (float)v : 0.0f;
}
static float read_static_float_field(void *e,void *cls,void *field) {
    (void)e; (void)cls; int64_t v; return stub_int(field,&v) ? (float)v : 0.0f;
}
static int64_t read_long_field(void *e,void *obj,void *field) {
    int64_t v; if (stub_int(field,&v)) return v;
    return default_long_field ? default_long_field(e,obj,field) : 0;
}
static int64_t read_static_long_field(void *e,void *cls,void *field) {
    int64_t v; if (stub_int(field,&v)) return v;
    return default_static_long_field ? default_static_long_field(e,cls,field) : 0;
}
static void *activity_field(void *e,void *cls,const char *name,const char *sig) {
    if (cls==lookup_class("com/unity3d/player/UnityPlayer") && !strcmp(name,"currentActivity") &&
        !strcmp(sig,"Landroid/app/Activity;")) return &current_activity_id;
    return required_member(e,cls,name,sig);
}
static void *read_static_object(void *e,void *cls,void *field) {
    (void)e;
    if (cls==lookup_class("com/unity3d/player/UnityPlayer") && field==&current_activity_id) return &activity_object;
    void *text=stub_string(field);
    if (text) return text;
    observed("GetStaticObjectField unsupported"); missing_jni();return NULL;
}
static int try_player(void) {
    const char *owner="com/unity3d/player/UnityPlayerForActivityOrService";
    void (*init)(void *,void *,void *,int,void *)=player_method("com/unity3d/player/UnityPlayer","initJni","(Landroid/content/Context;ILjava/lang/String;)V");
    void (*surface)(void *,void *,int,void *)=player_method(owner,"nativeRecreateGfxState","(ILandroid/view/Surface;)V");
    void (*changed)(void *,void *)=player_method(owner,"nativeSendSurfaceChangedEvent","()V");
    void (*resume)(void *,void *)=player_method(owner,"nativeResume","()V");
    void (*focus)(void *,void *,unsigned char)=player_method(owner,"nativeFocusChanged","(Z)V");
    unsigned char (*render)(void *,void *)=player_method(owner,"nativeRender","()Z");
    if (!init || !surface || !changed || !resume || !focus || !render) {
        observed("UNITY_PLAYER_METHOD_MISSING");
        return 1;
    }
    if (R_FAILED(nwindowSetDimensions(nwindowGetDefault(),1280,720))) {
        observed("UNITY_PLAYER_WINDOW_FAILED");
        return 1;
    }
    env_table[28]=(const void*)build_object;env_table[29]=(const void*)build_v;env_table[30]=(const void*)build_a;
    env_table[10]=(const void*)super_class;env_table[11]=(const void*)assignable;
    env_table[32]=(const void*)instance_of;
    env_table[31]=(const void*)player_class;
    env_table[33]=(const void*)instance_method_id;
    env_table[94]=(const void*)instance_field;env_table[95]=(const void*)read_object_field;
    env_table[144]=(const void*)activity_field;env_table[145]=(const void*)read_static_object;
    /* CallVoidMethod 61/62/63 reach Handler, Message and Choreographer. */
    if (env_table[62]!=(const void*)bridge_void_v) {
        default_void_v=(void*)env_table[62]; default_void_a=(void*)env_table[63]; default_void=(void*)env_table[61];
        env_table[61]=(const void*)bridge_void; env_table[62]=(const void*)bridge_void_v; env_table[63]=(const void*)bridge_void_a;
    }
    /* FromReflectedMethod 7: JNIBridge.invoke turns the Method it receives
     * back into the ID Unity compares; ours is the method ID itself. */
    if (env_table[7]!=(const void*)from_reflected) { default_from_reflected=(void*)env_table[7]; env_table[7]=(const void*)from_reflected; }
    /* GetIntField 100, GetLongField 101, GetStaticIntField 150, GetStaticLongField 151. */
    if (env_table[100]!=(const void*)read_int_field) { default_int_field=(void*)env_table[100]; env_table[100]=(const void*)read_int_field; }
    if (env_table[101]!=(const void*)read_long_field) { default_long_field=(void*)env_table[101]; env_table[101]=(const void*)read_long_field; }
    if (env_table[150]!=(const void*)read_static_int_field) { default_static_int_field=(void*)env_table[150]; env_table[150]=(const void*)read_static_int_field; }
    /* GetFloatField 102 / GetStaticFloatField 152 (Configuration.fontScale). */
    env_table[102]=(const void*)read_float_field; env_table[152]=(const void*)read_static_float_field;
    if (env_table[151]!=(const void*)read_static_long_field) { default_static_long_field=(void*)env_table[151]; env_table[151]=(const void*)read_static_long_field; }
    env_table[113]=(const void*)static_method_id;
    if (env_table[130]!=(const void*)static_int_v) {
        default_static_int_v=(void*)env_table[130]; default_static_int_a=(void*)env_table[131];
        env_table[129]=(const void*)static_int; env_table[130]=(const void*)static_int_v; env_table[131]=(const void*)static_int_a;
    }
    env_table[34]=(const void*)call_object; env_table[35]=(const void*)call_object_v; env_table[36]=(const void*)call_object_a;
    env_table[114]=(const void*)static_object; env_table[115]=(const void*)static_object_v; env_table[116]=(const void*)static_object_a;
    env_table[167]=(const void*)new_class_name;
    install_input_calls();
    diag_start(trace,unity_runtime_base());
    diag_self_test();
    InjectFn inject_fn=player_method("com/unity3d/player/UnityPlayer","nativeInjectEvent","(Landroid/view/InputEvent;I)Z");
    if (!inject_fn) observed("UNITY_INPUT_UNAVAILABLE nativeInjectEvent");
    observed("UNITY_PLAYER_INIT_ENTER");
    init(&env,&player_object,&activity_object,0,NULL);
    /* Android's order: the activity resumes, then its SurfaceView reports
     * surfaceCreated/surfaceChanged, then the window gets focus. 0.51 sent the
     * surface first and Unity kept a 0x0 screen. */
    void (*config_changed)(void *,void *,void *)=player_method(owner,"nativeConfigurationChanged","(Landroid/content/res/Configuration;)V");
    void (*orientation)(void *,void *,int,int)=player_method(owner,"nativeOrientationChanged","(II)V");
    if (config_changed) config_changed(&env,&player_object,new_stub_object(stub_class("android/content/res/Configuration")));
    if (orientation) orientation(&env,&player_object,2,0);   /* natural landscape, rotation 0 */
    observed("UNITY_PLAYER_RESUME_ENTER");
    resume(&env,&player_object);
    observed("UNITY_PLAYER_SURFACE_ENTER");
    surface(&env,&player_object,0,&surface_object);
    changed(&env,&player_object);
    focus(&env,&player_object,1);
    PadState controller;
    /* Any controller: detached Joy-Cons are not always player 1, and
     * 0.56 read nothing for ~30 s after launch. */
    padConfigureInput(8,HidNpadStyleSet_NpadStandard);
    padInitializeAny(&controller);
    hidInitializeTouchScreen();
    unsigned start=unity_swap_count();
    unsigned frames=0;
    int presented=0;
    observed("UNITY_PLAYER_RENDER_ENTER");
    while (appletMainLoop()) {
        psig_safepoint();   /* the main thread runs C#: Boehm signals it too */
        padUpdate(&controller);
        u64 held=padGetButtons(&controller);
        if ((held & HidNpadButton_Plus) && (held & HidNpadButton_Minus)) {
            observed("UNITY_PLAYER_USER_EXIT");
            break;
        }
        if (inject_fn) {
            hbegin(inject_fn,(held&HidNpadButton_A)!=0);
            if (!touch_only) pump_pad(inject_fn,&controller);
            pump_touch(inject_fn);
            hend();
            hconfirm(inject_fn);
        }
        if (frames<5) { fprintf(trace,"UNITY_PLAYER_FRAME_ENTER n=%u\n",frames); if (!frames) diag_mark(trace,"first_frame"); else diag_flush(trace); }
        /* Run the UI looper like Android's main thread does between frames:
         * Unity's UI pipe callbacks and Choreographer frame callbacks. */
        for (int pumped=0;pumped<16 && ALooper_pollOnce(0,NULL,NULL,NULL)==-2;++pumped) {}
        /* The surface size again once Unity runs its frames. */
        if (frames==3 || frames==30) changed(&env,&player_object);
        unsigned char keep=render(&env,&player_object);
        ++frames;
        unsigned swaps=unity_swap_count()-start;
        diag_frame(frames,swaps);
        if (frames==3) fflush(trace);   /* boot finished: one write, then none while playing */
        if (frames%900==0)   /* every ~30 s: what reached Unity */
            fprintf(trace,"INPUT_SUMMARY frames=%u touch=%u/%u/%u keys=%u/%u\n",frames,inject_counts[1][ACT_DOWN],
                    inject_counts[1][ACT_MOVE],inject_counts[1][ACT_UP],inject_counts[2][ACT_DOWN],inject_counts[2][ACT_UP]);
        if (frames<=5) { fprintf(trace,"UNITY_PLAYER_FRAME_RETURN n=%u keep=%u swaps=%u\n",frames,keep,swaps); diag_flush(trace); }
        if (!presented && swaps) {
            presented=1;
            appletSetCpuBoostMode(ApmCpuBoostMode_Normal);   /* the GPU needs its clock back */
            fprintf(trace,"UNITY_PLAYER_EGL_SWAP frames=%u swaps=%u\n",frames,swaps);
            diag_flush(trace);
        }
        if (!keep) {
            observed("UNITY_PLAYER_RENDER_STOP");
            break;
        }
        if (!swaps) svcSleepThread(16666667);
    }
    fprintf(trace,"UNITY_PLAYER_RENDER_END calls=%u swaps=%u\n",frames,unity_swap_count()-start);
    diag_flush(trace);
    return presented ? 0 : 1;
}
static void *find_class(void *e,const char *s) {
    (void)e;
    if (unity_runtime_started()) {
        void *cls=lookup_class(s);
        if (cls) return cls;
        fprintf(trace,"UNITY_JNI_CLASS_REQUIRED %.192s\n",s);diag_flush(trace);
        cls=stub_class(s);
        if (cls) return cls;
        missing_jni();
    }
    return guest_string(s,"com/unity3d/player/NativeLoader") ? &class_token : NULL;
}
static int register_methods(void *e,void *clazz,const Native *methods,int count) {
    (void)e;
    if (unity_runtime_started()) return register_unity_methods(clazz,methods,count);
    if (clazz!=&class_token || count!=2 || !inside(methods,2*sizeof(*methods))) return -1;
    unsigned seen=0;
    for (int i=0;i<count;i++) {
        if (!inside(methods[i].function,4)) return -1;
        if (guest_string(methods[i].name,"load") && guest_string(methods[i].signature,"(Ljava/lang/String;)Z")) { seen|=1; native_load=methods[i].function; }
        else if (guest_string(methods[i].name,"unload") && guest_string(methods[i].signature,"()Z")) seen|=2;
        else return -1;
    }
    registered=(seen==3);
    return registered ? 0 : -1;
}
static void fatal(void *envp,const char *msg) {
    (void)envp;
    fprintf(trace,"JNI_FATAL %.1024s\n",msg); diag_flush(trace);
    if (in_load) longjmp(guest_exit,1);
    longjmp(guest_exit,2);
}
static void guest_stack_failure(void) {
    fputs("GUEST_STACK_CHECK_FAILED\n",trace); diag_flush(trace); longjmp(guest_exit,2);
}

/* For this pinned libmain, all invoked external calls use JUMP_SLOT.
 * Resolve by ELF symbol name, before changing the mapping to executable. */
static uintptr_t load_import(const char *s) {
    if (!strcmp(s,"malloc")) return (uintptr_t)load_malloc;
    if (!strcmp(s,"free")) return (uintptr_t)load_free;
    if (!strcmp(s,"memcpy")) return (uintptr_t)load_copy;
    if (!strcmp(s,"snprintf")) return (uintptr_t)load_format;
    if (!strcmp(s,"dlopen")) return (uintptr_t)open_guest;
    if (!strcmp(s,"dlerror")) return (uintptr_t)guest_dlerror;
    if (!strcmp(s,"dlsym")) return (uintptr_t)lookup_guest;
    if (!strcmp(s,"dlclose")) return (uintptr_t)close_guest;
    if (!strcmp(s,"__stack_chk_fail")) return (uintptr_t)guest_stack_failure;
    return 0;
}
static int bind_load_imports(Module *m) {
    uint64_t table=read64(m->file+40);
    unsigned count=read16(m->file+60), stride=read16(m->file+58);
    unsigned resolved=0;
    for (unsigned i=0;i<count;i++) {
        const uint8_t *s=m->file+table+i*stride;
        if (read32(s+4)!=4 || !(read64(s+8)&2)) continue;
        const uint8_t *sym=m->file+table+read32(s+40)*stride;
        if (read32(sym+40)>=count) return 1;
        const uint8_t *str=m->file+table+read32(sym+40)*stride;
        if (!fits(read64(str+24),read64(str+32),m->file_size)) return 1;
        for (size_t n=0;n<read64(s+32);n+=24) {
            const uint8_t *r=m->file+read64(s+24)+n;
            if (read32(r+8)!=1026) continue;
            uint32_t name=read32(m->file+read64(sym+24)+(size_t)read32(r+12)*24);
            if (name>=read64(str+32)) return 1;
            const char *label=(const char*)m->file+read64(str+24)+name;
            if (!memchr(label,0,read64(str+32)-name)) return 1;
            uintptr_t value=load_import(label);
            if (!value) continue;
            memcpy(m->write+read64(r)-m->low,&value,sizeof(value)); resolved++;
        }
    }
    return resolved!=9;
}

static int exercise_load(const Module *m,const void *vm) {
    uintptr_t saved_tls;
    __asm__ volatile ("mrs %0,tpidr_el0":"=r"(saved_tls));
    /* libmain reads Android's guard at thread-pointer + 40. libnx's
     * __aarch64_read_tp uses TPIDRRO_EL0; keep its own TLS untouched. */
    _Alignas(16) uintptr_t guest_tls[8]={0};
    guest_tls[5]=portGuestGuard();
    active_vm=vm; requests=0; in_load=0; native_load=NULL;
    registered=0; load_allocation=NULL;
    int stopped=setjmp(guest_exit);
    if (!stopped) {
        int (*onload)(void *,void *)=(void*)(m->base+m->entry-m->low);
        fputs("LIBMAIN_JNI_ENTER\n",trace); diag_flush(trace);
        int version=onload((void*)vm,NULL);
        fprintf(trace,"LIBMAIN_JNI_RETURN version=0x%x registered=%d\n",version,registered);
        if (version!=0x10006 || !registered || !native_load) return 9;
        fputs("NATIVE_LOAD_ENTER\n",trace); diag_flush(trace);
        in_load=1;
        __asm__ volatile ("msr tpidr_el0,%0"::"r"(guest_tls):"memory");
        unsigned char result=native_load(&env,&class_token,(void*)directory);
        __asm__ volatile ("msr tpidr_el0,%0"::"r"(saved_tls):"memory");
        fprintf(trace,"NATIVE_LOAD_RETURN value=%u requests=%u\n",result,requests);
    }
    __asm__ volatile ("msr tpidr_el0,%0"::"r"(saved_tls):"memory");
    in_load=0;
    free(load_allocation); load_allocation=NULL;
    fprintf(trace,"NATIVE_LOAD_END requests=%u guest_fatal=%d\n",requests,stopped==1);
    diag_flush(trace);
    return (stopped==1 || stopped==2 || !requests) ? 11 : 0;
}
#endif

/* scan_sections has validated the ELF section ranges and stage_elf has
 * validated the PT_LOAD ranges. Check the actual rebased slot values. */
static int check_unity_initializers(FILE *log, const Module *m) {
    const uint8_t *headers=m->file+read64(m->file+32);
    unsigned count=read16(m->file+56), stride=read16(m->file+54);
    uint64_t array=0, bytes=0;
    for (unsigned i=0;i<count;++i) {
        const uint8_t *ph=headers+i*stride;
        if (read32(ph)!=2) continue;
        uint64_t offset=read64(ph+8), length=read64(ph+32);
        if (!fits(offset,length,m->file_size) || length%16) return 29;
        for (size_t j=0;j<length;j+=16) {
            const uint8_t *tag=m->file+offset+j;
            if (!read64(tag)) break;
            if (read64(tag)==25) array=read64(tag+8);
            if (read64(tag)==27) bytes=read64(tag+8);
        }
    }
    if (array<m->low || array%8 || bytes!=480*8 ||
        !fits(array-m->low,bytes,m->span)) return 29;
    for (size_t j=0;j<bytes;j+=8) {
        uint64_t ptr=read64(m->write+(array-m->low)+j);
        if (ptr<m->base || ptr-m->base>=m->span) {
            fprintf(log,"UNITY_INIT_OUTSIDE_IMAGE slot=%zu\n",j/8);
            return 29;
        }
        uint64_t target=m->low+(ptr-m->base);
        int valid=0;
        for (unsigned i=0;i<count;++i) {
            const uint8_t *ph=headers+i*stride;
            uint64_t start=read64(ph+16);
            if (read32(ph)==1 && (read32(ph+4)&1) && !(target%4) &&
                target>=start && fits(target-start,4,read64(ph+32))) {
                valid=1;
                break;
            }
        }
        if (!valid) {
            fprintf(log,"UNITY_INIT_INVALID_TARGET slot=%zu va=0x%" PRIx64 "\n",j/8,target);
            return 29;
        }
    }
    fprintf(log,"UNITY_INIT_ARRAY targets_verified=%zu executed=0\n",(size_t)(bytes/8));
    return 0;
}

int prepare_module(FILE *log,const char *path,const uint8_t *elf,size_t file_size,
                   uint8_t *image,size_t span,uint64_t low) {
    Module m={.file=elf,.file_size=file_size,.write=image,.base=(uintptr_t)image,.span=span,.low=low};
    int err=scan_sections(&m);
    if (err) { fprintf(log,"RELOCATION_ERROR %d\n",err); return err; }
    fprintf(log,"RELATIVE_APPLIED %zu local_symbols_applied=%zu named_relocations_pending=%zu\n",m.relative,m.local,m.pending);
    if (!strcmp(path,"lib/arm64-v8a/libunity.so")) return check_unity_initializers(log,&m);
    if (strcmp(path,"lib/arm64-v8a/libmain.so")) return 0;
    if (m.entry<low || !fits(m.entry-low,4,span) || m.entry!=0x4a80 || m.relative!=9 || m.pending!=12) return 7;
    return 0;
}

int run_native_loader(FILE *log,const uint8_t *elf,size_t file_size,
                      uint8_t *image,size_t span,uint64_t low) {
#ifdef __SWITCH__
    Module m={.file=elf,.file_size=file_size,.span=span,.low=low};
    int err=0;
    Jit jit;
    Result rc=jitCreate(&jit,(span+4095)&~(size_t)4095);
    if (R_FAILED(rc)) { fprintf(log,"JIT_CREATE_ERROR 0x%08x\n",rc); return 8; }
    rc=jitTransitionToWritable(&jit);
    if (R_SUCCEEDED(rc)) {
        m.write=jitGetRwAddr(&jit); m.base=(uintptr_t)jitGetRxAddr(&jit);
        memcpy(m.write,image,span);
        m.relative=m.local=m.pending=0;
        err=scan_sections(&m); /* rebase onto the execution alias */
        if (!err) err=bind_load_imports(&m);
        if (!err) rc=jitTransitionToExecutable(&jit);
    }
    if (!err && R_SUCCEEDED(rc)) {
        static const void *vm_table[8];
        static const void **vm=vm_table;
        load_thread=threadGetSelf();
        for (size_t i=0;i<8;i++) vm_table[i]=(const void*)vm_zero;
        vm_table[4]=(const void*)attach;vm_table[6]=(const void*)get_env;vm_table[7]=(const void*)attach;
        for (size_t i=0;i<sizeof(env_table)/sizeof(*env_table);i++) env_table[i]=jni_defaults[i];
        env_table[4]=(const void*)version_jni;
        env_table[19]=(const void*)push_local;env_table[20]=(const void*)pop_local;
        env_table[26]=(const void*)ensure_local;
        env_table[15]=(const void*)no_throwable;
        env_table[21]=(const void*)global_ref;env_table[22]=(const void*)drop_global;
        env_table[23]=(const void*)drop_ref;env_table[24]=(const void*)same_object;
        env_table[25]=(const void*)same_ref;env_table[228]=(const void*)no_exception;
        env_table[6]=(const void*)find_class;
        env_table[18]=(const void*)fatal;
        env_table[215]=(const void*)register_methods;
        install_arrays(env_table);
        active_base=m.base; active_span=span; registered=0; trace=log;
        FILE *touch_flag=fopen("sdmc:/switch/gambonanza/legacy_touch_only","rb");
        touch_only=touch_flag!=NULL;
        if (touch_flag) fclose(touch_flag);
        FILE *legacy=fopen("sdmc:/switch/gambonanza/legacy_input","rb");
        hg.raw=legacy!=NULL;
        if(legacy)fclose(legacy);
        fprintf(trace,"HYBRID enabled=%d\n",!hg.raw && !touch_only);
        fprintf(trace,"LOCAL_TOUCH_ONLY %d\n",touch_only);
        diag_start(log,0);
        env_table[164]=(const void*)string_length; /* ASCII: UTF-16 length == UTF-8 length */
        env_table[168]=(const void*)string_length;
        env_table[169]=(const void*)string_chars;
        env_table[170]=(const void*)release_chars;
        env_table[219]=(const void*)get_vm;
        err=exercise_load(&m,&vm);
    }
    if (R_FAILED(rc)) { fprintf(log,"JIT_TRANSITION_ERROR 0x%08x\n",rc); err=10; }
    jitClose(&jit);
    return err;
#else
    (void)elf; (void)file_size; (void)image; (void)span; (void)low;
    fputs("NATIVE_LOAD_PENDING_SWITCH\n",log);
    return 0;
#endif
}
