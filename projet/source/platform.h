#pragma once
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
extern FILE *guest_stdin, *guest_stdout, *guest_stderr;
void platform_streams_init(void);
uintptr_t guestThreadSelf(void);
int guestThreadEqual(uintptr_t first, uintptr_t second);
int guestKeyCreate(int *key, void (*destructor)(void *));
int guestKeyDelete(int key);
int guestSetSpecific(int key, const void *value);
void *guestGetSpecific(int key);
int platform_thread_test(FILE *log);
int guestLogWrite(int priority,const char *tag,const char *text);
int guestLogPrint(int priority,const char *tag,const char *fmt,...);
int guestLogVprint(int priority,const char *tag,const char *fmt,va_list args);

#include <time.h>
typedef struct { int64_t seconds, microseconds; } GuestTimeval;
int guestTimeval(GuestTimeval *value, void *zone);
int guestPageSize(void);
int guestClockTime(int clock, struct timespec *value);
int guestClockRes(int clock, struct timespec *value);

int guestInetPton(int family,const char *src,void *dst);
const char *guestInetNtop(int family,const void *src,char *dst,unsigned capacity);
