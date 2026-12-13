#include "player_text.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef struct Text { struct Text *next; int kind; size_t refs,length; char *bytes; } Text;
typedef struct Local { struct Local *next; Text *object; unsigned depth; } Local;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static Text *objects;
static _Thread_local Local *locals;
static _Thread_local unsigned depth;
static Text *lookup(const void *p) {
    for (Text *t=objects;t;t=t->next) if(t==p) return t;
    return NULL;
}
static int add_local(Text *t) {
    Local *l=malloc(sizeof(*l));
    if (!l) return 0;
    *l=(Local){locals,t,depth}; locals=l; ++t->refs;
    return 1;
}
static Text *create(int kind,const char *s) {
    Text *t=calloc(1,sizeof(*t));
    if (!t) return NULL;
    t->bytes=strdup(s);
    if (!t->bytes || !add_local(t)) {free(t->bytes);free(t);return NULL;}
    t->kind=kind;t->length=strlen(s);t->next=objects;objects=t;
    return t;
}
static void release(Text *t) {
    if (--t->refs) return;
    Text **link=&objects;
    while (*link!=t) link=&(*link)->next;
    *link=t->next;free(t->bytes);free(t);
}
void *pt_string(const char *s) {
    if (!s) return NULL;
    pthread_mutex_lock(&lock);Text *t=create(1,s);pthread_mutex_unlock(&lock);return t;
}
void *pt_builder(void) {
    pthread_mutex_lock(&lock);Text *t=create(2,"");pthread_mutex_unlock(&lock);return t;
}
int pt_kind(const void *p) {
    pthread_mutex_lock(&lock);Text *t=lookup(p);int k=t?t->kind:0;pthread_mutex_unlock(&lock);return k;
}
const char *pt_bytes(void *p) {
    pthread_mutex_lock(&lock);Text *t=lookup(p);
    const char *s=t && t->kind==1?t->bytes:NULL;
    pthread_mutex_unlock(&lock);return s;
}
int pt_append(void *b,void *s) {
    pthread_mutex_lock(&lock);
    Text *dst=lookup(b),*src=lookup(s);
    int ok=0;
    if (dst && dst->kind==2 && (!s || (src && src->kind==1))) {
        size_t n=src?src->length:4;
        if (n<SIZE_MAX-dst->length) {
            char *v=realloc(dst->bytes,dst->length+n+1);
            if (v) {dst->bytes=v;memcpy(v+dst->length,src?src->bytes:"null",n+1);dst->length+=n;ok=1;}
        }
    }
    pthread_mutex_unlock(&lock);return ok;
}
void *pt_snapshot(void *p) {
    pthread_mutex_lock(&lock);Text *b=lookup(p);
    Text *s=b && b->kind==2?create(1,b->bytes):NULL;
    pthread_mutex_unlock(&lock);return s;
}
int pt_push(void) {if(depth==UINT32_MAX)return -1;++depth;return 0;}
void *pt_ref(void *p,int global) {
    pthread_mutex_lock(&lock);Text *t=lookup(p);
    if(t){if(global)++t->refs;else if(!add_local(t))p=NULL;}
    pthread_mutex_unlock(&lock);return p;
}
void pt_drop(void *p,int global) {
    pthread_mutex_lock(&lock);Text *t=lookup(p);
    if(t && global)release(t);
    else if(t){
        Local **link=&locals;
        while(*link && (*link)->object!=t)link=&(*link)->next;
        if(*link){Local *l=*link;*link=l->next;free(l);release(t);}
    }
    pthread_mutex_unlock(&lock);
}
void *pt_pop(void *p) {
    if(!depth)return NULL;
    pthread_mutex_lock(&lock);
    Text *keep=lookup(p);
    if(keep)++keep->refs;
    while(locals && locals->depth==depth){Local *l=locals;locals=l->next;release(l->object);free(l);}
    --depth;
    if(keep){if(!add_local(keep))p=NULL;release(keep);}
    pthread_mutex_unlock(&lock);return p;
}
