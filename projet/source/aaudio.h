#pragma once
/* libaaudio.so entry points served to FMOD through the guest dlopen. */
void *aaudio_symbol(const char *name);
