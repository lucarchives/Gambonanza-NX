/* Host-test stand-ins for port modules a test does not exercise. Weak, so a
 * test (or the real module) defining the same symbol wins. */
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
#define WEAK __attribute__((weak))
WEAK long guest_read_at(int fd,void *b,unsigned long n,long long off) { (void)fd;(void)b;(void)n;(void)off; errno=38; return -1; }
WEAK int portPipe(int *fd) { return pipe(fd); }
WEAK long portSyscall(long n,...) { (void)n; errno=38; return -1; }
WEAK int portCreate(uintptr_t *t,const void *a,void *(*fn)(void *),void *arg) { (void)t;(void)a;(void)fn;(void)arg; return 38; }
WEAK void diag_log(const char *fmt,...) { (void)fmt; }
