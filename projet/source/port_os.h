#pragma once
#include <stddef.h>
#include <stdint.h>
#include <poll.h>
unsigned portUid(void);
unsigned long portAux(unsigned long);
long portSysconf(int);
long portSyscall(long,...);
int portPrctl(int,...);
int portPriority(int,unsigned);
int portSetPriority(int,unsigned,int);
int portFcntl(int,int,...);
int portIoctl(int,unsigned long,...);
int portFnmatch(const char *,const char *,int);
int portPoll(struct pollfd *,unsigned int,int);
int portSelect(int,uint64_t *,uint64_t *,uint64_t *,void *);
int portStatfs(const char *,void *);
void *portGetPw(unsigned);
int portGetPwR(unsigned,void *,char *,size_t,void **);
