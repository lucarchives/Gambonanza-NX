#include "offline_net.h"
#include <errno.h>
/* This profile owns no network descriptors. Return Linux errno values for the guest. */
int *portErrno(void) { return &errno; }
int offSocket(int domain,int type,int protocol) {
    (void)type; (void)protocol;
    errno=(domain==2 || domain==10) ? 100 : 97;
    return -1;
}
static int badfd(void) { errno=9; return -1; }
int offAddr(int fd,const void *a,unsigned n) { (void)fd; (void)a; (void)n; return badfd(); }
int offListen(int fd,int n) { (void)fd; (void)n; return badfd(); }
int offName(int fd,void *a,unsigned *n) { (void)fd; (void)a; (void)n; return badfd(); }
int offGetOpt(int fd,int level,int opt,void *v,unsigned *n) {
    (void)fd; (void)level; (void)opt; (void)v; (void)n; return badfd();
}
int offSetOpt(int fd,int level,int opt,const void *v,unsigned n) {
    (void)fd; (void)level; (void)opt; (void)v; (void)n; return badfd();
}
intptr_t offSend(int fd,const void *v,size_t n,int flags) {
    (void)fd; (void)v; (void)n; (void)flags; return badfd();
}
intptr_t offRecv(int fd,void *v,size_t n,int flags) { return offSend(fd,v,n,flags); }
int offResolve(const char *node,const char *service,const void *hints,void **result) {
    (void)node; (void)service; (void)hints;
    if (result) *result=NULL;
    return 4; /* Bionic EAI_FAIL */
}
void offFree(void *result) { (void)result; }
void *offHost(const char *name) { (void)name; errno=100; return NULL; }
void *offHostAddr(const void *a,unsigned n,int family) { (void)a;(void)n;(void)family;errno=100;return NULL; }
unsigned offInterface(const char *name) { (void)name; errno=19; return 0; }
