#pragma once
#include <stddef.h>
#include <stdint.h>
void *portMmap(void *,size_t,int,int,int,int64_t);
int portMunmap(void *,size_t);
int portProtect(void *,size_t,int);
int portAdvise(void *,size_t,int);
void portMemoryRelease(void);
size_t portMappedBytes(void);
