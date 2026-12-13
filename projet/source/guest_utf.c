#include "guest_utf.h"
#include <errno.h>
#include <string.h>
_Static_assert(sizeof(wchar_t)==4 && sizeof(GState)==8,"Android LP64 text ABI");
static size_t bad(GState *s) {
    memset(s,0,sizeof(*s)); errno=EILSEQ; return (size_t)-1;
}
size_t guRead(wchar_t *out,const char *in,size_t n,GState *state) {
    static _Thread_local GState implicit;
    GState *s=state ? state : &implicit;
    if (!in) return guRead(NULL,"",1,s);
    if (!n) return (size_t)-2;
    unsigned have=0;
    while (have<4 && s->bytes[have]) ++have;
    size_t used=0;
    if (!have) { s->bytes[0]=(unsigned char)in[used++]; have=1; }
    unsigned first=s->bytes[0],need,value;
    if (first<128) { need=1; value=first; }
    else if (first>=0xc2 && first<=0xdf) { need=2; value=first&31; }
    else if (first>=0xe0 && first<=0xef) { need=3; value=first&15; }
    else if (first>=0xf0 && first<=0xf4) { need=4; value=first&7; }
    else return bad(s);
    if (have>need) return bad(s);
    for (unsigned i=1;i<need;i++) {
        if (i>=have) {
            if (used==n) return (size_t)-2;
            s->bytes[i]=(unsigned char)in[used++];
        }
        unsigned b=s->bytes[i];
        if ((b&0xc0)!=0x80 || (i==1 && ((first==0xe0 && b<0xa0) || (first==0xed && b>0x9f)
            || (first==0xf0 && b<0x90) || (first==0xf4 && b>0x8f)))) return bad(s);
        value=(value<<6)|(b&63);
    }
    memset(s,0,sizeof(*s));
    if (out) *out=(wchar_t)value;
    return value ? used : 0;
}
size_t guLen(const char *p,size_t n,GState *s) {
    static _Thread_local GState implicit;
    return guRead(NULL,p,n,s ? s : &implicit);
}
int guLegacy(wchar_t *out,const char *p,size_t n) {
    GState s={0};
    if (!p) return 0;
    size_t k=guRead(out,p,n,&s);
    if (k==(size_t)-2) { errno=EILSEQ; return -1; }
    return k==(size_t)-1 ? -1 : (int)k;
}
size_t guWrite(char *p,wchar_t wc,GState *s) {
    uint32_t v=(uint32_t)wc;
    if (s) memset(s,0,sizeof(*s));
    if (!p) return 1;
    if (v>0x10ffff || (v>=0xd800 && v<=0xdfff)) { errno=EILSEQ; return (size_t)-1; }
    if (v<128) { *p=(char)v; return 1; }
    unsigned n=v<0x800 ? 2 : v<0x10000 ? 3 : 4;
    for (unsigned i=n-1;i>0;--i) { p[i]=(char)(0x80|(v&63)); v>>=6; }
    p[0]=(char)((n==2 ? 0xc0 : n==3 ? 0xe0 : 0xf0)|v); return n;
}
size_t guReadN(wchar_t *dst,const char **src,size_t bytes,size_t cap,GState *state) {
    static _Thread_local GState implicit;
    GState *s=state ? state : &implicit, copy=*s;
    if (!dst) s=&copy;
    const char *p=*src;
    size_t count=0;
    while (bytes && (!dst || count<cap)) {
        wchar_t wc; size_t k=guRead(&wc,p,bytes,s);
        if (k==(size_t)-1) { if (dst) *src=p; return k; }
        if (k==(size_t)-2) { p+=bytes; break; }
        if (dst) dst[count]=wc;
        if (!k) { p=NULL; break; }
        ++count; p+=k; bytes-=k;
    }
    if (dst) *src=p;
    return count;
}
size_t guReadS(wchar_t *dst,const char **src,size_t cap,GState *s) {
    return guReadN(dst,src,SIZE_MAX,cap,s);
}
size_t guWriteN(char *dst,const wchar_t **src,size_t chars,size_t cap,GState *s) {
    const wchar_t *p=*src;
    size_t total=0;
    while (chars && (!dst || total<cap)) {
        char buf[4]; size_t k=guWrite(buf,*p,NULL);
        if (k==(size_t)-1) { if (dst) *src=p; return k; }
        if (dst && k>cap-total) break;
        if (dst) memcpy(dst+total,buf,k);
        if (!*p) { p=NULL; break; }
        total+=k; ++p; --chars;
    }
    if (dst) { *src=p; if (s) memset(s,0,sizeof(*s)); }
    return total;
}
int guTest(FILE *log) {
    const char *text="A\xc3\xa9\xf0\x9f\x8e\xae", *p=text;
    GState state={0}; wchar_t w[5],one;
    int ok=guRead(&one,text+3,2,&state)==(size_t)-2 &&
        guRead(&one,text+5,2,&state)==2 && one==0x1f3ae &&
        guReadS(w,&p,5,&state)==3 && !p && w[1]==0xe9 && w[2]==0x1f3ae;
    const wchar_t *q=w; char buf[12];
    ok=ok && guWriteN(buf,&q,4,sizeof(buf),&state)==7 && !q && !strcmp(buf,text)
        && guRead(&one,"\xed\xa0\x80",3,&state)==(size_t)-1;
    fprintf(log,"UTF8_BATCH passed=%d\n",ok); return ok ? 0 : 27;
}
