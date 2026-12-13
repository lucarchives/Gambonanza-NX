#include "mobile_loop.h"
#include "diag.h"
#include "unity_runtime.h"
#include <stdlib.h>
#include <string.h>
#ifdef __SWITCH__
#include <malloc.h>
#include <switch.h>
#endif

/* Addresses from the ELF dynamic table of the checksum-pinned 1.5.7 APK.
 * Named relocations already carry resolved host addresses in the staged image.
 * Rebase internal targets only at ELF relocation locations. */
enum { RELA=0x3810, RELA_BYTES=844992, JMPREL=0xd1cd0, JMPREL_BYTES=8112,
       INIT_ARRAY=0x152daf0, INIT_COUNT=480, JNI_ENTRY=0x7d2e70 };
typedef struct { size_t start,end; unsigned flags; } Segment;
static Segment segments[6];
static uintptr_t base;
static int started;
static uint64_t word(const void *p) { uint64_t n;memcpy(&n,p,8);return n; }
static size_t round_page(size_t n) { return (n+4095)&~(size_t)4095; }
static int executable(size_t offset) {
    for (size_t i=0;i<6;++i)
        if (segments[i].flags==5 && offset>=segments[i].start && offset+4<=segments[i].end) return 1;
    return 0;
}
static int rebase(uint8_t *copy,const uint8_t *old,size_t size,uintptr_t dest,size_t table,size_t bytes,size_t *changes) {
    if (table>size || bytes>size-table || bytes%24) return 1;
    for (size_t i=0;i<bytes;i+=24) {
        const uint8_t *r=old+table+i;
        uint64_t slot=word(r),type=(uint32_t)word(r+8);
        if (slot>size-8) return 1;
        uintptr_t target=word(old+slot);
        if (type==1027) {
            uint64_t add=word(r+16);
            if (add>=size || target!=(uintptr_t)old+add) return 1;
            target=dest+add;
        } else if (type==1025 || type==1026 || type==257) {
            if (target<(uintptr_t)old || target-(uintptr_t)old>=size) continue;
            target=dest+(target-(uintptr_t)old);
        } else return 1;
        memcpy(copy+slot,&target,8);
        ++*changes;
    }
    return 0;
}
/* The pinned ELF dedicates a complete load segment to RELRO. Relocations
 * are finished before mapping, so these pages can start read-only. */
static int final_ranges(FILE *log,Segment ranges[6],size_t lo,size_t hi) {
    int found=0;
    for (size_t i=0;i<6;++i) {
        Segment r=segments[i];
        r.start&=~(size_t)4095;
        r.end=round_page(r.end);
        if (r.start<hi && lo<r.end) {
            if (r.start!=lo || r.end!=hi || r.flags!=6) return 32;
            r.flags=4;
            found++;
        }
        ranges[i]=r;
        fprintf(log,"UNITY_PAGE_RANGE segment=%zu offset=0x%zx bytes=0x%zx flags=%u\n",
            i,r.start,r.end-r.start,r.flags);
    }
    return found==1 ? 0 : 32;
}
#ifdef __SWITCH__
static void log_region(FILE *log,const char *label,uintptr_t address) {
    MemoryInfo info;
    u32 page;
    Result rc=svcQueryMemory(&info,&page,address);
    if (R_SUCCEEDED(rc)) fprintf(log,"UNITY_REGION %s type=%u attr=0x%x perm=%u remaining=0x%zx\n",
        label,info.type,info.attr,info.perm,(size_t)(info.size-(address-info.addr)));
    else fprintf(log,"UNITY_QUERY %s rc=0x%x\n",label,rc);
    diag_flush(log);
}
#endif
int prepare_unity_runtime(FILE *log,const uint8_t *old,size_t size) {
    if (size!=0x16af230 || word(old+32)!=64 || old[54]!=56 || old[56]!=11) return 32;
    size_t loads=0,relro_start=0,relro_end=0;
    for (size_t i=0;i<11;++i) {
        const uint8_t *ph=old+64+i*56;
        uint32_t type=(uint32_t)word(ph),flags=(uint32_t)(word(ph)>>32);
        size_t va=word(ph+16),length=word(ph+40);
        if (type!=1 && type!=0x6474e552) continue;
        if (va>size || length>size-va) return 32;
        if (type!=1) {relro_start=va&~(size_t)4095;relro_end=(va+length)&~(size_t)4095;continue;}
        if (loads==6 || (flags!=4 && flags!=5 && flags!=6) ||
            (loads && round_page(segments[loads-1].end)>(va&~(size_t)4095))) return 32;
        segments[loads++]=(Segment){va,va+length,flags};
    }
    if (loads!=6 || !executable(JNI_ENTRY)) return 32;
    Segment ranges[6];
    if (final_ranges(log,ranges,relro_start,relro_end)) return 32;
    size_t span=round_page(size);
#ifdef __SWITCH__
    Handle proc=envGetOwnProcessHandle();
    if (proc==INVALID_HANDLE || !envIsSyscallHinted(0x77) || !envIsSyscallHinted(0x78) || !envIsSyscallHinted(0x73)) {
        fputs("UNITY_RUNTIME_UNAVAILABLE process-code mapping permissions unavailable\n",log);return 33;
    }
    uint8_t *copy=memalign(4096,span);
    if (!copy) return 33;
    virtmemLock();
    void *slice=virtmemFindCodeMemory(span+0x3000,4096);
    void *destination=slice ? (void *)(((uintptr_t)slice+0x3fff)&~(uintptr_t)0x3fff) : NULL;
    VirtmemReservation *reservation=destination ? virtmemAddReservation(destination,span) : NULL;
    virtmemUnlock();
    if (!reservation) {free(copy);return 33;}
#else
    uint8_t *copy=malloc(span);
    if (!copy) return 33;
    void *destination=copy;
    (void)relro_start;(void)relro_end;
#endif
    uintptr_t dest=(uintptr_t)destination;
    memcpy(copy,old,size);memset(copy+size,0,span-size);
    size_t changes=0;
    int err=rebase(copy,old,size,dest,RELA,RELA_BYTES,&changes) ||
            rebase(copy,old,size,dest,JMPREL,JMPREL_BYTES,&changes) || changes!=35190;
    for (size_t i=0;!err && i<INIT_COUNT;++i) {
        uintptr_t fn=word(copy+INIT_ARRAY+i*8);
        err=fn<dest || fn-dest>=size || (fn&3) || !executable(fn-dest);
    }
    fprintf(log,"UNITY_RUNTIME_LAYOUT internal_relocations=%zu initializer_targets=%d valid=%d\n",
            changes,err?0:INIT_COUNT,!err);diag_flush(log);
#ifdef __SWITCH__
    Result rc=0;
    if (!err) {
        armDCacheFlush(copy,span);
        size_t mapped=0;
        for (size_t i=0;i<loads;++i) {
            Segment r=ranges[i];
            size_t len=r.end-r.start;
            uintptr_t dst=dest+r.start,src=(uintptr_t)copy+r.start;
            rc=svcMapProcessCodeMemory(proc,dst,src,len);
            fprintf(log,"UNITY_MAP segment=%zu offset=0x%zx rc=0x%x\n",i,r.start,rc);diag_flush(log);
            if (R_FAILED(rc)) {log_region(log,"source",src);log_region(log,"destination",dst);break;}
            ++mapped;
            unsigned perm=r.flags==5 ? Perm_Rx : r.flags==6 ? Perm_Rw : Perm_R;
            rc=svcSetProcessMemoryPermission(proc,dst,len,perm);
            fprintf(log,"UNITY_PERMISSIONS segment=%zu perm=%u rc=0x%x\n",i,perm,rc);diag_flush(log);
            if (R_FAILED(rc)) {log_region(log,"destination",dst);break;}
            if (perm==Perm_Rx) armICacheInvalidate((void *)dst,len);
        }
        if (R_FAILED(rc)) {
            int still_mapped=0;
            while (mapped) {
                size_t i=--mapped;
                Segment r=ranges[i];
                Result undo=svcUnmapProcessCodeMemory(proc,dest+r.start,(uintptr_t)copy+r.start,r.end-r.start);
                fprintf(log,"UNITY_UNMAP segment=%zu rc=0x%x\n",i,undo);
                if (R_FAILED(undo)) still_mapped=1;
            }
            if (still_mapped) copy=NULL;
        }
    }
    fprintf(log,"UNITY_RUNTIME_MAP rc=0x%x\n",rc);diag_mark(log,"unity_map");
    /* Keep the gaps reserved while the guest image is alive. */
    if (!err && R_SUCCEEDED(rc)) {base=dest;return 0;}
    virtmemLock();virtmemRemoveReservation(reservation);virtmemUnlock();
    free(copy);return 33;
#else
    free(copy);return err ? 32 : 0;
#endif
}
int unity_runtime_code(const void *p) {
    uintptr_t addr=(uintptr_t)p;
    return base && addr>=base && addr-base<0x16af230 && !(addr&3) && executable(addr-base);
}
uintptr_t unity_runtime_base(void) {return base;}
int unity_runtime_started(void) {return started;}
int start_unity_runtime(FILE *log,const void *vm) {
    if (!base || started) return -1;
    started=1;
    for (size_t i=0;i<INIT_COUNT;++i) {
        uintptr_t target=word((const void *)(base+INIT_ARRAY+8*i));
        if (target<base || target-base>=0x16af230 || !executable(target-base) || (target&3)) return -1;
        /* One line per initializer cost ~1000 SD writes; a crash names
         * the initializer by its pc anyway. */
        ((void (*)(void))target)();

    }
    fprintf(log,"UNITY_INIT_DONE count=%u\n",(unsigned)INIT_COUNT);
    /* Android's UI thread owns a Looper before any native code runs; Unity
     * reads it with ALooper_forThread() in JNI_OnLoad (NULL crashed 0.47). */
    fprintf(log,"UI_LOOPER prepared=%d\n",ALooper_prepare(0)!=NULL);
    fputs("UNITY_JNI_ENTER\n",log);diag_flush(log);
    int version=((int (*)(const void *,void *))(base+JNI_ENTRY))(vm,NULL);
    fprintf(log,"UNITY_JNI_RETURN version=0x%x\n",version);diag_mark(log,"jni_onload");
    return version;
}
