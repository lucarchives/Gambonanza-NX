#pragma once
#include <stddef.h>
int guestAlignedAlloc(void **out, size_t alignment, size_t bytes);
int bionicOnce(int *control, void (*initialize)(void));
int bionicAtExit(void (*function)(void *), void *argument, void *dso);
void bionicFinalize(void *dso);
void *guestMemrchr(const void *start, int byte, size_t count);
void guestSincos(double angle, double *sine, double *cosine);
void guestSincosf(float angle, float *sine, float *cosine);
