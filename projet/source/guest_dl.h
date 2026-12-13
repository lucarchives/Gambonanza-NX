#pragma once
#include <stdio.h>
void *gDlOpen(const char *,int);
void *gDlSym(void *,const char *);
int gDlClose(void *);
char *gDlError(void);
int verify_guest_dl(FILE *);
