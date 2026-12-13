#include "diag.h"
#include "apk_assets.h"
#include "stage.h"
#include "guest_dl.h"
#include "platform.h"
#include "offline_lock.h"
#include "guest_sync.h"
#include "guest_services.h"
#include "guest_files.h"
#include "guest_utf.h"
#include "unity_text.h"
#include "unity_runtime.h"
#include "group.h"
#include "port_memory.h"
#include "relocate.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unzip.h>

/* Keep only libmain's small ELF headers for the post-link JNI probe. */
static struct {
    uint8_t *elf,*image;
    size_t length,span;
    uint64_t low;
} loader;

enum { image_limit = 192 * 1024 * 1024 };
static uint16_t u16(const unsigned char *p) {
    return p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t u32(const unsigned char *p) {
    return u16(p) | ((uint32_t)u16(p+2) << 16);
}
static uint64_t u64(const unsigned char *p) {
    return u32(p) | ((uint64_t)u32(p+4) << 32);
}

/* Builds a private data-only image. No guest calls or executable pages. */
static int stage_elf(FILE *log, const char *name, const unsigned char *file, size_t length) {
    if (length < 64 || memcmp(file, "\177ELF\2\1", 6) ||
        u16(file+16) != 3 || u16(file+18) != 183) return 1;
    uint64_t table = u64(file+32);
    unsigned stride = u16(file+54), count = u16(file+56);
    if (stride < 56 || table > length || count > (length-table)/stride) return 2;
    uint64_t low = UINT64_MAX, high = 0;
    unsigned loads = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned char *ph = file+table+i*stride;
        if (u32(ph) != 1) continue;
        uint64_t pos = u64(ph+8), va = u64(ph+16);
        uint64_t disk = u64(ph+32), mem = u64(ph+40);
        if (disk > mem || pos > length || disk > length-pos || mem > UINT64_MAX-va) return 3;
        if (va < low) low = va;
        if (va+mem > high) high = va+mem;
        ++loads;
    }
    if (!loads || high <= low || high-low > image_limit) return 4;
    unsigned char *image = calloc(1, (size_t)(high-low));
    if (!image) return 5;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned char *ph = file+table+i*stride;
        if (u32(ph) == 1) {
            unsigned char *dst = image+(u64(ph+16)-low);
            size_t disk = (size_t)u64(ph+32);
            memcpy(dst,file+u64(ph+8),disk);
            if (memcmp(dst,file+u64(ph+8),disk)) { free(image); return 6; }
        }
    }
    fprintf(log,"PT_LOAD_STAGED segments=%u span=%llu\n",loads,(unsigned long long)(high-low));
    if (!strcmp(name,"lib/arm64-v8a/libunity.so")) {
        int rc=check_unity_text(log,file,length);
        if (rc) { free(image); return rc; }
    }
    int link_result = prepare_module(log,name,file,length,image,(size_t)(high-low),low);
    if (!link_result) link_result = retain_image(name,image,(size_t)(high-low),low);
    if (link_result) free(image);
    else if (!strcmp(name,"lib/arm64-v8a/libmain.so")) {
        loader.elf=malloc(length);
        if (!loader.elf) return 7;
        memcpy(loader.elf,file,length);
        loader.length=length; loader.image=image; loader.span=high-low; loader.low=low;
    }
    return link_result;
}

static int read_entry(FILE *log, unzFile zip, const char *name) {
    unz_file_info64 info;
    int err = unzLocateFile(zip,name,1);
    if (err == UNZ_OK) err = unzGetCurrentFileInfo64(zip,&info,NULL,0,NULL,0,NULL,0);
    if (err != UNZ_OK) { fprintf(log,"ENTRY_ERROR %s %d\n",name,err); return 1; }
    if (!info.uncompressed_size || info.uncompressed_size > image_limit) {
        fprintf(log,"ENTRY_SIZE_INVALID %s\n",name); return 1;
    }
    size_t size = (size_t)info.uncompressed_size;
    unsigned char *data = malloc(size);
    if (!data) { fprintf(log,"OUT_OF_MEMORY %s %zu\n",name,size); return 1; }
    err = unzOpenCurrentFile(zip);
    if (err == UNZ_OK) {
        size_t used = 0;
        while (used < size) {
            int n = unzReadCurrentFile(zip,data+used,(unsigned)(size-used));
            if (n <= 0) { err = n ? n : UNZ_BADZIPFILE; break; }
            used += (size_t)n;
        }
        int close_err = unzCloseCurrentFile(zip);
        if (err == UNZ_OK) err = close_err;
    }
    if (err) fprintf(log,"DECOMPRESS_ERROR %s %d\n",name,err);
    else {
        fprintf(log,"ENTRY_CRC_OK %s bytes=%zu\n",name,size);
        diag_mark(log,strrchr(name,'/') ? strrchr(name,'/')+1 : name);
        err = stage_elf(log,name,data,size);
        if (err) fprintf(log,"FORMAT_ERROR %s code=%d\n",name,err);
    }
    free(data);
    fflush(log);
    return err;
}

/* Set by main() when apk.verified matched: the APK and its extracted
 * assets were already checked on an earlier launch. */
int stage_quick_start;

int stage_game(FILE *log, const char *path) {
    static const char *const files[] = {
        "lib/arm64-v8a/libmain.so", "lib/arm64-v8a/libunity.so",
        "lib/arm64-v8a/libil2cpp.so", "lib/arm64-v8a/lib_burst_generated.so",
        "lib/arm64-v8a/libc++_shared.so", "lib/arm64-v8a/libswappywrapper.so"
    };
    unzFile zip = unzOpen64(path);
    if (!zip) { fputs("ZIP_OPEN_FAILED\n",log); return 3; }
    if (!stage_quick_start) report_dependencies(log);
    /* verify_apk_assets inflates global-metadata.dat (12.5 MB) only to
     * check it: ~2 s on the console, skipped once the APK is verified. */
    int err = mount_apk_assets(path) || (!stage_quick_start && verify_apk_assets(log));
    diag_mark(log,"assets_ready");
    for (size_t i = 0; !err && i < sizeof(files)/sizeof(files[0]); ++i)
        err = read_entry(log,zip,files[i]);
    unzClose(zip);
    if (!err) err = bind_group(log,path);
    if (!err) {
        int platform_result=check_platform(log,path);
        fflush(log);
        int dl_rc=verify_guest_dl(log);
        int sync_rc=guest_sync_test(log);
        int service_rc=guestServiceTest(log);
        int file_rc=guest_file_test(log,path);
        int utf_rc=guTest(log);
        int rw_result=verify_rwlock(log);
        int tls_result=platform_thread_test(log);
        err=prepare_bound_unity(log);
        if (!err) err=run_native_loader(log,loader.elf,loader.length,loader.image,loader.span,loader.low);
        if (!err) err=tls_result ? tls_result : platform_result;
        if (!err) err=rw_result;
        if (!err) err=sync_rc ? sync_rc : service_rc;
        if (!err) err=file_rc;
        if (!err) err=utf_rc;
        if (!err) err=dl_rc;
    }
    free(loader.elf); memset(&loader,0,sizeof(loader));
    release_unity_text();
    if (!unity_runtime_started()) { portMemoryRelease(); release_group(); }
    if (err) { fprintf(log,"GROUP_ERROR %d\n",err); return 3; }
#ifdef __SWITCH__
    fputs("STAGING_COMPLETE\n",log);
#else
    fputs("STAGING_COMPLETE\nUNITYPLAYER_LIFECYCLE_PENDING\n",log);
#endif
    return 0;
}
