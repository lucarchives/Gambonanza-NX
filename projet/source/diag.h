#pragma once
/* Console diagnostics: guest thread registry, wait tracking, watchdog,
 * start-up self tests. Every entry point is safe before diag_start. */
#include <stdint.h>
#include <stdio.h>

void diag_start(FILE *log,uintptr_t unity_base);
void diag_log(const char *fmt,...) __attribute__((format(printf,1,2)));
void diag_flush(FILE *f);                     /* rate-limited fflush */
/* Detailed log (switch/gambonanza/debug present): boot.log is written to the
 * SD card every 10 s in game. Otherwise only at start-up, on exit, on HOME,
 * on a crash, or when its 1 MB buffer fills. */
extern int diag_verbose;
void diag_mark(FILE *f,const char *stage);    /* BOOT_MS stage=… ms=… */
void diag_thread_begin(uintptr_t entry);
void diag_thread_end(void);
void diag_thread_name(const char *name);
void diag_wait_enter(const char *what,const void *object);
void diag_wait_leave(void);
void diag_frame(unsigned frames,unsigned swaps);
int diag_self_test(void);
