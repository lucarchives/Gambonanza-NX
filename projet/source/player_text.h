#pragma once
#include <stddef.h>
int pt_kind(const void *);
void *pt_string(const char *);
void *pt_builder(void);
void *pt_snapshot(void *);
int pt_append(void *,void *);
const char *pt_bytes(void *);
int pt_push(void);
void *pt_pop(void *);
void *pt_ref(void *,int global);
void pt_drop(void *,int global);
