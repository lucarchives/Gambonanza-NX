#include "unity_text.h"
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
static uint64_t word64(const uint8_t *p) { uint64_t n; memcpy(&n,p,8); return n; }
static uint32_t word32(const uint8_t *p) { uint32_t n; memcpy(&n,p,4); return n; }
static uint16_t word16(const uint8_t *p) { uint16_t n; memcpy(&n,p,2); return n; }

static struct {
    const uint8_t *text;
    size_t entry_offset;
    unsigned references;
#ifdef __SWITCH__
    Jit mapping;
    int allocated;
#else
    uint8_t *copy;
#endif
} unity;

void release_unity_text(void) {
#ifdef __SWITCH__
    if (unity.allocated) jitClose(&unity.mapping);
#else
    free(unity.copy);
#endif
    memset(&unity,0,sizeof(unity));
}

void *unity_open(const char *path,int flags) {
    if (!unity.text || !path || (flags!=1 && flags!=2) || unity.references==UINT_MAX) return NULL;
    if (strcmp(path,"libunity.so") && strcmp(path,"/local/arm64-v8a/libunity.so")) return NULL;
    ++unity.references;
    return &unity;
}
int unity_handle(void *h) { return h==&unity && unity.references!=0; }
int unity_close(void *h) {
    if (!unity_handle(h)) return -1;
    --unity.references;
    return 0;
}
const void *unity_inspect_export(void *h,const char *name) {
    if (!unity_handle(h) || !name || strcmp(name,"JNI_OnLoad")) return NULL;
    return unity.text+unity.entry_offset;
}

int test_unity_handle(FILE *log) {
    void *first=unity_open("/local/arm64-v8a/libunity.so",1);
    void *second=unity_open("libunity.so",2);
    int ok=first && second==first && !unity_inspect_export(first,"missing_export");
    if (second && unity_close(second)) ok=0;
    ok=ok && unity_inspect_export(first,"JNI_OnLoad")!=NULL;
    if (!first || unity_close(first) || unity_inspect_export(first,"JNI_OnLoad")) ok=0;
    fprintf(log,"UNITY_HANDLE_RESULT path_alias_symbol_close=%d\n",ok);
    return ok ? 0 : 28;
}

static int find_onload(const uint8_t *f,size_t size,uint64_t *entry,size_t *width) {
    uint64_t table=word64(f+40);
    unsigned stride=word16(f+58), count=word16(f+60);
    if (stride<64 || table>size || count>(size-table)/stride) return 0;
    for (unsigned i=0;i<count;++i) {
        const uint8_t *sh=f+table+i*stride;
        if (word32(sh+4)!=11) continue;
        uint64_t off=word64(sh+24), len=word64(sh+32);
        unsigned link=word32(sh+40);
        if (word64(sh+56)!=24 || len%24 || off>size || len>size-off || link>=count) return 0;
        const uint8_t *str=f+table+link*stride;
        uint64_t strings=word64(str+24), bytes=word64(str+32);
        if (word32(str+4)!=3 || strings>size || bytes>size-strings) return 0;
        for (size_t j=0;j<len;j+=24) {
            const uint8_t *sym=f+off+j;
            unsigned n=word32(sym);
            if (sym[4]!=0x12 || !word16(sym+6) || n>bytes || sizeof("JNI_OnLoad")>bytes-n) continue;
            if (!memcmp(f+strings+n,"JNI_OnLoad",sizeof("JNI_OnLoad"))) {
                *entry=word64(sym+8); *width=word64(sym+16); return *width>0;
            }
        }
    }
    return 0;
}

/* Called only for libunity.so in the SHA-256 pinned APK. Verify the pinned
 * JNI entry lies in a read/execute file segment before testing its mapping. */
int check_unity_text(FILE *log,const uint8_t *file,size_t size) {
    uint64_t entry=0; size_t width=0;
    if (size<64 || word16(file+54)!=56) return 22;
    if (!find_onload(file,size,&entry,&width)) return 22;
    uint64_t table=word64(file+32);
    unsigned count=word16(file+56);
    if (table>size || count>(size-table)/56) return 22;
    for (unsigned i=0;i<count;++i) {
        const uint8_t *ph=file+table+56*i;
        uint64_t offset=word64(ph+8), va=word64(ph+16), len=word64(ph+32);
        if (word32(ph)!=1 || word32(ph+4)!=5 || entry<va || entry-va>=len) continue;
        if (offset>size || len>size-offset || len!=word64(ph+40) || len-(entry-va)<width) return 22;
        fprintf(log,"UNITY_TEXT_VERIFIED bytes=%llu JNI_OnLoad_va=0x%llx\n",
                (unsigned long long)len,(unsigned long long)entry);
        fflush(log);
#ifdef __SWITCH__
        /* Keep the original intra-page offset. This test never invokes JNI
         * from a text-only mapping or publishes this alias as a linked DSO. */
        size_t prefix=va & 4095;
        size_t span=(prefix+len+4095)&~(size_t)4095;
        Jit *jit=&unity.mapping;
        Result rc=jitCreate(jit,span);
        if (R_FAILED(rc)) { fprintf(log,"UNITY_TEXT_CREATE_ERROR rc=%x\n",rc); return 23; }
        unity.allocated=1;
        rc=jitTransitionToWritable(jit);
        int verified=0;
        if (R_SUCCEEDED(rc)) {
            memcpy((uint8_t*)jitGetRwAddr(jit)+prefix,file+offset,len);
            rc=jitTransitionToExecutable(jit);
            if (R_SUCCEEDED(rc)) {
                const uint8_t *rx=(const uint8_t*)jitGetRxAddr(jit)+prefix;
                verified=!memcmp(rx,file+offset,len);
                if (verified) unity.text=rx;
            }
        }
        fprintf(log,"UNITY_TEXT_RX_RESULT bytes=%llu rc=%x passed=%d\n",(unsigned long long)len,rc,verified);
        fflush(log);
        if (!verified) { release_unity_text(); return 23; }
#else
        fputs("UNITY_TEXT_RX_PENDING_SWITCH\n",log);
        unity.copy=malloc(len);
        if (!unity.copy) return 23;
        memcpy(unity.copy,file+offset,len);
        unity.text=unity.copy;
#endif
        unity.entry_offset=entry-va;
        return test_unity_handle(log);
    }
    return 22;
}
