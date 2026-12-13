#pragma once
#include <stdint.h>
#include <stddef.h>
typedef struct {
    uint32_t flags;
    void *base;
    size_t size,guard;
    int policy,priority;
    char reserved[16];
} PortAttr;
int portAttrInit(PortAttr *);
int portAttrDestroy(PortAttr *);
int portAttrDetach(PortAttr *,int);
int portAttrStack(PortAttr *,size_t);
int portCreate(uintptr_t *,const PortAttr *,void *(*)(void *),void *);
/* Android stack-protector value stored at thread pointer + 0x28 for guest code. */
uintptr_t portGuestGuard(void);
