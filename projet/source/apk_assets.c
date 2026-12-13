#include "apk_assets.h"
#include "port_memory.h"
#include <unzip.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#ifdef __SWITCH__
#include <switch.h>
#include <pthread.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#endif

static char archive_path[PATH_MAX];
typedef struct AAssetManager { char token; } AAssetManager;
static AAssetManager manager;
typedef struct AAsset {
    unsigned char *data;
    int64_t length, position, file_offset;
} Asset;

int mount_apk_assets(const char *path) {
    if (!path || strlen(path)>=sizeof archive_path) return -1;
    strcpy(archive_path,path);
    return 0;
}
void *apk_asset_manager(void) { return archive_path[0] ? &manager : NULL; }
int apk_is_path(const char *path) {
    if (!path || !archive_path[0]) return 0;
    if (!strcmp(path,archive_path)) return 1;
    /* The same file named without the device ("/switch/..."). */
    const char *colon=strstr(archive_path,":/");
    return colon && !strcmp(path,colon+1);
}
#ifdef __SWITCH__
/* Keep the original open file description for the lifetime of each asset fd.
 * Coordinate positioned access with normal reads and seeks on that handle. */
typedef struct { int source; Mutex lock; } ArchiveFd;
static int device_id=-1;
static pthread_once_t device_once=PTHREAD_ONCE_INIT;
static ssize_t archive_read(struct _reent *r,void *handle,char *buf,size_t n) {
    ArchiveFd *a=handle;
    mutexLock(&a->lock);
    ssize_t got=read(a->source,buf,n);
    if (got<0) r->_errno=errno;
    mutexUnlock(&a->lock);
    return got;
}
static off_t archive_seek(struct _reent *r,void *handle,off_t offset,int origin) {
    ArchiveFd *a=handle;
    mutexLock(&a->lock);
    off_t pos=lseek(a->source,offset,origin);
    if (pos<0) r->_errno=errno;
    mutexUnlock(&a->lock);
    return pos;
}
static int archive_stat(struct _reent *r,void *handle,struct stat *st) {
    int rc=fstat(((ArchiveFd *)handle)->source,st);
    if (rc<0) r->_errno=errno;
    return rc;
}
static int archive_close(struct _reent *r,void *handle) {
    int rc=close(((ArchiveFd *)handle)->source);
    if (rc<0) r->_errno=errno;
    return rc;
}
static const devoptab_t archive_device={
    .name="gamboapk",.structSize=sizeof(ArchiveFd),.read_r=archive_read,
    .seek_r=archive_seek,.fstat_r=archive_stat,.close_r=archive_close
};
static void register_device(void) { device_id=AddDevice(&archive_device); }
#endif
int apk_open_fd(void) {
    int source=open(archive_path,O_RDONLY);
#ifdef __SWITCH__
    if (source<0) return -1;
    pthread_once(&device_once,register_device);
    int fd=device_id<0 ? -1 : __alloc_handle(device_id);
    if (fd<0) { close(source); errno=EMFILE; return -1; }
    ArchiveFd *a=__get_handle(fd)->fileStruct;
    *a=(ArchiveFd){.source=source};
    return fd;
#else
    return source;
#endif
}
ssize_t guest_read_at(int fd,void *buf,size_t n,off_t offset) {
#ifdef __SWITCH__
    __handle *handle=__get_handle(fd);
    if (!handle) { errno=EBADF; return -1; }
    if (device_id<0 || handle->device!=(unsigned)device_id) {
        /* Ordinary SD-card file (mmap of global-metadata.dat...): pread by
         * seeking, reading and restoring the position. */
        static Mutex plain_lock;
        mutexLock(&plain_lock);
        off_t original=lseek(fd,0,SEEK_CUR);
        ssize_t got=-1;
        if (original>=0 && lseek(fd,offset,SEEK_SET)>=0) {
            got=0;
            while ((size_t)got<n) {
                ssize_t r=read(fd,(char *)buf+got,n-(size_t)got);
                if (r<0) { got=-1; break; }
                if (!r) break;
                got+=r;
            }
            int e=errno;
            lseek(fd,original,SEEK_SET);
            errno=e;
        }
        mutexUnlock(&plain_lock);
        return got;
    }
    ArchiveFd *a=handle->fileStruct;
    mutexLock(&a->lock);
    off_t original=lseek(a->source,0,SEEK_CUR);
    ssize_t got=-1;
    if (original>=0 && lseek(a->source,offset,SEEK_SET)>=0) {
        got=read(a->source,buf,n);
        int read_error=errno;
        if (lseek(a->source,original,SEEK_SET)<0) got=-1;
        else if (got<0) errno=read_error;
    }
    mutexUnlock(&a->lock);
    return got;
#else
    return pread(fd,buf,n,offset);
#endif
}
static AAssetManager *from_java(void *env,void *object) {
    (void)env;
    return object==&manager ? apk_asset_manager() : NULL;
}
static Asset *asset_open(AAssetManager *owner,const char *name,int mode) {
    if (owner!=&manager || !archive_path[0] || !name || !*name || mode<0 || mode>3) return NULL;
    char entry[PATH_MAX];
    if (snprintf(entry,sizeof entry,"assets/%s",name)>=(int)sizeof entry) return NULL;
    unzFile zip=unzOpen64(archive_path);
    if (!zip) return NULL;
    Asset *asset=NULL;
    unz_file_info64 info;
    if (unzLocateFile(zip,entry,1)!=UNZ_OK ||
        unzGetCurrentFileInfo64(zip,&info,NULL,0,NULL,0,NULL,0)!=UNZ_OK ||
        info.uncompressed_size>INT_MAX || unzOpenCurrentFile(zip)!=UNZ_OK) goto done;
    asset=calloc(1,sizeof *asset);
    if (asset) {
        asset->length=(int64_t)info.uncompressed_size;
        asset->file_offset=info.compression_method==0 ? (int64_t)unzGetCurrentFileZStreamPos64(zip) : -1;
        asset->data=malloc(asset->length ? (size_t)asset->length : 1);
    }
    int64_t read_bytes=0;
    while (asset && asset->data && read_bytes<asset->length) {
        int n=unzReadCurrentFile(zip,asset->data+read_bytes,(unsigned)(asset->length-read_bytes));
        if (n<=0) break;
        read_bytes+=n;
    }
    int crc=unzCloseCurrentFile(zip);
    if (asset && (!asset->data || read_bytes!=asset->length || crc!=UNZ_OK)) {
        free(asset->data); free(asset); asset=NULL;
    }
done:
    unzClose(zip);
    return asset;
}
static int asset_read(Asset *asset,void *out,size_t count) {
    size_t available=(size_t)(asset->length-asset->position);
    if (count>available) count=available;
    if (count) memcpy(out,asset->data+asset->position,count);
    asset->position+=(int64_t)count;
    return (int)count;
}
static int64_t asset_seek(Asset *asset,int64_t offset,int origin) {
    int64_t base;
    switch (origin) {
        case SEEK_SET: base=0; break;
        case SEEK_CUR: base=asset->position; break;
        case SEEK_END: base=asset->length; break;
        default: return -1;
    }
    if (offset < -base || offset > asset->length-base) return -1;
    return asset->position=base+offset;
}
static int asset_fd(Asset *asset,int64_t *offset,int64_t *length) {
    if (asset->file_offset<0 || !offset || !length) return -1;
    int fd=apk_open_fd();
    if (fd>=0) { *offset=asset->file_offset; *length=asset->length; }
    return fd;
}
static void asset_close(Asset *asset) { free(asset->data); free(asset); }
static int64_t asset_length(Asset *asset) { return asset->length; }
static int64_t asset_remaining(Asset *asset) { return asset->length-asset->position; }
static const void *asset_buffer(Asset *asset) { return asset->data; }
static int asset_allocated(Asset *asset) { return asset->data!=NULL; }
void *apk_asset_symbol(const char *name) {
    static const struct { const char *name; void *address; } symbols[]={
        {"AAssetManager_fromJava",from_java},{"AAssetManager_open",asset_open},
        {"AAsset_read",asset_read},{"AAsset_close",asset_close},{"AAsset_seek",asset_seek},
        {"AAsset_seek64",asset_seek},{"AAsset_getLength",asset_length},{"AAsset_getLength64",asset_length},
        {"AAsset_getRemainingLength",asset_remaining},{"AAsset_getRemainingLength64",asset_remaining},
        {"AAsset_openFileDescriptor",asset_fd},{"AAsset_openFileDescriptor64",asset_fd},
        {"AAsset_getBuffer",asset_buffer},{"AAsset_isAllocated",asset_allocated}
    };
    for (size_t i=0;i<sizeof symbols/sizeof *symbols;++i)
        if (!strcmp(name,symbols[i].name)) return symbols[i].address;
    return NULL;
}
int verify_apk_assets(FILE *log) {
    Asset *bundle=asset_open(&manager,"bin/Data/data.unity3d",1);
    Asset *meta=asset_open(&manager,"bin/Data/Managed/Metadata/global-metadata.dat",2);
    char magic[8]; uint32_t version_magic=0;
    int64_t start=0,length=0;
    int fd=bundle ? asset_fd(bundle,&start,&length) : -1;
    int ok=bundle && meta && fd>=0 && length==bundle->length &&
        lseek(fd,start,SEEK_SET)==start && read(fd,magic,8)==8 && !memcmp(magic,"UnityFS",8) &&
        asset_read(meta,&version_magic,4)==4 && version_magic==0xfab11baf &&
        asset_seek(bundle,-1,SEEK_END)==bundle->length-1 && asset_read(bundle,magic,8)==1 &&
        asset_remaining(bundle)==0 && asset_fd(meta,&start,&length)==-1;
    if (ok) {
        off_t page=start & ~(off_t)4095;
        size_t delta=(size_t)(start-page), map_size=delta+8;
        void *mapping=portMmap(NULL,map_size,1,2,fd,page);
        ok=mapping!=(void *)-1;
        if (ok) {
            ok=!memcmp((char *)mapping+delta,"UnityFS",8) && lseek(fd,0,SEEK_CUR)==start+8;
            if (portMunmap(mapping,map_size)) ok=0;
        }
    }
    if (fd>=0) close(fd);
    if (bundle) asset_close(bundle);
    if (meta) asset_close(meta);
    fprintf(log,"APK_ASSET_ACCESS bundle_and_metadata=%d\n",ok);
    return ok ? 0 : 1;
}
/* Whole asset as a NUL-terminated string (Java AssetManager.open + Scanner). */
char *apk_asset_text(const char *name) {
    Asset *asset=asset_open(&manager,name,0);
    if (!asset) return NULL;
    char *text=malloc((size_t)asset->length+1);
    if (text) { memcpy(text,asset->data,(size_t)asset->length); text[asset->length]=0; }
    asset_close(asset);
    return text;
}
