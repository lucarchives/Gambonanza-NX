#pragma once
#include "guest_services.h"
#include <stdint.h>
#include <dirent.h>
#include <locale.h>
#include <wchar.h>
int portSigEmpty(uint64_t *);
void portFdSet(int,void *,size_t);
int portFdIsset(int,const void *,size_t);
void portAssert(const char *,int,const char *,const char *);
void portStackFail(void);
int portAtfork(void (*)(void),void (*)(void),void (*)(void),void *);
void portAbortMessage(const char *);
void portOpenLog(const char *,int,int);
void portSyslog(int,const char *,...);
void portCloseLog(void);
char *portErrString(int,char *,size_t);
int portStrerrorR(int,char *,size_t);
void *portReadDir(DIR *);
GTm *portLocaltime(const time_t *);
GTm *portLocaltimeR(const time_t *,GTm *);
time_t portMktime(GTm *);
size_t portStrftime(char *,size_t,const char *,const GTm *);
size_t portStrftimeL(char *,size_t,const char *,const GTm *,locale_t);
locale_t portNewLocale(int,const char *,locale_t);
char *portSetLocale(int,const char *);
int portThreadId(void);
int portProcId(void);
char *portBasename(char *);

int portSigAdd(uint64_t *,int);
int portSigDel(uint64_t *,int);
int portSigFill(uint64_t *);
size_t portCheckedStrlen(const char *,size_t);
