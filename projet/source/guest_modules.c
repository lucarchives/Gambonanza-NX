/* dlopen for the APK's own libraries (libil2cpp.so, libc++_shared.so...).
 * stage.c copies each library at its link addresses and group.c binds its
 * imports there, in the heap. On first dlopen the image is copied again,
 * every relocated pointer into a staged image is moved to that image's
 * final address, and the segments are mapped as process code memory with
 * their ELF permissions. Then DT_INIT and DT_INIT_ARRAY run. */
#include "guest_modules.h"
#include "group.h"
#include "diag.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SWITCH__
#include <malloc.h>
#include <switch.h>
#endif

typedef struct {
    const uint8_t *old;      /* staged copy: link address 0 maps here */
    size_t size;
    uintptr_t dest;          /* final address, 0 while unmapped */
    int ready;               /* initializers ran */
    uint64_t symtab, strtab, gnu_hash;
} Module;
enum { MAX_MODULES=16 };
static Module mods[MAX_MODULES];
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;

static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v,p,8); return v; }
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v,p,4); return v; }
static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v,p,2); return v; }
static size_t round_page(size_t n) { return (n+4095)&~(size_t)4095; }
static const char *base_name(const char *path) {
    const char *s=strrchr(path,'/');
    return s ? s+1 : path;
}
static int staged_index(const char *name) {
    for (size_t i=0;i<staged_count() && i<MAX_MODULES;++i)
        if (!strcmp(staged_name(i),name)) return (int)i;
    return -1;
}
/* A pointer into any staged image goes to that image's final address. */
static uintptr_t translate(uintptr_t t) {
    for (size_t i=0;i<MAX_MODULES;++i) {
        Module *m=mods+i;
        if (m->dest && t>=(uintptr_t)m->old && t-(uintptr_t)m->old<m->size) return m->dest+(t-(uintptr_t)m->old);
    }
    return t;
}
typedef struct { uint64_t rela, relasz, jmprel, pltrelsz, init, init_array, init_arraysz, symtab, strtab, gnu_hash; } Dynamic;
static int read_dynamic(const uint8_t *img,size_t size,Dynamic *d,int (*needed)(const char *)) {
    memset(d,0,sizeof(*d));
    if (size<64 || memcmp(img,"\177ELF",4) || rd16(img+54)!=56) return -1;
    uint64_t phoff=rd64(img+32); unsigned phnum=rd16(img+56);
    if (phoff>size || phnum>(size-phoff)/56) return -1;
    uint64_t dyn=0;
    for (unsigned i=0;i<phnum;++i) {
        const uint8_t *ph=img+phoff+56*i;
        if (rd32(ph)==2) dyn=rd64(ph+16);
    }
    if (!dyn || dyn>=size) return -1;
    for (const uint8_t *e=img+dyn;e+16<=img+size && rd64(e);e+=16) {
        uint64_t tag=rd64(e), v=rd64(e+8);
        switch (tag) {
        case 7: d->rela=v; break;        case 8: d->relasz=v; break;
        case 23: d->jmprel=v; break;     case 2: d->pltrelsz=v; break;
        case 12: d->init=v; break;
        case 25: d->init_array=v; break; case 27: d->init_arraysz=v; break;
        case 6: d->symtab=v; break;      case 5: d->strtab=v; break;
        case 0x6ffffef5: d->gnu_hash=v; break;
        }
    }
    if (needed && d->strtab<size)
        for (const uint8_t *e=img+dyn;e+16<=img+size && rd64(e);e+=16)
            if (rd64(e)==1 && d->strtab+rd64(e+8)<size && needed((const char *)img+d->strtab+rd64(e+8))) return -1;
    return 0;
}
static int relocate_table(uint8_t *copy,const uint8_t *old,size_t size,uintptr_t dest,uint64_t table,uint64_t bytes,size_t *moved) {
    if (!bytes) return 0;
    if (table>size || bytes>size-table || bytes%24) return -1;
    for (uint64_t i=0;i<bytes;i+=24) {
        const uint8_t *r=old+table+i;
        uint64_t slot=rd64(r); uint32_t type=(uint32_t)rd64(r+8);
        if (slot>size-8) return -1;
        uintptr_t target;
        if (type==1027) target=dest+rd64(r+16);                     /* RELATIVE */
        else if (type==257 || type==1025 || type==1026) target=translate(rd64(old+slot)); /* ABS64, GLOB_DAT, JUMP_SLOT */
        else { diag_log("MODULE_RELOC_UNKNOWN type=%u",type); return -1; }
        memcpy(copy+slot,&target,8);
        ++*moved;
    }
    return 0;
}
static int map_index(int i);
static int map_needed(const char *name) {
    int j=staged_index(name);
    return j<0 ? 0 : map_index(j);
}
static void run_initializers(int i,const Dynamic *d) {
    Module *m=mods+i;
    if (m->ready) return;
    m->ready=1;
    diag_log("MODULE_INIT %s init=%d array=%u",staged_name((size_t)i),d->init!=0,(unsigned)(d->init_arraysz/8));
    if (d->init) ((void (*)(void))(m->dest+d->init))();
    for (uint64_t k=0;k<d->init_arraysz/8;++k) {
        uintptr_t fn=(uintptr_t)rd64((const uint8_t *)m->dest+d->init_array+8*k);
        if (fn && fn!=(uintptr_t)-1) ((void (*)(void))fn)();
    }
    diag_log("MODULE_INIT_DONE %s",staged_name((size_t)i));
}
static int map_index(int i) {
    Module *m=mods+i;
    if (m->dest) return 0;
    size_t size; uint64_t low;
    const uint8_t *old=staged_data((size_t)i,&size,&low);
    if (!old || low) { diag_log("MODULE_UNSTAGED %s",staged_name((size_t)i)); return -1; }
    Dynamic d;
    if (read_dynamic(old,size,&d,map_needed)) { diag_log("MODULE_DYNAMIC_FAIL %s",staged_name((size_t)i)); return -1; }
#ifdef __SWITCH__
    Handle proc=envGetOwnProcessHandle();
    size_t span=round_page(size);
    uint8_t *copy=memalign(0x4000,span);
    if (!copy) { diag_log("MODULE_COPY_FAIL %s bytes=0x%zx",staged_name((size_t)i),span); return -1; }
    virtmemLock();
    void *slice=virtmemFindCodeMemory(span+0x8000,0x4000);
    uintptr_t dest=slice ? ((uintptr_t)slice+0x3fff)&~(uintptr_t)0x3fff : 0;
    VirtmemReservation *rv=dest ? virtmemAddReservation((void *)dest,span) : NULL;
    virtmemUnlock();
    if (!rv) { free(copy); diag_log("MODULE_VA_FAIL %s",staged_name((size_t)i)); return -1; }
    m->old=old; m->size=size; m->dest=dest;
    memcpy(copy,old,size); memset(copy+size,0,span-size);
    size_t moved=0;
    if (relocate_table(copy,old,size,dest,d.rela,d.relasz,&moved) ||
        relocate_table(copy,old,size,dest,d.jmprel,d.pltrelsz,&moved)) {
        diag_log("MODULE_RELOC_FAIL %s",staged_name((size_t)i));
        m->dest=0; free(copy);
        virtmemLock(); virtmemRemoveReservation(rv); virtmemUnlock();
        return -1;
    }
    armDCacheFlush(copy,span);
    uint64_t phoff=rd64(old+32); unsigned phnum=rd16(old+56);
    for (unsigned k=0;k<phnum;++k) {
        const uint8_t *ph=old+phoff+56*k;
        if (rd32(ph)!=1) continue;
        uint32_t flags=rd32(ph+4);
        uint64_t va=rd64(ph+16), memsz=rd64(ph+40);
        size_t start=va&~(uint64_t)4095, end=round_page(va+memsz);
        if (end>span) end=span;
        Result rc=svcMapProcessCodeMemory(proc,dest+start,(uintptr_t)copy+start,end-start);
        u32 perm=(flags & 1) ? Perm_Rx : (flags & 2) ? Perm_Rw : Perm_R;
        if (R_SUCCEEDED(rc)) rc=svcSetProcessMemoryPermission(proc,dest+start,end-start,perm);
        if (R_FAILED(rc)) {
            /* The copy is now partly aliased: leave it, the module is unusable. */
            diag_log("MODULE_MAP_FAIL %s segment=0x%zx bytes=0x%zx perm=%u rc=0x%x",staged_name((size_t)i),start,end-start,perm,rc);
            return -1;
        }
        if (perm==Perm_Rx) armICacheInvalidate((void *)(dest+start),end-start);
    }
    m->symtab=d.symtab; m->strtab=d.strtab; m->gnu_hash=d.gnu_hash;
    staged_moved((size_t)i,(uint8_t *)dest);
    diag_log("MODULE_MAPPED %s base=%p bytes=0x%zx relocations=%zu",staged_name((size_t)i),(void *)dest,span,moved);
    run_initializers(i,&d);
    return 0;
#else
    (void)d; diag_log("MODULE_HOST_UNSUPPORTED %s",staged_name((size_t)i));
    return -1;
#endif
}
void *guest_module_open(const char *path) {
    if (!path) return NULL;
    int i=staged_index(base_name(path));
    if (i<0) return NULL;
    pthread_mutex_lock(&lock);
    int rc=map_index(i);
    pthread_mutex_unlock(&lock);
    return rc ? NULL : mods+i;
}
int guest_module_handle(const void *h) {
    return (const Module *)h>=mods && (const Module *)h<mods+MAX_MODULES;
}
static uint32_t gnu_hash(const char *s) {
    uint32_t h=5381;
    for (;*s;++s) h=h*33+(uint8_t)*s;
    return h;
}
void *guest_module_sym(void *handle,const char *name) {
    Module *m=handle;
    if (!guest_module_handle(m) || !m->dest || !m->gnu_hash || !name) return NULL;
    const uint8_t *b=(const uint8_t *)m->dest, *gh=b+m->gnu_hash;
    uint32_t nb=rd32(gh), symoff=rd32(gh+4), bloom=rd32(gh+8);
    if (!nb) return NULL;
    const uint8_t *buckets=gh+16+(size_t)bloom*8, *chain=buckets+(size_t)nb*4;
    uint32_t h=gnu_hash(name), idx=rd32(buckets+4*(h%nb));
    if (idx<symoff) return NULL;
    for (;;++idx) {
        uint32_t ch=rd32(chain+4*(idx-symoff));
        if ((ch|1)==(h|1)) {
            const uint8_t *sym=b+m->symtab+(size_t)idx*24;
            if (!strcmp((const char *)b+m->strtab+rd32(sym),name) && rd16(sym+6) && rd64(sym+8))
                return (void *)(m->dest+rd64(sym+8));
        }
        if (ch & 1) break;
    }
    return NULL;
}
void guest_module_adopt(const char *name,uintptr_t dest) {
    int i=staged_index(name);
    if (i<0) return;
    size_t size; uint64_t low;
    const uint8_t *old=staged_data((size_t)i,&size,&low);
    Dynamic d;
    pthread_mutex_lock(&lock);
    if (old && !read_dynamic(old,size,&d,NULL)) {
        mods[i]=(Module){old,size,dest,1,d.symtab,d.strtab,d.gnu_hash};
        staged_moved((size_t)i,(uint8_t *)dest);
    }
    pthread_mutex_unlock(&lock);
}
