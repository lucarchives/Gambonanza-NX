/* Minimal AAudio provider for FMOD's Android output (fmod_output_aaudio).
 * FMOD opens libaaudio.so with dlopen and drives one output stream in
 * data-callback mode. Frames go to libnx audout at 48 kHz, stereo s16.
 * Input streams and other rates are refused so FMOD falls back cleanly. */
#include "aaudio.h"
#include "port_threads.h"
#include "diag.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

enum { OK=0, E_ILLEGAL=-898, E_INVALID_STATE=-895, E_UNIMPLEMENTED=-890, E_UNAVAILABLE=-889,
       E_NO_MEMORY=-887, E_NULL=-886, E_INVALID_FORMAT=-883, E_INVALID_RATE=-880 };
enum { S_OPEN=2, S_STARTING=3, S_STARTED=4, S_STOPPING=9, S_STOPPED=10, S_CLOSED=12 };
enum { F_I16=1, F_FLOAT=2, RATE=48000, BURST=960, BUFFERS=3 };

typedef int (*DataCallback)(void *stream,void *user,void *data,int32_t frames);
typedef void (*ErrorCallback)(void *stream,void *user,int32_t error);
typedef struct {
    int32_t rate, channels, format, direction, frames_per_callback;
    DataCallback data; void *data_user;
    ErrorCallback error; void *error_user;
} Builder;
typedef struct {
    Builder cfg;
    atomic_int state;
    atomic_bool running;
    uintptr_t thread;
    int32_t buffer_frames;
} Stream;

int32_t AAudio_createStreamBuilder(void **out) {
    if (!out) return E_NULL;
    Builder *b=calloc(1,sizeof(*b));
    if (!b) return E_NO_MEMORY;
    *out=b;
    return OK;
}
int32_t AAudioStreamBuilder_delete(void *b) { free(b); return OK; }
#define SETTER(name,field) void AAudioStreamBuilder_##name(void *b,int32_t v) { if (b) ((Builder *)b)->field=v; }
SETTER(setSampleRate,rate)
SETTER(setChannelCount,channels)
SETTER(setFormat,format)
SETTER(setDirection,direction)
SETTER(setFramesPerDataCallback,frames_per_callback)
void AAudioStreamBuilder_setSharingMode(void *b,int32_t v) { (void)b; (void)v; }
void AAudioStreamBuilder_setPerformanceMode(void *b,int32_t v) { (void)b; (void)v; }
void AAudioStreamBuilder_setSessionId(void *b,int32_t v) { (void)b; (void)v; }
void AAudioStreamBuilder_setDeviceId(void *b,int32_t v) { (void)b; (void)v; }
void AAudioStreamBuilder_setBufferCapacityInFrames(void *b,int32_t v) { (void)b; (void)v; }
void AAudioStreamBuilder_setDataCallback(void *b,DataCallback cb,void *user) {
    if (b) { ((Builder *)b)->data=cb; ((Builder *)b)->data_user=user; }
}
void AAudioStreamBuilder_setErrorCallback(void *b,ErrorCallback cb,void *user) {
    if (b) { ((Builder *)b)->error=cb; ((Builder *)b)->error_user=user; }
}

int32_t AAudioStreamBuilder_openStream(void *bp,void **out) {
    Builder *b=bp;
    if (!b || !out) return E_NULL;
    diag_log("AAUDIO_OPEN dir=%d rate=%d ch=%d fmt=%d fpc=%d data=%d",b->direction,b->rate,
             b->channels,b->format,b->frames_per_callback,b->data!=NULL);
    if (b->direction!=0) return E_UNIMPLEMENTED;
    if (!b->data) return E_UNIMPLEMENTED; /* blocking write mode is not provided */
    /* Preserve FMOD's requested rate. Convert at the hardware boundary. */
    if (b->rate && b->rate!=RATE && b->rate!=RATE/2) return E_INVALID_RATE;
    if (b->channels<0 || b->channels>8) return E_ILLEGAL;
    if (b->format && b->format!=F_I16 && b->format!=F_FLOAT) return E_INVALID_FORMAT;
    Stream *s=calloc(1,sizeof(*s));
    if (!s) return E_NO_MEMORY;
    s->cfg=*b;
    if (!s->cfg.rate) s->cfg.rate=RATE;
    if (!s->cfg.channels) s->cfg.channels=2;
    if (!s->cfg.format) s->cfg.format=F_FLOAT;
    if (s->cfg.frames_per_callback<=0 || s->cfg.frames_per_callback>4096) s->cfg.frames_per_callback=BURST;
    s->buffer_frames=BURST*BUFFERS;
    atomic_init(&s->state,S_OPEN);
    *out=s;
    return OK;
}

#ifdef __SWITCH__
static Mutex audout_lock;
static int audout_users;
static int acquire_audout(void) {
    mutexLock(&audout_lock);
    int ok=1;
    if (!audout_users) ok=R_SUCCEEDED(audoutInitialize()) && R_SUCCEEDED(audoutStartAudioOut());
    if (ok) ++audout_users;
    mutexUnlock(&audout_lock);
    return ok;
}
static void release_audout(void) {
    mutexLock(&audout_lock);
    if (audout_users && !--audout_users) { audoutStopAudioOut(); audoutExit(); }
    mutexUnlock(&audout_lock);
}
static int16_t clamp16(float v) {
    v*=32767.0f;
    return (int16_t)(v>32767.0f ? 32767 : v<-32768.0f ? -32768 : v);
}
/* Converts one callback block to interleaved stereo s16. */
static void convert(const Stream *s,const void *src,int16_t *dst,int frames,int16_t prev[2],int primed) {
    int ch=s->cfg.channels;
    for (int i=0;i<frames;++i) for (int c=0;c<2;++c) {
        int from=ch==1 ? 0 : c;
        int16_t v=s->cfg.format==F_FLOAT ? clamp16(((const float *)src)[i*ch+from])
                                          : ((const int16_t *)src)[i*ch+from];
        if (s->cfg.rate==RATE/2) {
            dst[4*i+c]=(i || primed) ? ((int)prev[c]+v)/2 : v;
            dst[4*i+2+c]=v;
            prev[c]=v;
        } else dst[2*i+c]=v;
    }
}
static void *pump(void *arg) {
    Stream *s=arg;
    const int frames=s->cfg.frames_per_callback;
    int16_t prev[2]={0};
    int primed=0;
    const size_t bytes=(size_t)frames*(RATE/s->cfg.rate)*2*sizeof(int16_t);
    const size_t size=(bytes+0xfff)&~(size_t)0xfff;
    size_t sample=s->cfg.format==F_FLOAT ? sizeof(float) : sizeof(int16_t);
    void *scratch=malloc((size_t)frames*s->cfg.channels*sample);
    AudioOutBuffer buffers[BUFFERS]={0};
    int ready=scratch!=NULL;
    for (int i=0;i<BUFFERS && ready;++i) {
        buffers[i].buffer=aligned_alloc(0x1000,size);
        buffers[i].buffer_size=size;
        buffers[i].data_size=bytes;
        ready=buffers[i].buffer!=NULL;
        if (ready) memset(buffers[i].buffer,0,size);
    }
    int queued=0;
    while (ready && atomic_load(&s->running)) {
        AudioOutBuffer *slot=NULL;
        if (queued<BUFFERS) slot=buffers+queued++;
        else {
            AudioOutBuffer *released=NULL; u32 count=0;
            if (R_FAILED(audoutWaitPlayFinish(&released,&count,100000000ULL)) || !released) continue;
            slot=released;
        }
        int keep=s->cfg.data(s,s->cfg.data_user,scratch,frames)==0;
        convert(s,scratch,slot->buffer,frames,prev,primed);
        primed=1;
        audoutAppendAudioOutBuffer(slot);
        if (!keep) break;
    }
    /* Let queued buffers drain before freeing them. */
    for (int i=0;i<queued;++i) {
        AudioOutBuffer *released=NULL; u32 count=0;
        audoutWaitPlayFinish(&released,&count,200000000ULL);
    }
    for (int i=0;i<BUFFERS;++i) free(buffers[i].buffer);
    free(scratch);
    atomic_store(&s->state,S_STOPPED);
    if (!ready && s->cfg.error) s->cfg.error(s,s->cfg.error_user,E_NO_MEMORY);
    return NULL;
}
#endif

int32_t AAudioStream_requestStart(void *sp) {
    Stream *s=sp;
    if (!s) return E_NULL;
    if (atomic_load(&s->state)==S_STARTED) return OK;
#ifdef __SWITCH__
    if (!acquire_audout()) { diag_log("AAUDIO_START audout=failed"); return E_UNAVAILABLE; }
    diag_log("AAUDIO_START rate=%d ch=%d fmt=%d fpc=%d",s->cfg.rate,s->cfg.channels,s->cfg.format,
             s->cfg.frames_per_callback);
    atomic_store(&s->running,1);
    atomic_store(&s->state,S_STARTED);
    if (portCreate(&s->thread,NULL,pump,s)) {
        atomic_store(&s->running,0);
        atomic_store(&s->state,S_STOPPED);
        release_audout();
        return E_UNAVAILABLE;
    }
    return OK;
#else
    return E_UNAVAILABLE;
#endif
}
int32_t AAudioStream_requestStop(void *sp) {
    Stream *s=sp;
    if (!s) return E_NULL;
    if (!atomic_exchange(&s->running,0) && !s->thread) { atomic_store(&s->state,S_STOPPED); return OK; }
    atomic_store(&s->state,S_STOPPING);
#ifdef __SWITCH__
    if (s->thread) { pthread_join((pthread_t)s->thread,NULL); s->thread=0; release_audout(); }
#endif
    atomic_store(&s->state,S_STOPPED);
    return OK;
}
int32_t AAudioStream_close(void *sp) {
    if (!sp) return E_NULL;
    AAudioStream_requestStop(sp);
    free(sp);
    return OK;
}
int32_t AAudioStream_waitForStateChange(void *sp,int32_t input,int32_t *next,int64_t timeout_ns) {
    Stream *s=sp;
    (void)input; (void)timeout_ns;
    if (!s) return E_NULL;
    if (next) *next=atomic_load(&s->state);
    return OK;
}
int32_t AAudioStream_getFramesPerBurst(void *s) { return s ? ((Stream *)s)->cfg.frames_per_callback : E_NULL; }
int32_t AAudioStream_getBufferSizeInFrames(void *s) { return s ? ((Stream *)s)->buffer_frames : E_NULL; }
int32_t AAudioStream_getBufferCapacityInFrames(void *s) { return s ? BURST*BUFFERS : E_NULL; }
int32_t AAudioStream_setBufferSizeInFrames(void *sp,int32_t frames) {
    Stream *s=sp;
    if (!s) return E_NULL;
    s->buffer_frames=frames<BURST ? BURST : frames>BURST*BUFFERS ? BURST*BUFFERS : frames;
    return s->buffer_frames;
}
int32_t AAudioStream_getXRunCount(void *s) { return s ? 0 : E_NULL; }
int32_t AAudioStream_getDeviceId(void *s) { return s ? 1 : E_NULL; }
int32_t AAudioStream_getSessionId(void *s) { (void)s; return -1; }
int AAudioStream_isMMapUsed(void *s) { (void)s; return 0; }
int32_t AAudioStream_getSampleRate(void *s) { return s ? ((Stream *)s)->cfg.rate : E_NULL; }
int32_t AAudioStream_getChannelCount(void *s) { return s ? ((Stream *)s)->cfg.channels : E_NULL; }
int32_t AAudioStream_getFormat(void *s) { return s ? ((Stream *)s)->cfg.format : E_NULL; }
int32_t AAudioStream_getState(void *s) { return s ? atomic_load(&((Stream *)s)->state) : E_NULL; }

#define ENTRY(f) {#f,(void *)f}
static const struct { const char *name; void *fn; } entries[]={
    ENTRY(AAudio_createStreamBuilder),ENTRY(AAudioStreamBuilder_delete),
    ENTRY(AAudioStreamBuilder_setSampleRate),ENTRY(AAudioStreamBuilder_setChannelCount),
    ENTRY(AAudioStreamBuilder_setFormat),ENTRY(AAudioStreamBuilder_setDirection),
    ENTRY(AAudioStreamBuilder_setFramesPerDataCallback),ENTRY(AAudioStreamBuilder_setSharingMode),
    ENTRY(AAudioStreamBuilder_setPerformanceMode),ENTRY(AAudioStreamBuilder_setSessionId),
    ENTRY(AAudioStreamBuilder_setDeviceId),ENTRY(AAudioStreamBuilder_setBufferCapacityInFrames),
    ENTRY(AAudioStreamBuilder_setDataCallback),ENTRY(AAudioStreamBuilder_setErrorCallback),
    ENTRY(AAudioStreamBuilder_openStream),ENTRY(AAudioStream_requestStart),
    ENTRY(AAudioStream_requestStop),ENTRY(AAudioStream_close),ENTRY(AAudioStream_waitForStateChange),
    ENTRY(AAudioStream_getFramesPerBurst),ENTRY(AAudioStream_getBufferSizeInFrames),
    ENTRY(AAudioStream_getBufferCapacityInFrames),ENTRY(AAudioStream_setBufferSizeInFrames),
    ENTRY(AAudioStream_getXRunCount),ENTRY(AAudioStream_getDeviceId),ENTRY(AAudioStream_getSessionId),
    ENTRY(AAudioStream_isMMapUsed),ENTRY(AAudioStream_getSampleRate),ENTRY(AAudioStream_getChannelCount),
    ENTRY(AAudioStream_getFormat),ENTRY(AAudioStream_getState),
};
void *aaudio_symbol(const char *name) {
    for (size_t i=0;name && i<sizeof(entries)/sizeof(*entries);++i)
        if (!strcmp(entries[i].name,name)) return entries[i].fn;
    return NULL;
}
