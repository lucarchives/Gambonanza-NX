#pragma once
#include <stddef.h>
#include <stdint.h>
/* Game libraries staged from the APK, mapped executable on first dlopen. */
void *guest_module_open(const char *name);
int guest_module_handle(const void *handle);
void *guest_module_sym(void *handle,const char *name);
/* libunity is mapped by unity_runtime.c: record where it went. */
void guest_module_adopt(const char *name,uintptr_t dest);
