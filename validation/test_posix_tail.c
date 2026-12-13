/* Contrôle hôte des derniers imports libc (posix_tail.c). */
#include "posix_tail.h"
#include "final_imports.h"
#include "port_signals.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
/* Host stand-ins for the port's diagnostics and SD-card free space. */
#include <sys/statvfs.h>
void diag_thread_name(const char *name) { (void)name; }
void portFreeSpace(const char *path,struct statvfs *v) { if (statvfs(path,v)) memset(v,0,sizeof(*v)); }
static volatile int handled;
static void on_signal(int sig) { (void)sig; ++handled; }
int main(int argc,char **argv) {
    const char *dir=argc>1 ? argv[1] : "/tmp";
    char path[512]; snprintf(path,sizeof path,"%s/gn-posix-tail",dir);
    FILE *f=fopen(path,"w"); if (!f) return 2; fclose(f);
    NxLconv *l=nxLocaleConv();
    int ok=!strcmp(l->decimal_point,".") && !strcmp(l->thousands_sep,"") && l->numeric[0]==127 && l->numeric[13]==127;
    ok&=nxSetThreadName(0,"UnityMain")==0 && nxSetThreadName(0,"0123456789abcdef")==34;
    uint64_t old=1,set=1; ok&=nxThreadSigmask(0,&set,&old)==0 && old==0 && nxThreadSigmask(7,&set,NULL)==22;
    /* sigsuspend: a signal pending while blocked runs once the wait unmasks it. */
    PortAction act={0}; act.handler=on_signal; portAction(10,&act,NULL);
    uint64_t usr1=1ull<<9,none=0; nxThreadSigmask(0,&usr1,NULL); psig_raise(10);
    ok&=handled==0 && nxSigSuspend(&none)==-1 && errno==4 && handled==1;
    ok&=nxFdOpenDir(-1)==NULL && errno==9 && nxFdOpenDir(1)==NULL && errno==38;
    ok&=nxPathConf(path,3)==255 && nxPathConf(path,4)==4096 && nxPathConf(path,99)==-1 && errno==22;
    NxStatvfs v; ok&=nxStatvfs(dir,&v)==0 && v.bsize>0 && v.blocks>0;
    NxTimespec t[2]={{1000000000,0},{1500000000,(1L<<30)-2}};
    struct stat before; stat(path,&before);
    ok&=nxUtimensAt(-100,path,t,0)==0;
    struct stat after; stat(path,&after);
    ok&=after.st_atime==1000000000 && after.st_mtime==before.st_mtime;
    t[1]=(NxTimespec){1500000000,0}; ok&=nxUtimensAt(-100,path,t,0)==0 && !stat(path,&after) && after.st_mtime==1500000000;
    t[0].nsec=2000000000; ok&=nxUtimensAt(-100,path,t,0)==-1 && errno==22;
    ok&=nxFutimens(-1,NULL)==-1 && errno==9;
    unlink(path);
    printf("POSIX_TAIL_BATCH passed=%d\n",ok);
    return !ok;
}
