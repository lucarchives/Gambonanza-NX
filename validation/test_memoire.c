/* Contrôle hôte de la couche mmap (port_memory.c), avec les constantes Linux du jeu. */
#include "port_memory.h"
#include "diag.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
long portSyscall(long n,...) { (void)n; errno=38; return -1; }
ssize_t guest_read_at(int fd,void *buf,size_t n,off_t off) { (void)fd; if (off>=8) return 0; size_t k=n>(size_t)(8-off)?(size_t)(8-off):n; memset(buf,(int)(unsigned char)70,k); return (ssize_t)k; }
#define FAIL(x) ((void *)-1==(x))
int main(void) {
    diag_start(stdout,0);
    int ok=1;
    /* Baselib : réserve alignée (PROT_NONE), coupe tête et queue, commit, décommit. */
    size_t big=0x400000, align=0x100000;
    unsigned char *r=portMmap(NULL,big+align,0,0x2|0x20|0x4000,-1,0);
    ok&=!FAIL(r);
    unsigned char *a=(unsigned char *)(((uintptr_t)r+align-1)&~(uintptr_t)(align-1));
    if (a>r) ok&=portMunmap(r,(size_t)(a-r))==0;
    if (a+big<r+big+align) ok&=portMunmap(a+big,(size_t)(r+big+align-(a+big)))==0;
    ok&=portProtect(a,0x2000,3)==0;
    a[0]=7; a[0x1fff]=9;
    ok&=portAdvise(a,0x1000,4)==0;
    ok&=portProtect(a+0x1000,0x1000,0)==0 && portProtect(a+0x1000,0x1000,3)==0;
    /* MAP_FIXED dans une zone possédée : remise à zéro. */
    a[0x1800]=5;
    ok&=portMmap(a+0x1000,0x1000,3,0x2|0x20|0x10,-1,0)==a+0x1000 && a[0x1800]==0;
    /* MAP_FIXED hors zone, FIXED_NOREPLACE, exec, drapeaux inconnus : refus propres. */
    static char outside[0x2000] __attribute__((aligned(4096)));
    ok&=FAIL(portMmap(outside,0x1000,3,0x2|0x20|0x10,-1,0)) && errno==12;
    ok&=FAIL(portMmap(a,0x1000,3,0x2|0x20|0x100000,-1,0)) && errno==17;
    ok&=FAIL(portMmap(NULL,0x1000,7,0x2|0x20,-1,0)) && errno==13;
    ok&=FAIL(portMmap(NULL,0x1000,3,0x2|0x20|0x40000000,-1,0)) && errno==22;
    /* Trou au milieu puis libération complète. */
    size_t before=portMappedBytes();
    ok&=portMunmap(a+0x100000,0x1000)==0 && portMappedBytes()==before;
    ok&=portMunmap(a,big)==0 && portMappedBytes()==before-(big+align);
    /* munmap d'une zone non projetée : succès comme sous Linux. */
    ok&=portMunmap(outside,0x1000)==0;
    /* Projection de fichier privée. */
    unsigned char *f=portMmap(NULL,0x1000,1,0x2,3,0);
    ok&=!FAIL(f) && f[0]=='F' && f[8]==0;
    ok&=portMunmap(f,0x1000)==0 && portMappedBytes()==0;
    ok&=portAdvise(outside,0x1000,4)==-1 && errno==12;
    printf("MEMORY_LAYER passed=%d\n",ok);
    return !ok;
}
