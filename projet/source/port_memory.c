/* Linux mmap family for guest code, on top of the libnx heap.
 *
 * Unity (Baselib, allocators) and IL2CPP's GC reserve address space with
 * PROT_NONE mappings, commit pages with mprotect, release pages with
 * madvise(MADV_DONTNEED), trim alignment slack with partial munmap and
 * reset ranges with MAP_FIXED. Every mapping is a page-aligned heap block;
 * ranges of a block can be unmapped separately, and the block returns to
 * the heap once none of it remains mapped. All calls go to the diagnostic
 * log (the first ones, then every failure). */
#include "apk_assets.h"
#include "port_memory.h"
#include "diag.h"
#include <errno.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
#include <malloc.h>
#else
#include <sys/mman.h>
#endif

/* Linux values used by the guest. */
enum { L_PROT_READ=1, L_PROT_WRITE=2, L_PROT_EXEC=4 };
enum { L_MAP_SHARED=1, L_MAP_PRIVATE=2, L_MAP_FIXED=0x10, L_MAP_ANON=0x20, L_MAP_NORESERVE=0x4000,
       L_MAP_POPULATE=0x8000, L_MAP_STACK=0x20000, L_MAP_GROWSDOWN=0x100, L_MAP_DENYWRITE=0x800, L_MAP_EXECUTABLE=0x1000, L_MAP_LOCKED=0x2000, L_MAP_NONBLOCK=0x10000, L_MAP_FIXED_NOREPLACE=0x100000 };
enum { L_EEXIST=17, L_EINVAL=22, L_ENOMEM=12, L_EACCES=13 };
enum { LOGGED_CALLS=160 };

typedef struct Block { uint8_t *base; size_t len, live; } Block;
typedef struct Range { uint8_t *p; size_t len; Block *block; struct Range *next; } Range;
static Range *ranges;
static size_t mapped_bytes, block_bytes;
static unsigned calls;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;

static size_t pages(size_t n) { return n>SIZE_MAX-4095 ? 0 : (n+4095)&~(size_t)4095; }
static int aligned(const void *p) { return !((uintptr_t)p & 4095); }
static int should_log(void) { return calls++<LOGGED_CALLS; }

static int set_protection(void *p,size_t n,int prot) {
#ifdef __SWITCH__
    u32 perm=(prot & L_PROT_WRITE) ? Perm_Rw : (prot & L_PROT_READ) ? Perm_R : Perm_None;
    Result rc=svcSetMemoryPermission(p,n,perm);
    /* Page protection only guards against stray accesses; the pages stay
     * usable if the kernel refuses the change, so the call still succeeds. */
    static unsigned refused;
    if (R_FAILED(rc) && refused++<8) diag_log("MPROTECT_KERNEL_REFUSED addr=%p len=0x%zx perm=%u rc=0x%x",p,n,perm,rc);
    return 0;
#else
    return mprotect(p,n,(prot & L_PROT_WRITE) ? PROT_READ|PROT_WRITE : (prot & L_PROT_READ) ? PROT_READ : PROT_NONE);
#endif
}
static Block *new_block_aligned(size_t n,size_t align) {
    Block *b=malloc(sizeof(*b));
    if (!b) return NULL;
#ifdef __SWITCH__
    b->base=memalign(align,n);
#else
    b->base=mmap(NULL,n,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
    if (b->base==MAP_FAILED) b->base=NULL;
#endif
    if (!b->base) { free(b); return NULL; }
    memset(b->base,0,n);
    b->len=n; b->live=n;
    block_bytes+=n;
    return b;
}
static Block *new_block(size_t n) { return new_block_aligned(n,4096); }
static void drop_block(Block *b) {
    set_protection(b->base,b->len,L_PROT_READ|L_PROT_WRITE);
    block_bytes-=b->len;
#ifdef __SWITCH__
    free(b->base);
#else
    munmap(b->base,b->len);
#endif
    free(b);
}
static Range *range_at(const uint8_t *p) {
    for (Range *r=ranges;r;r=r->next)
        if (p>=r->p && p<r->p+r->len) return r;
    return NULL;
}
/* Whole [p,p+n) mapped by this layer, possibly over several ranges. */
static int covered(const uint8_t *p,size_t n) {
    const uint8_t *end=p+n;
    while (p<end) {
        Range *r=range_at(p);
        if (!r) return 0;
        p=r->p+r->len;
    }
    return 1;
}
#ifdef __SWITCH__
/* Address-space reservations (Unity's PROT_NONE regions): virtual addresses
 * in the stack region with no memory behind them. Pages get heap memory,
 * 64 KiB at a time, only when committed (mprotect RW, MAP_FIXED); the
 * kernel then aliases those heap pages at the reserved address. */
enum { GRANULE=0x10000, RESERVE_MIN=0x100000 };
/* One commit: a run of granules backed by a single heap block. */
typedef struct Chunk { uint8_t *src, *dst; size_t len, live; Handle code; } Chunk;
typedef struct Reserve {
    uint8_t *base, *lo, *hi;          /* granules index from base; [lo,hi) still mapped */
    size_t len;
    VirtmemReservation *rv;
    Chunk **granules;                 /* backing chunk of each committed granule */
    int code;                         /* 1: ASLR region, commits are code-memory owner maps */
    struct Reserve *next;
} Reserve;
static Reserve *reserves;
static size_t committed_bytes, reserved_bytes;
/* Tails the caller believes it owns after the aligned trick: munmap of them is a no-op. */
typedef struct { uint8_t *lo, *hi; } Ghost;
static Ghost ghosts[128];
static void add_ghost(uint8_t *lo,uint8_t *hi) {
    for (size_t i=0;i<sizeof(ghosts)/sizeof(*ghosts);++i)
        if (!ghosts[i].lo) { ghosts[i]=(Ghost){lo,hi}; return; }
    diag_log("GHOST_TABLE_FULL lo=%p",lo);
}
static int eat_ghost(uint8_t *a,uint8_t *z) {
    for (size_t i=0;i<sizeof(ghosts)/sizeof(*ghosts);++i) {
        Ghost *g=ghosts+i;
        if (!g->lo || a<g->lo || z>g->hi) continue;
        if (z==g->hi) g->hi=a;
        else if (a==g->lo) g->lo=z;
        if (g->hi<=g->lo) *g=(Ghost){NULL,NULL};
        return 1;
    }
    return 0;
}
/* Is [a,a+n) free in the stack region: no kernel mapping and none of ours? */
static int va_free(uint8_t *a,size_t n) {
    for (Reserve *r=reserves;r;r=r->next)
        if (a<r->base+r->len && a+n>r->base) return 0;
    MemoryInfo info; u32 page;
    if (R_FAILED(svcQueryMemory(&info,&page,(u64)(uintptr_t)a))) return 0;
    return info.type==MemType_Unmapped && info.addr+info.size>=(u64)(uintptr_t)(a+n);
}
static unsigned code_chunks;
/* Unity asks for 2*S-4K to carve an S-aligned S block out of it, then
 * unmaps head and tail. Returning an S-aligned base directly costs S, not 2*S. */
static size_t aligned_wish(size_t n) {
    size_t s=(n+4096)/2;
    return n+4096==2*s && s>=0x200000 && !(s & (s-1)) ? s : 0;
}
static Reserve *reserve_at(const uint8_t *p) {
    for (Reserve *r=reserves;r;r=r->next)
        if (p>=r->lo && p<r->hi) return r;
    return NULL;
}
static Reserve *reserve_va(size_t n) {
    static int described;
    if (!described) {
        described=1;
        u64 addr=0,size=0;
        svcGetInfo(&addr,InfoType_StackRegionAddress,CUR_PROCESS_HANDLE,0);
        svcGetInfo(&size,InfoType_StackRegionSize,CUR_PROCESS_HANDLE,0);
        diag_log("VA_REGION stack=0x%lx size=0x%lx",(unsigned long)addr,(unsigned long)size);
    }
    size_t want=n, keep=aligned_wish(n);
    if (keep) n=keep;
    Reserve *r=calloc(1,sizeof(*r));
    size_t count=(n+GRANULE-1)/GRANULE;
    Chunk **granules=r ? calloc(count,sizeof(Chunk *)) : NULL;
    if (!granules) { free(r); return NULL; }
    VirtmemReservation *rv=NULL;
    uint8_t *va=NULL;
    int code=0;
    /* Stack region first (svcMapMemory, ~1.9 GiB, thread stacks share it).
     * Then the ASLR region (hundreds of GiB): commits there use
     * svcMapProcessCodeMemory + svcSetProcessMemoryPermission(RW), as for
     * the game libraries; unlike code-memory objects they have no count limit. */
    virtmemLock();
    if (keep) {
        u64 start=0,size=0;
        svcGetInfo(&start,InfoType_StackRegionAddress,CUR_PROCESS_HANDLE,0);
        svcGetInfo(&size,InfoType_StackRegionSize,CUR_PROCESS_HANDLE,0);
        /* Highest aligned slot first: libnx puts thread stacks anywhere, so scan all. */
        uintptr_t lo=((uintptr_t)start+keep-1) & ~(uintptr_t)(keep-1);
        for (uintptr_t a=((uintptr_t)(start+size)-keep) & ~(uintptr_t)(keep-1);a>=lo && a+keep<=start+size;a-=keep)
            if (va_free((uint8_t *)a,keep)) { va=(uint8_t *)a; break; }
    } else va=virtmemFindStack(n,0);
    if (!va && envIsSyscallHinted(0x77) && envIsSyscallHinted(0x78) && envIsSyscallHinted(0x73)) {
        uint8_t *window=virtmemFindCodeMemory(want,0x10000);
        if (window) {
            va=keep ? (uint8_t *)(((uintptr_t)window+keep-1) & ~(uintptr_t)(keep-1)) : window;
            code=1;
        }
    }
    if (va) rv=virtmemAddReservation(va,n);
    virtmemUnlock();
    if (!rv) { free(granules); free(r); return NULL; }
    *r=(Reserve){va,va,va+n,n,rv,granules,code,reserves};
    reserves=r;
    reserved_bytes+=n;
    if (keep) add_ghost(va+n,va+want);
    return r;
}
static size_t granule_len(const Reserve *r,size_t i) {
    size_t off=i*GRANULE;
    return r->len-off<GRANULE ? r->len-off : GRANULE;
}
/* force is kept for the callers; every granule unmaps on its own. */
static void release_granule(Reserve *r,size_t i,int force) {
    (void)force;
    Chunk *c=r->granules[i];
    if (!c) return;
    uint8_t *dst=r->base+i*GRANULE;
    size_t len=granule_len(r,i);
    r->granules[i]=NULL;
    if (r->code) {
        Handle proc=envGetOwnProcessHandle();
        Result rc=svcUnmapProcessCodeMemory(proc,(u64)(uintptr_t)dst,(u64)(uintptr_t)(c->src+(dst-c->dst)),len);
        if (R_FAILED(rc)) { diag_log("UNMAP_CODE_FAIL addr=%p rc=0x%x",dst,rc); return; }
        --code_chunks;
    } else if (R_FAILED(svcUnmapMemory(dst,c->src+(dst-c->dst),len))) { diag_log("UNMAP_GRANULE_FAIL addr=%p",dst); return; }
    committed_bytes-=len;
    c->live-=len;
    if (!c->live) { free(c->src); free(c); }
}
static int commit(Reserve *r,uint8_t *p,size_t n) {
    size_t first=(size_t)(p-r->base)/GRANULE, last=(size_t)(p+n-1-r->base)/GRANULE;
    for (size_t i=first;i<=last;) {
        if (r->granules[i]) { ++i; continue; }
        size_t j=i;
        while (j<=last && !r->granules[j]) ++j;
        uint8_t *dst=r->base+i*GRANULE;
        size_t len=0;
        for (size_t k=i;k<j;++k) len+=granule_len(r,k);
        Chunk *c=malloc(sizeof(*c));
        uint8_t *src=c ? memalign(4096,len) : NULL;
        if (!src) { free(c); diag_log("COMMIT_FAIL addr=%p len=0x%zx reason=heap committed=0x%zx",dst,len,committed_bytes); return -1; }
        memset(src,0,len);
        Handle h=INVALID_HANDLE;
        Result rc;
        if (r->code) {
            Handle proc=envGetOwnProcessHandle();
            armDCacheFlush(src,len);
            rc=svcMapProcessCodeMemory(proc,(u64)(uintptr_t)dst,(u64)(uintptr_t)src,len);
            if (R_SUCCEEDED(rc)) {
                rc=svcSetProcessMemoryPermission(proc,(u64)(uintptr_t)dst,len,Perm_Rw);
                if (R_FAILED(rc)) svcUnmapProcessCodeMemory(proc,(u64)(uintptr_t)dst,(u64)(uintptr_t)src,len);
            }
        } else rc=svcMapMemory(dst,src,len);
        if (R_FAILED(rc)) { free(src); free(c); diag_log("COMMIT_FAIL addr=%p len=0x%zx rc=0x%x code=%d chunks=%u",dst,len,rc,r->code,code_chunks); return -1; }
        if (r->code) code_chunks+=(unsigned)(j-i);
        *c=(Chunk){src,dst,len,len,h};
        for (size_t k=i;k<j;++k) r->granules[k]=c;
        committed_bytes+=len;
        i=j;
    }
    return 0;
}
static void zero_committed(Reserve *r,uint8_t *p,size_t n) {
    uint8_t *end=p+n;
    while (p<end) {
        size_t i=(size_t)(p-r->base)/GRANULE;
        uint8_t *stop=r->base+(i+1)*GRANULE;
        if (stop>end) stop=end;
        if (r->granules[i]) memset(p,0,(size_t)(stop-p));
        p=stop;
    }
}
/* Unmap [a,z) from reservation r; shrinks the address range at its ends. */
static size_t unmap_reserved(Reserve **link,uint8_t *a,uint8_t *z) {
    Reserve *r=*link;
    uint8_t *cut_s=a>r->lo ? a : r->lo, *cut_e=z<r->hi ? z : r->hi;
    if (cut_s>=cut_e) return 0;
    size_t first=(size_t)(cut_s-r->base+GRANULE-1)/GRANULE, end=(size_t)(cut_e-r->base)/GRANULE;
    if (cut_e==r->base+r->len) end=(r->len+GRANULE-1)/GRANULE;
    for (size_t i=first;i<end;++i) release_granule(r,i,0);
    if (cut_s==r->lo) r->lo=cut_e;
    else if (cut_e==r->hi) r->hi=cut_s;
    if (r->lo>=r->hi) {
        for (size_t i=0;i<(r->len+GRANULE-1)/GRANULE;++i) release_granule(r,i,1);
        virtmemLock(); if (r->rv) virtmemRemoveReservation(r->rv); virtmemUnlock();
        reserved_bytes-=r->len;
        *link=r->next; free(r->granules); free(r);
    } else if (cut_s==r->lo || cut_e==r->hi || r->lo==cut_e || r->hi==cut_s) {
        /* Give the trimmed addresses back to the allocator of address space. */
        /* Keep whole granules reserved: a committed granule may straddle lo or hi. */
        uint8_t *keep_lo=r->base+(size_t)(r->lo-r->base)/GRANULE*GRANULE;
        uint8_t *keep_hi=r->base+((size_t)(r->hi-r->base)+GRANULE-1)/GRANULE*GRANULE;
        if (keep_hi>r->base+r->len) keep_hi=r->base+r->len;
        virtmemLock();
        if (r->rv) virtmemRemoveReservation(r->rv);
        r->rv=virtmemAddReservation(keep_lo,(size_t)(keep_hi-keep_lo));
        virtmemUnlock();
        if (!r->rv) diag_log("VA_REKEEP_FAIL lo=%p hi=%p",keep_lo,keep_hi);
    }
    return (size_t)(cut_e-cut_s);
}
#endif
static int add_range(uint8_t *p,size_t n,Block *b) {
    Range *r=malloc(sizeof(*r));
    if (!r) return -1;
    *r=(Range){p,n,b,ranges};
    ranges=r;
    return 0;
}
static int fill_from_file(uint8_t *p,size_t len,int fd,int64_t off) {
    size_t used=0;
    while (used<len) {
        if (used>(uint64_t)(INT64_MAX-off)) { errno=75; return -1; }
        ssize_t got=guest_read_at(fd,p+used,len-used,off+(int64_t)used);
        if (got<0) { if (errno==EINTR) continue; return -1; }
        if (!got) break;
        used+=(size_t)got;
    }
    return 0;
}

static void *fail_map(void *hint,size_t len,int prot,int flags,int err,const char *why) {
    diag_log("MMAP_FAIL hint=%p len=0x%zx prot=%d flags=0x%x reason=%s mapped=0x%zx",hint,len,prot,flags,why,block_bytes);
    errno=err;
    return (void *)-1;
}
void *portMmap(void *hint,size_t len,int prot,int flags,int fd,int64_t off) {
    size_t n=pages(len);
    const int known=L_MAP_SHARED|L_MAP_PRIVATE|L_MAP_FIXED|L_MAP_ANON|L_MAP_NORESERVE|L_MAP_POPULATE|L_MAP_STACK|L_MAP_FIXED_NOREPLACE|L_MAP_GROWSDOWN|L_MAP_DENYWRITE|L_MAP_EXECUTABLE|L_MAP_LOCKED|L_MAP_NONBLOCK;
    if (!n || off<0 || (off & 4095)) return fail_map(hint,len,prot,flags,L_EINVAL,"length_or_offset");
    if ((flags & ~known) || !(flags & (L_MAP_SHARED|L_MAP_PRIVATE)) || (prot & ~7))
        return fail_map(hint,len,prot,flags,L_EINVAL,"flags");
    if (prot & L_PROT_EXEC) return fail_map(hint,len,prot,flags,L_EACCES,"exec");
    int anon=flags & L_MAP_ANON;
    pthread_mutex_lock(&lock);
    int log_it=should_log();
    uint8_t *p=hint;
#ifdef __SWITCH__
    Reserve *in_reserve=(flags & (L_MAP_FIXED|L_MAP_FIXED_NOREPLACE)) && aligned(p) ? reserve_at(p) : NULL;
    if (in_reserve && p+n<=in_reserve->hi) {
        int ok=!(flags & L_MAP_FIXED_NOREPLACE) && anon;
        if (ok) {
            if (prot) ok=!commit(in_reserve,p,n);
            if (ok) zero_committed(in_reserve,p,n);
        }
        pthread_mutex_unlock(&lock);
        if (!ok) return fail_map(hint,len,prot,flags,(flags & L_MAP_FIXED_NOREPLACE) ? L_EEXIST : L_ENOMEM,"fixed_reserved");
        if (log_it) diag_log("MMAP_FIXED_RESERVED addr=%p len=0x%zx prot=%d committed=0x%zx",p,n,prot,committed_bytes);
        return p;
    }
    if (anon && !prot && n>=RESERVE_MIN && !(flags & (L_MAP_FIXED|L_MAP_FIXED_NOREPLACE))) {
        Reserve *r=reserve_va(n);
        if (r) {
            pthread_mutex_unlock(&lock);
            if (log_it || r->code) diag_log("MMAP_RESERVE addr=%p len=0x%zx kept=0x%zx region=%s reserved=0x%zx",r->base,n,r->len,r->code ? "aslr" : "stack",reserved_bytes);
            return r->base;
        }
        size_t keep=aligned_wish(n);
        if (keep) {
            /* Heap-backed, but only the S-aligned S the caller keeps. */
            Block *b=new_block_aligned(keep,keep);
            if (b && !add_range(b->base,keep,b)) {
                add_ghost(b->base+keep,b->base+n);
                pthread_mutex_unlock(&lock);
                diag_log("MMAP_RESERVE_HEAP addr=%p len=0x%zx kept=0x%zx heap_total=0x%zx",b->base,n,keep,block_bytes);
                return b->base;
            }
            if (b) drop_block(b);
        }
        diag_log("MMAP_RESERVE_FALLBACK len=0x%zx reserved=0x%zx",n,reserved_bytes);
    }
#endif
    if (flags & (L_MAP_FIXED|L_MAP_FIXED_NOREPLACE)) {
        /* Only ranges this layer already owns can be re-mapped in place. */
        int inside=aligned(p) && covered(p,n);
        if (flags & L_MAP_FIXED_NOREPLACE) {
            pthread_mutex_unlock(&lock);
            return fail_map(hint,len,prot,flags,inside ? L_EEXIST : L_ENOMEM,"fixed_noreplace");
        }
        if (!inside) { pthread_mutex_unlock(&lock); return fail_map(hint,len,prot,flags,L_ENOMEM,"fixed_outside"); }
        int ok=!set_protection(p,n,L_PROT_READ|L_PROT_WRITE);
        if (ok) { memset(p,0,n); if (!anon) ok=!fill_from_file(p,len,fd,off); }
        if (ok && prot!=(L_PROT_READ|L_PROT_WRITE)) ok=!set_protection(p,n,prot);
        pthread_mutex_unlock(&lock);
        if (!ok) return fail_map(hint,len,prot,flags,errno ? errno : L_EACCES,"fixed_refill");
        if (log_it) diag_log("MMAP_FIXED addr=%p len=0x%zx prot=%d",p,n,prot);
        return p;
    }
    Block *b=new_block(n);
    if (!b) { pthread_mutex_unlock(&lock); return fail_map(hint,len,prot,flags,L_ENOMEM,"heap_exhausted"); }
    int ok=anon || !fill_from_file(b->base,len,fd,off);
    if (ok && prot!=(L_PROT_READ|L_PROT_WRITE)) ok=!set_protection(b->base,n,prot);
    if (ok) ok=!add_range(b->base,n,b);
    if (!ok) { drop_block(b); pthread_mutex_unlock(&lock); return fail_map(hint,len,prot,flags,L_ENOMEM,"setup"); }
    p=b->base;
    pthread_mutex_unlock(&lock);
    if (log_it) diag_log("MMAP addr=%p len=0x%zx prot=%d flags=0x%x fd=%d total=0x%zx",p,n,prot,flags,anon ? -1 : fd,block_bytes);
    return p;
}

int portMunmap(void *addr,size_t len) {
    size_t n=pages(len);
    uint8_t *a=addr, *z=a+n;
    if (!n || !aligned(addr)) { diag_log("MUNMAP_FAIL addr=%p len=0x%zx reason=args",addr,len); errno=L_EINVAL; return -1; }
    pthread_mutex_lock(&lock);
    int log_it=should_log();
    size_t released=0;
#ifdef __SWITCH__
    if (eat_ghost(a,z)) {
        /* Tail of an aligned reservation that was never really taken. */
        pthread_mutex_unlock(&lock);
        if (log_it) diag_log("MUNMAP_GHOST addr=%p len=0x%zx",addr,n);
        return 0;
    }
    for (Reserve **rl=&reserves;*rl;) {
        Reserve *r=*rl;
        released+=unmap_reserved(rl,a,z);
        if (*rl==r) rl=&r->next;
    }
#endif
    Range **link=&ranges;
    while (*link) {
        Range *r=*link;
        uint8_t *s=r->p, *e=r->p+r->len;
        if (e<=a || s>=z) { link=&r->next; continue; }
        uint8_t *cut_s=s>a ? s : a, *cut_e=e<z ? e : z;
        size_t cut=(size_t)(cut_e-cut_s);
        Block *b=r->block;
        b->live-=cut; released+=cut;
        if (s<cut_s && cut_e<e) {          /* hole in the middle: keep both sides */
            Range *tail=malloc(sizeof(*tail));
            if (!tail) { b->live+=cut; released-=cut; link=&r->next; continue; }
            *tail=(Range){cut_e,(size_t)(e-cut_e),b,r->next};
            r->len=(size_t)(cut_s-s);
            r->next=tail;
            link=&tail->next;
        } else if (s<cut_s) { r->len=(size_t)(cut_s-s); link=&r->next; }
        else if (cut_e<e) { r->p=cut_e; r->len=(size_t)(e-cut_e); link=&r->next; }
        else { *link=r->next; free(r); }
        if (!b->live) drop_block(b);
    }
    pthread_mutex_unlock(&lock);
    if (log_it) diag_log("MUNMAP addr=%p len=0x%zx released=0x%zx total=0x%zx",addr,n,released,block_bytes);
    return 0; /* Linux accepts ranges that are not mapped */
}

int portProtect(void *p,size_t len,int prot) {
    size_t n=pages(len);
    if (!n || !aligned(p) || (prot & ~7)) { diag_log("MPROTECT_FAIL addr=%p len=0x%zx prot=%d reason=args",p,len,prot); errno=L_EINVAL; return -1; }
    if (prot & L_PROT_EXEC) { diag_log("MPROTECT_FAIL addr=%p len=0x%zx prot=%d reason=exec",p,len,prot); errno=L_EACCES; return -1; }
    pthread_mutex_lock(&lock);
    int log_it=should_log();
    int rc=-1;
#ifdef __SWITCH__
    Reserve *r=reserve_at(p);
    if (r && (uint8_t *)p+n<=r->hi) {
        /* Committed pages stay read-write: protection is only a guard. */
        rc=prot ? commit(r,p,n) : 0;
        if (rc) errno=L_ENOMEM;
        pthread_mutex_unlock(&lock);
        if (rc) diag_log("MPROTECT_FAIL addr=%p len=0x%zx prot=%d reason=commit",p,n,prot);
        else if (log_it) diag_log("MPROTECT_RESERVED addr=%p len=0x%zx prot=%d committed=0x%zx",p,n,prot,committed_bytes);
        return rc;
    }
#endif
    if (covered(p,n)) rc=set_protection(p,n,prot);
    else errno=L_ENOMEM;
    pthread_mutex_unlock(&lock);
    if (rc) diag_log("MPROTECT_FAIL addr=%p len=0x%zx prot=%d reason=%s",p,n,prot,errno==L_ENOMEM ? "unmapped" : "kernel");
    else if (log_it) diag_log("MPROTECT addr=%p len=0x%zx prot=%d",p,n,prot);
    return rc;
}

#ifdef __SWITCH__
/* Zero [p,p+n) whatever the current permission of each part. */
static int zero_range(uint8_t *p,size_t n) {
    uint8_t *end=p+n;
    while (p<end) {
        MemoryInfo info; u32 page;
        if (R_FAILED(svcQueryMemory(&info,&page,(u64)(uintptr_t)p))) return -1;
        uint8_t *stop=(uint8_t *)(uintptr_t)(info.addr+info.size);
        if (stop>end) stop=end;
        size_t span=(size_t)(stop-p);
        if ((info.perm & Perm_Rw)==Perm_Rw) memset(p,0,span);
        else {
            if (R_FAILED(svcSetMemoryPermission(p,span,Perm_Rw))) return -1;
            memset(p,0,span);
            if (R_FAILED(svcSetMemoryPermission(p,span,info.perm & Perm_Rw))) return -1;
        }
        p=stop;
    }
    return 0;
}
#endif
int portAdvise(void *p,size_t len,int advice) {
    size_t n=pages(len);
    if (!aligned(p) || !n) { diag_log("MADVISE_FAIL addr=%p len=0x%zx advice=%d reason=args",p,len,advice); errno=L_EINVAL; return -1; }
    /* 0-3 normal/random/sequential/willneed, 4 dontneed, 8 free, 9 remove,
     * 10-19 fork/merge/hugepage/dump hints, 20+ cold/pageout/populate. */
    if (advice<0 || advice>23) { diag_log("MADVISE_FAIL addr=%p advice=%d reason=unknown",p,advice); errno=L_EINVAL; return -1; }
    pthread_mutex_lock(&lock);
    int log_it=should_log();
    int rc=0;
#ifdef __SWITCH__
    Reserve *r=reserve_at(p);
    if (r && (uint8_t *)p+n<=r->hi) {
        if (advice==4 || advice==9) zero_committed(r,p,n);
        pthread_mutex_unlock(&lock);
        if (log_it) diag_log("MADVISE_RESERVED addr=%p len=0x%zx advice=%d",p,n,advice);
        return 0;
    }
#endif
    if (!covered(p,n)) { rc=-1; errno=L_ENOMEM; }
    else if (advice==4 || advice==9) {
        /* Private anonymous pages read back as zero after DONTNEED. */
#ifdef __SWITCH__
        if (zero_range(p,n)) { rc=-1; errno=L_EINVAL; }
#else
        rc=madvise(p,n,MADV_DONTNEED);
#endif
    }
    pthread_mutex_unlock(&lock);
    if (rc) diag_log("MADVISE_FAIL addr=%p len=0x%zx advice=%d reason=%s",p,n,advice,errno==L_ENOMEM ? "unmapped" : "kernel");
    else if (log_it) diag_log("MADVISE addr=%p len=0x%zx advice=%d",p,n,advice);
    return rc;
}

size_t portMappedBytes(void) {
    pthread_mutex_lock(&lock);
    size_t n=block_bytes;
#ifdef __SWITCH__
    n+=committed_bytes;
#endif
    pthread_mutex_unlock(&lock);
    return n;
}
void portMemoryRelease(void) {
    pthread_mutex_lock(&lock);
    while (ranges) {
        Range *r=ranges;
        ranges=r->next;
        Block *b=r->block;
        b->live-=r->len;
        free(r);
        if (!b->live) drop_block(b);
    }
    pthread_mutex_unlock(&lock);
#ifdef __SWITCH__
    while (reserves) {
        Reserve **link=&reserves;
        unmap_reserved(link,reserves->lo,reserves->hi);
    }
#endif
    (void)mapped_bytes;
}
