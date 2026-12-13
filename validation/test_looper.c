#include "mobile_loop.h"
#include <stdio.h>
#include <unistd.h>
#include <poll.h>
int portPoll(struct pollfd *g,unsigned n,int ms){ /* host: Android bits == POLLIN 1, POLLOUT 4 on mac */ return poll(g,n,ms); }
static int hits; static int cb(int fd,int ev,void *d){ char c; read(fd,&c,1); ++hits; (void)ev;(void)d; return 1; }
static int frames; static void fr(int64_t t,void *d){ (void)t;(void)d; ++frames; }
int main(void){ MobileLoop *l=ALooper_prepare(0); int p[2]; pipe(p);
 ALooper_addFd(l,p[0],0,1,cb,NULL); write(p[1],"x",1);
 int r=ALooper_pollOnce(0,NULL,NULL,NULL);
 AChoreographer_postFrameCallback64(AChoreographer_getInstance(),fr,NULL);
 int r2=ALooper_pollOnce(100,NULL,NULL,NULL);
 printf("LOOPER forThread=%d pipe_cb=%d r=%d frame=%d r2=%d passed=%d\n",ALooper_forThread()==l,hits,r,frames,r2,ALooper_forThread()==l&&hits==1&&r==-2&&frames==1&&r2==-2); }
