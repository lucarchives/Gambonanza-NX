#include "final_imports.h"
#include "port_signals.h"
#include <unistd.h>
#include "port_pipe.h"
#ifndef __SWITCH__
int portPipe(int *ends) { return pipe(ends); }
int port_pipe_is(int fd) { (void)fd; return 0; }
int port_pipe_ready(int fd,int events) { (void)fd; (void)events; return -1; }
int port_pipe_getfl(int fd) { (void)fd; return -2; }
int port_pipe_setfl(int fd,int nonblock) { (void)fd; (void)nonblock; return -2; }
#else
#include <switch.h>
#include <sys/iosupport.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>

typedef struct {
    Mutex mutex;
    CondVar changed;
    char bytes[4096];
    size_t start,count;
    int readers,writers;
} Channel;
typedef struct { Channel *channel; int writing; int nonblock; } End;
static int device;
static pthread_once_t install=PTHREAD_ONCE_INIT;
static ssize_t transfer(struct _reent *r,End *end,char *out,const char *in,size_t n) {
    if (!n) return 0;
    Channel *p=end->channel;
    if (!!in!=end->writing) {r->_errno=EBADF;return -1;}
    mutexLock(&p->mutex);
    while (in ? (p->readers && p->count==sizeof(p->bytes)) : (!p->count && p->writers)) {
        /* Android loopers drain their wake pipe until EAGAIN. */
        if (end->nonblock) {mutexUnlock(&p->mutex);r->_errno=EAGAIN;return -1;}
        /* Timed, with a safe point outside the lock (pthread_kill signals). */
        condvarWaitTimeout(&p->changed,&p->mutex,5000000);
        mutexUnlock(&p->mutex); psig_safepoint(); mutexLock(&p->mutex);
    }
    if (in && !p->readers) {mutexUnlock(&p->mutex);r->_errno=EPIPE;return -1;}
    size_t avail=in ? sizeof(p->bytes)-p->count : p->count;
    if (n>avail) n=avail;
    size_t pos=in ? (p->start+p->count)%sizeof(p->bytes) : p->start;
    size_t first=sizeof(p->bytes)-pos;
    if (first>n) first=n;
    if (in) {
        memcpy(p->bytes+pos,in,first); memcpy(p->bytes,in+first,n-first); p->count+=n;
    } else {
        memcpy(out,p->bytes+pos,first); memcpy(out+first,p->bytes,n-first);
        p->start=(pos+n)%sizeof(p->bytes);p->count-=n;
    }
    condvarWakeAll(&p->changed); mutexUnlock(&p->mutex);
    return n;
}
static ssize_t read_end(struct _reent *r,void *fd,char *b,size_t n) {return transfer(r,fd,b,NULL,n);}
static ssize_t write_end(struct _reent *r,void *fd,const char *b,size_t n) {return transfer(r,fd,NULL,b,n);}
static int close_end(struct _reent *r,void *fd) {
    (void)r;
    End *e=fd;Channel *p=e->channel;
    mutexLock(&p->mutex);
    if (e->writing) --p->writers; else --p->readers;
    int last=!p->writers && !p->readers;
    condvarWakeAll(&p->changed); mutexUnlock(&p->mutex);
    if (last) free(p);
    return 0;
}
static const devoptab_t pipe_ops={.name="gambopipe",.structSize=sizeof(End),.close_r=close_end,
    .read_r=read_end,.write_r=write_end};
static void add_device(void) {device=AddDevice(&pipe_ops);}
int portPipe(int *ends) {
    pthread_once(&install,add_device);
    if (device<0) {errno=19;return -1;}
    Channel *p=calloc(1,sizeof(*p));
    if (!p) return -1;
    p->readers=p->writers=1;
    int rd=__alloc_handle(device);
    if (rd<0) {free(p);return -1;}
    *(End *)__get_handle(rd)->fileStruct=(End){p,0,0};
    int wr=__alloc_handle(device);
    if (wr<0) {p->writers=0;close(rd);return -1;}
    *(End *)__get_handle(wr)->fileStruct=(End){p,1,0};
    ends[0]=rd; ends[1]=wr;return 0;
}
static End *end_of(int fd) {
    if (device<0) return NULL;
    __handle *h=__get_handle(fd);
    return h && (int)h->device==device ? (End *)h->fileStruct : NULL;
}
int port_pipe_is(int fd) { return end_of(fd)!=NULL; }
int port_pipe_ready(int fd,int events) {
    End *e=end_of(fd);
    if (!e) return -1;
    Channel *p=e->channel;
    mutexLock(&p->mutex);
    int r=0;
    if (e->writing) {
        if (!p->readers) r|=8;
        else if ((events&4) && p->count<sizeof(p->bytes)) r|=4;
    } else {
        if ((events&1) && p->count) r|=1;
        if (!p->writers) r|=16;
    }
    mutexUnlock(&p->mutex);
    return r;
}
int port_pipe_getfl(int fd) {
    End *e=end_of(fd);
    return e ? (e->writing ? 1 : 0)|(e->nonblock ? 04000 : 0) : -2;
}
int port_pipe_setfl(int fd,int nonblock) {
    End *e=end_of(fd);
    if (!e) return -2;
    e->nonblock=nonblock!=0;
    return 0;
}
#endif
