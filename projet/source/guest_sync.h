#pragma once
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

typedef struct { int kind; atomic_uint owner; unsigned depth; int reserved[7]; } GMutex;
typedef struct { int clock; int reserved[11]; } GCond;
typedef struct { atomic_uint value; unsigned reserved[3]; } GSem;
int gmAttrInit(long *);
int gmAttrSet(long *,int);
int gAttrDestroy(long *);
int gmInit(GMutex *,const long *);
int gmDestroy(GMutex *);
int gmLock(GMutex *);
int gmTry(GMutex *);
int gmUnlock(GMutex *);
int gcAttrSet(long *,int);
int gcInit(GCond *,const long *);
int gcDestroy(GCond *);
int gcWait(GCond *,GMutex *);
int gcTimed(GCond *,GMutex *,const struct timespec *);
int gcSignal(GCond *);
int gcBroadcast(GCond *);
int gsInit(GSem *,int,unsigned);
int gsDestroy(GSem *);
int gsPost(GSem *);
int gsWait(GSem *);
int gsValue(GSem *,int *);
int guest_sync_test(FILE *);

int gsTimedWait(GSem *,const struct timespec *);
