#pragma once
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

int retain_image(const char *path,uint8_t *image,size_t size,uint64_t low);
int bind_group(FILE *log, const char *path);
void release_group(void);
void report_dependencies(FILE *log);
int pending_library(const char *requested, size_t *symbols, size_t *slots);

int check_platform(FILE *log, const char *path);

void *lookup_host_symbol(const char *provider,const char *name);
typedef struct {
    const char *path;
    void *base;
    const char *symbol;
    void *symbol_address;
} PortDlInfo;
typedef struct {
    uintptr_t base;
    const char *name;
    const void *phdr;
    uint16_t phnum;
} PortPhdrInfo;
int portDlAddr(const void *,PortDlInfo *);
int portIteratePhdr(int (*)(PortPhdrInfo *,size_t,void *),void *);

int prepare_bound_unity(FILE *log);
size_t staged_count(void);
const char *staged_name(size_t i);
const uint8_t *staged_data(size_t i,size_t *size,uint64_t *low);
/* The image now lives (mapped) at dest; the staged copy is kept. */
void staged_moved(size_t i,uint8_t *dest);

unsigned unity_swap_count(void);
