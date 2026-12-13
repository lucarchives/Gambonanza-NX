#pragma once
#include <stdint.h>
typedef struct MobileLoop MobileLoop;
typedef int (*MobileFdCallback)(int,int,void *);
typedef void (*MobileFrameCallback)(int64_t,void *);
MobileLoop *ALooper_prepare(int options);
MobileLoop *ALooper_forThread(void);
void ALooper_acquire(MobileLoop *);
void ALooper_release(MobileLoop *);
void ALooper_wake(MobileLoop *);
int ALooper_addFd(MobileLoop *,int,int,int,MobileFdCallback,void *);
int ALooper_removeFd(MobileLoop *,int);
int ALooper_pollOnce(int,int *,int *,void **);
MobileLoop *AChoreographer_getInstance(void);
void AChoreographer_postFrameCallback64(MobileLoop *,MobileFrameCallback,void *);
