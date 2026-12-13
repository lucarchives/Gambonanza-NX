#pragma once
#include <stddef.h>
#include <stdint.h>
void *ANativeWindow_fromSurface(void *env,void *surface);
void ANativeWindow_acquire(void *window);
void ANativeWindow_release(void *window);
int ANativeWindow_getWidth(void *window);
int ANativeWindow_getHeight(void *window);
int ANativeWindow_setBuffersGeometry(void *window,int width,int height,int format);
void *ASensorManager_getInstance(void);
int ASensorManager_getSensorList(void *manager,const void *const **list);
void *ASensorManager_getDefaultSensor(void *manager,int type);
void *ASensorManager_createEventQueue(void *manager,void *looper,int id,int (*callback)(int,int,void*),void *data);
int ASensorManager_destroyEventQueue(void *manager,void *queue);
int ASensorEventQueue_hasEvents(void *queue);
intptr_t ASensorEventQueue_getEvents(void *queue,void *events,size_t count);
int ASensorEventQueue_enableSensor(void *queue,const void *sensor);
int ASensorEventQueue_disableSensor(void *queue,const void *sensor);
int ASensorEventQueue_setEventRate(void *queue,const void *sensor,int micros);
int ASensor_getType(const void *sensor);
float ASensor_getResolution(const void *sensor);
int ASensor_getMinDelay(const void *sensor);
const char *ASensor_getName(const void *sensor);
const char *ASensor_getVendor(const void *sensor);
