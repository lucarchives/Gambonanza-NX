#pragma once
#include <stdio.h>
#include <stdint.h>
int check_unity_text(FILE *log,const uint8_t *file,size_t size);
void release_unity_text(void);
void *unity_open(const char *path,int flags);
int unity_handle(void *handle);
int unity_close(void *handle);
const void *unity_inspect_export(void *handle,const char *name);
