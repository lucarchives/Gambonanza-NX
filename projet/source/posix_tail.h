#pragma once
/* Last libc imports declared by libil2cpp.so, libc++_shared.so and
 * libswappywrapper.so (integration-mac.log, ELF_PENDING). Layouts and
 * constants follow Bionic arm64; errno values are the Linux ones. */
#include <stdint.h>
#include <stddef.h>

typedef struct { int64_t sec, nsec; } NxTimespec;
typedef struct {
    unsigned long bsize, frsize;
    uint64_t blocks, bfree, bavail, files, ffree, favail;
    unsigned long fsid, flag, namemax;
    uint32_t reserved[6];
} NxStatvfs;
_Static_assert(sizeof(NxStatvfs)==112,"Bionic arm64 statvfs");

typedef struct {
    char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol;
    char *mon_decimal_point, *mon_thousands_sep, *mon_grouping, *positive_sign, *negative_sign;
    char numeric[14];
} NxLconv;
_Static_assert(sizeof(NxLconv)==96,"Bionic arm64 lconv");

NxLconv *nxLocaleConv(void);
int nxSetThreadName(uintptr_t,const char *);
int nxThreadSigmask(int,const uint64_t *,uint64_t *);
int nxSigSuspend(const uint64_t *);
void *nxFdOpenDir(int);
long nxPathConf(const char *,int);
int nxStatvfs(const char *,NxStatvfs *);
int nxUtimensAt(int,const char *,const NxTimespec *,int);
int nxFutimens(int,const NxTimespec *);
