#pragma once
#include "port_threads.h"
#include <sys/types.h>
int nxOpenAt(int,const char *,int,...);
int nxUnlinkAt(int,const char *,int);
void *nxMemalign(size_t,size_t);
int nxGetStack(const PortAttr *,void **,size_t *);
int nxGetThreadAttr(uintptr_t,PortAttr *);
int nxThreadAtExit(void (*)(void *),void *,void *);
ssize_t nxRecvFrom(int,void *,size_t,int,void *,unsigned *);
ssize_t nxRecvMsg(int,void *,int);
ssize_t nxSendMsg(int,const void *,int);
int nxNameInfo(const void *,unsigned,char *,size_t,char *,size_t,int);
int nxHostName(char *,size_t);

int nxGetAffinity(int,size_t,void *);
int nxSetAffinity(int,size_t,const void *);

typedef void (*NxHandler)(int);
NxHandler nxSignal(int,NxHandler);
int nxFchmodAt(int,const char *,unsigned,int);
int nxThreadKill(uintptr_t,int);
