#pragma once
#include <stdatomic.h>
#include <stdio.h>
typedef struct { atomic_int state; int reserved[13]; } GuestRwLock;
int guestRwInit(GuestRwLock *lock,const long *attr);
int guestRwRead(GuestRwLock *lock);
int guestRwWrite(GuestRwLock *lock);
int guestRwUnlock(GuestRwLock *lock);
int verify_rwlock(FILE *log);
