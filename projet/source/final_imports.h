#pragma once
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
extern unsigned char portStandardFiles[3][152];
FILE *portStream(FILE *);
typedef struct {
    uint32_t flags;
    void (*handler)(int);
    uint64_t mask;
    void (*restorer)(void);
} PortAction;
typedef struct { void *base; int flags; size_t size; } PortStack;
int portAction(int,const PortAction *,PortAction *);
int portSignalStack(const PortStack *,PortStack *);
int portRaise(int);
int portPipe(int *);
int portFlock(int,int);
long portTrace(int,...);
long portProcessRead(int,const void *,unsigned long,const void *,unsigned long,unsigned long);
int checkFinalImports(FILE *);
