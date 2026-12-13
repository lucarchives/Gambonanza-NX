#pragma once
#include <time.h>
#include <stdio.h>
#include <stddef.h>

typedef struct GProp GProp;
const GProp *gpFind(const char *name);
int gpRead(const GProp *p,char *name,char *value);
int gpGet(const char *name,char *value);
typedef struct {
    int sec,min,hour,day,month,year,weekday,yearday,dst;
    long offset;
    const char *zone;
} GTm;
GTm *guestGmtimeR(const time_t *,GTm *);
GTm *guestGmtime(const time_t *);
size_t guestMbMax(void);
int guestServiceTest(FILE *);
typedef struct {
    char system[65],node[65],release[65],version[65],machine[65],domain[65];
} GuestUtsName;
int guestUname(GuestUtsName *out);
