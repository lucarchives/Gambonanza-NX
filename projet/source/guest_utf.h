#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
typedef struct { uint8_t bytes[4], reserved[4]; } GState;
size_t guRead(wchar_t *,const char *,size_t,GState *);
size_t guLen(const char *,size_t,GState *);
int guLegacy(wchar_t *,const char *,size_t);
size_t guWrite(char *,wchar_t,GState *);
size_t guReadN(wchar_t *,const char **,size_t,size_t,GState *);
size_t guReadS(wchar_t *,const char **,size_t,GState *);
size_t guWriteN(char *,const wchar_t **,size_t,size_t,GState *);
int guTest(FILE *);
