#include "mobile.h"
#include <stdlib.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

/* Single-surface port. The libnx default window lives for the process lifetime. */
void *ANativeWindow_fromSurface(void *env,void *surface) {
    (void)env;
#ifdef __SWITCH__
    NWindow *w=nwindowGetDefault();
    return surface && nwindowIsValid(w) ? w : NULL;
#else
    (void)surface;
    return NULL;
#endif
}
void ANativeWindow_acquire(void *window) { (void)window; }
void ANativeWindow_release(void *window) { (void)window; }

#include "diag.h"
static int dimension(void *window,int height) {
#ifdef __SWITCH__
    u32 w=0,h=0;
    static unsigned logged;
    if (window && R_SUCCEEDED(nwindowGetDimensions(window,&w,&h))) {
        if (logged++<6) diag_log("NATIVE_WINDOW_SIZE %ux%u asked=%s",w,h,height ? "height" : "width");
        return height ? (int)h : (int)w;
    }
    if (logged++<6) diag_log("NATIVE_WINDOW_SIZE failed window=%p",window);
#else
    (void)window; (void)height;
#endif
    return -22;
}
int ANativeWindow_getWidth(void *w) { return dimension(w,0); }
int ANativeWindow_getHeight(void *w) { return dimension(w,1); }
int ANativeWindow_setBuffersGeometry(void *window,int w,int h,int format) {
    if (!window || w<0 || h<0 || (!w!=!h)) return -22;
    if (format && format!=1) return -95; /* RGBA8888 display backend */
#ifdef __SWITCH__
    static unsigned logged;
    if (logged++<4) diag_log("NATIVE_WINDOW_GEOMETRY %dx%d format=%d",w,h,format);
    if (!w) return 0;   /* 0x0 restores the window size: keep the current one */
    return R_SUCCEEDED(nwindowSetDimensions(window,w,h)) ? 0 : -22;
#else
    return -95;
#endif
}

/* The offline profile exposes no mobile sensors. Empty queues never dispatch. */
static char manager;
static const void *const empty_list[]={NULL};
void *ASensorManager_getInstance(void) { return &manager; }
int ASensorManager_getSensorList(void *m,const void *const **list) {
    if (m!=&manager || !list) return -22;
    *list=empty_list;
    return 0;
}
void *ASensorManager_getDefaultSensor(void *m,int type) { (void)m; (void)type; return NULL; }
void *ASensorManager_createEventQueue(void *m,void *looper,int id,int (*cb)(int,int,void*),void *data) {
    (void)data;
    return m==&manager && looper && (cb || id>=0) ? calloc(1,1) : NULL;
}
int ASensorManager_destroyEventQueue(void *m,void *q) {
    if (m!=&manager || !q) return -22;
    free(q);
    return 0;
}
int ASensorEventQueue_hasEvents(void *q) { return q ? 0 : -22; }
intptr_t ASensorEventQueue_getEvents(void *q,void *events,size_t n) { return q && (events || !n) ? 0 : -22; }
int ASensorEventQueue_enableSensor(void *q,const void *s) { (void)q; (void)s; return -22; }
int ASensorEventQueue_disableSensor(void *q,const void *s) { (void)q; (void)s; return -22; }
int ASensorEventQueue_setEventRate(void *q,const void *s,int us) { (void)q; (void)s; (void)us; return -22; }
int ASensor_getType(const void *s) { (void)s; return -1; }
float ASensor_getResolution(const void *s) { (void)s; return 0; }
int ASensor_getMinDelay(const void *s) { (void)s; return -1; }
const char *ASensor_getName(const void *s) { (void)s; return NULL; }
const char *ASensor_getVendor(const void *s) { (void)s; return NULL; }
