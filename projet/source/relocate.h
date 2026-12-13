#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
int prepare_module(FILE *log, const char *path, const uint8_t *elf, size_t file_size,
                   uint8_t *image, size_t span, uint64_t low);
int run_native_loader(FILE *log,const uint8_t *elf,size_t file_size,
                      uint8_t *image,size_t span,uint64_t low);
