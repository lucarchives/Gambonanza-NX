#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
int prepare_unity_runtime(FILE *log,const uint8_t *staged,size_t size);
int start_unity_runtime(FILE *log,const void *vm);
int unity_runtime_started(void);
int unity_runtime_code(const void *p);

uintptr_t unity_runtime_base(void);
