#pragma once
#include <stdint.h>
#include <time.h>
#include <stdio.h>
#include <stddef.h>
typedef struct {
    uint64_t dev,ino; uint32_t mode,links,uid,gid; uint64_t rdev,pad;
    int64_t size; int32_t blocksize,pad2; int64_t blocks;
    struct timespec access,modify,change; uint32_t unused[2];
} GStat;
int gfStat(const char *,GStat *);
int gfLstat(const char *,GStat *);
int gfFstat(int,GStat *);
int gfOpen(const char *,int,...);
const char *gf_redirect(const char *p,char *buf,size_t cap);
int guest_file_test(FILE *,const char *);
#include <sys/types.h>
ssize_t gfSendfile(int out,int in,off_t *offset,size_t count);

/* Generates /proc/cpuinfo, /proc/meminfo and /sys/devices/system/cpu. */
void gf_sys_init(unsigned long long total,unsigned long long avail);
