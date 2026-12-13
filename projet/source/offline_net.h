#pragma once
#include <stddef.h>
#include <stdint.h>
int offSocket(int,int,int);
int offAddr(int,const void *,unsigned);
int offListen(int,int);
int offName(int,void *,unsigned *);
int offGetOpt(int,int,int,void *,unsigned *);
int offSetOpt(int,int,int,const void *,unsigned);
intptr_t offSend(int,const void *,size_t,int);
intptr_t offRecv(int,void *,size_t,int);
int offResolve(const char *,const char *,const void *,void **);
void offFree(void *);
void *offHost(const char *);
void *offHostAddr(const void *,unsigned,int);
unsigned offInterface(const char *);
int *portErrno(void);
