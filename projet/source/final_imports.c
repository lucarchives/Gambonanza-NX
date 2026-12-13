#include "final_imports.h"
#include "port_signals.h"
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#ifndef __SWITCH__
#include <sys/file.h>
#endif

_Alignas(8) unsigned char portStandardFiles[3][152];
FILE *portStream(FILE *p) {
    if (p==(FILE *)portStandardFiles[0]) return stdin;
    if (p==(FILE *)portStandardFiles[1]) return stdout;
    if (p==(FILE *)portStandardFiles[2]) return stderr;
    return p;
}

static int unsupported(void) { errno=95;return -1; }
long portTrace(int request,...) {
    (void)request; errno=1;return -1;
}
long portProcessRead(int pid,const void *local,unsigned long lc,const void *remote,unsigned long rc,unsigned long flags) {
    (void)pid;(void)local;(void)lc;(void)remote;(void)rc;
    errno=flags ? 22 : 38;return -1;
}
int portFlock(int fd,int op) {
    if (fd<0 || fcntl(fd,F_GETFD)<0) {errno=9;return -1;}
#ifdef __SWITCH__
    (void)op;
    return unsupported();
#else
    return flock(fd,op);
#endif
}

/* Handlers are delivered by port_signals.c: synchronously for raise, at the
 * target's next safe point for pthread_kill. */
static pthread_mutex_t action_lock=PTHREAD_MUTEX_INITIALIZER;
static PortAction actions[65];
int portAction(int sig,const PortAction *set,PortAction *old) {
    if (sig<=0 || sig>64 || sig==9 || sig==19) { errno=22;return -1; }
    /* Handlers are recorded for every signal: IL2CPP's Boehm GC installs
     * SIGPWR/SIGXCPU handlers at start-up and aborts if it cannot. Only
     * signals a thread raises on itself are delivered (see portRaise). */
    unsigned idx=(unsigned)sig;
    pthread_mutex_lock(&action_lock);
    PortAction previous=actions[idx];
    if (set) actions[idx]=*set;
    if (old) *old=previous;
    pthread_mutex_unlock(&action_lock);
    return 0;
}
int portSignalStack(const PortStack *set,PortStack *old) {
    if (set && set->flags!=2) return unsupported();
    if (old) *old=(PortStack){.flags=2};
    return 0;
}
int portRaise(int sig) {
    if (sig==6) abort();
    if (sig<=0 || sig>64) { errno=22; return -1; }
    return psig_raise(sig);
}
int checkFinalImports(FILE *log) {
    int fd[2];
    if (portPipe(fd)) return 31;
    char c=0;
    int ok=write(fd[1],"U",1)==1 && read(fd[0],&c,1)==1 && c=='U';
    close(fd[1]);
    ok=ok && read(fd[0],&c,1)==0;
    close(fd[0]);
    PortAction previous,ignore={.handler=(void (*)(int))(uintptr_t)1};
    if (portAction(10,&ignore,&previous)) return 31;
    ok=ok && !portRaise(10);
    portAction(10,&previous,NULL);
    ok=ok && portStream((FILE *)portStandardFiles[2])==stderr && portTrace(0)==-1 && errno==1;
    fprintf(log,"FINAL_IMPORTS pipe_signal_stdio_policy=%d\n",ok);
    return ok ? 0 : 31;
}
