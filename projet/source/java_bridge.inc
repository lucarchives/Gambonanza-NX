/* Minimal Java runtime for Unity's engine-side proxies (bitter/jnibridge).
 *
 * Unity's C++ builds Java interface proxies with JNIBridge.newInterfaceProxy
 * (ptr, Class[]) and expects Java to call them back through the registered
 * native JNIBridge.invoke(ptr, Class, Method, Object[]). It posts a Message to
 * a Handler on a HandlerThread, then waits for handleMessage: with no Java,
 * the main thread waited forever (0.48). Here one "Java thread" runs the
 * Handler messages, Runnables and Choreographer frame callbacks. Included by
 * relocate.c, whose JNI tables it uses. */
#include <pthread.h>
#include <time.h>
#include "port_threads.h"

static void *instance_method_id(void *e,void *clazz,const char *name,const char *sig);
/* Arguments of a stub call, decoded from its signature: o[i] for objects,
 * v[i] for primitives, by position. */
typedef struct { void *o[6]; int64_t v[6]; int n; } BArgs;
static void bargs_v(const char *sig,va_list ap,BArgs *b) {
    memset(b,0,sizeof(*b));
    va_list a; va_copy(a,ap);
    const char *p=sig && sig[0]=='(' ? sig+1 : "";
    while (*p && *p!=')' && b->n<6) {
        int i=b->n++;
        char c=*p;
        if (c=='L' || c=='[') {
            while (*p=='[') ++p;
            if (*p=='L') { while (*p && *p!=';') ++p; }
            if (*p) ++p;
            b->o[i]=va_arg(a,void *);
        } else {
            ++p;
            if (c=='J') b->v[i]=va_arg(a,int64_t);
            else if (c=='F' || c=='D') { double d=va_arg(a,double); memcpy(&b->v[i],&d,8); }
            else b->v[i]=va_arg(a,int);
        }
    }
    va_end(a);
}
static void bargs_a(const char *sig,const PlayerValue *args,BArgs *b) {
    memset(b,0,sizeof(*b));
    const char *p=sig && sig[0]=='(' ? sig+1 : "";
    while (args && *p && *p!=')' && b->n<6) {
        int i=b->n++;
        char c=*p;
        if (c=='L' || c=='[') {
            while (*p=='[') ++p;
            if (*p=='L') { while (*p && *p!=';') ++p; }
            if (*p) ++p;
            b->o[i]=args[i].object;
        } else {
            ++p;
            if (c=='F') { float f; memcpy(&f,&args[i].wide,4); double d=f; memcpy(&b->v[i],&d,8); }
            else if (c=='D') b->v[i]=args[i].wide;
            else b->v[i]=c=='J' ? args[i].wide : (int64_t)(int32_t)args[i].wide;
        }
    }
}
/* Classes this module answers for; other calls skip the decoding. */
static int bridge_member(StubMember *m) {
    return m && (!strcmp(m->owner,"bitter/jnibridge/JNIBridge") || !strcmp(m->owner,"android/os/Handler") ||
        !strcmp(m->owner,"android/os/Message") || !strcmp(m->owner,"android/view/Choreographer") ||
        !strcmp(m->owner,"java/lang/Long") || !strcmp(m->owner,"java/lang/Number"));
}
static void *player_method(const char *owner,const char *name,const char *sig);

typedef struct { int64_t ptr; void *iface[4]; int count; int live; } BridgeProxy;
typedef struct { void *callback; int live; } BridgeHandler;
typedef struct { BridgeHandler *handler; int what, arg1, arg2; void *obj; } BridgeMessage;
typedef struct { int64_t value; } BridgeLong;
static BridgeProxy bridge_proxies[128];
static BridgeHandler bridge_handlers[64];
static BridgeMessage bridge_messages[256];
static BridgeLong bridge_longs[64];
static unsigned bridge_proxy_next, bridge_handler_next, bridge_message_next, bridge_long_next;
static char bridge_choreographer;
static pthread_mutex_t bridge_lock=PTHREAD_MUTEX_INITIALIZER;

#define BRIDGE_IN(table,p) ((char *)(p)>=(char *)(table) && (char *)(p)<(char *)((table)+sizeof(table)/sizeof(*(table))))
static BridgeProxy *bridge_proxy(void *p) { return BRIDGE_IN(bridge_proxies,p) && ((BridgeProxy *)p)->live ? p : NULL; }
static BridgeHandler *bridge_handler(void *p) { return BRIDGE_IN(bridge_handlers,p) && ((BridgeHandler *)p)->live ? p : NULL; }
static BridgeMessage *bridge_message(void *p) { return BRIDGE_IN(bridge_messages,p) ? p : NULL; }
static BridgeLong *bridge_long(void *p) { return BRIDGE_IN(bridge_longs,p) ? p : NULL; }

static void *bridge_class(void *object) {
    BridgeProxy *p=bridge_proxy(object);
    if (p) return p->count ? p->iface[0] : stub_class("java/lang/Object");
    if (bridge_handler(object)) return stub_class("android/os/Handler");
    if (bridge_message(object)) return stub_class("android/os/Message");
    if (bridge_long(object)) return stub_class("java/lang/Long");
    if (object==&bridge_choreographer) return stub_class("android/view/Choreographer");
    return NULL;
}
static void *bridge_new_proxy(int64_t ptr,void *classes) {
    pthread_mutex_lock(&bridge_lock);
    BridgeProxy *p=bridge_proxies+bridge_proxy_next++%(sizeof(bridge_proxies)/sizeof(*bridge_proxies));
    memset(p,0,sizeof(*p));
    p->ptr=ptr; p->live=1;
    JArray *a=array_of(classes);
    if (a && a->type=='L') for (int i=0;i<a->len && p->count<4;++i) p->iface[p->count++]=((void **)a->data)[i];
    pthread_mutex_unlock(&bridge_lock);
    fprintf(trace,"JAVA_PROXY_NEW ptr=0x%llx first=%s count=%d\n",(unsigned long long)ptr,
            p->count && type_name(p->iface[0]) ? type_name(p->iface[0]) : "?",p->count);
    diag_flush(trace);
    return p;
}
static void *bridge_new_handler(void *callback) {
    pthread_mutex_lock(&bridge_lock);
    BridgeHandler *h=bridge_handlers+bridge_handler_next++%(sizeof(bridge_handlers)/sizeof(*bridge_handlers));
    h->callback=callback; h->live=1;
    pthread_mutex_unlock(&bridge_lock);
    fprintf(trace,"JAVA_HANDLER_NEW callback=%s\n",bridge_proxy(callback) ? "proxy" : callback ? "object" : "none");
    return h;
}
static void *bridge_new_message(BridgeHandler *h,int what,void *obj) {
    pthread_mutex_lock(&bridge_lock);
    BridgeMessage *m=bridge_messages+bridge_message_next++%(sizeof(bridge_messages)/sizeof(*bridge_messages));
    *m=(BridgeMessage){h,what,0,0,obj};
    pthread_mutex_unlock(&bridge_lock);
    return m;
}
static void *bridge_box_long(int64_t v) {
    pthread_mutex_lock(&bridge_lock);
    BridgeLong *b=bridge_longs+bridge_long_next++%(sizeof(bridge_longs)/sizeof(*bridge_longs));
    b->value=v;
    pthread_mutex_unlock(&bridge_lock);
    return b;
}

/* ---- the Java thread ---- */
enum { TASK_MESSAGE=1, TASK_FRAME=2, TASK_RUN=3 };
typedef struct BridgeTask { int64_t due; int kind; void *target; void *arg; struct BridgeTask *next; } BridgeTask;
static BridgeTask *bridge_tasks;
static pthread_cond_t bridge_wake=PTHREAD_COND_INITIALIZER;
static int bridge_started;
static int64_t bridge_now(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (int64_t)t.tv_sec*1000000000+t.tv_nsec;
}
static void bridge_dispatch(BridgeTask *t) {
    static void *(*invoke)(void *,void *,int64_t,void *,void *,void *);
    if (!invoke) invoke=player_method("bitter/jnibridge/JNIBridge","invoke",
        "(JLjava/lang/Class;Ljava/lang/reflect/Method;[Ljava/lang/Object;)Ljava/lang/Object;");
    BridgeProxy *p=bridge_proxy(t->target);
    const char *iface,*name,*sig; void *arg;
    if (t->kind==TASK_MESSAGE) {
        BridgeMessage *m=t->arg;
        iface="android/os/Handler$Callback"; name="handleMessage"; sig="(Landroid/os/Message;)Z"; arg=m;
    } else if (t->kind==TASK_FRAME) {
        iface="android/view/Choreographer$FrameCallback"; name="doFrame"; sig="(J)V"; arg=bridge_box_long(bridge_now());
    } else {
        iface="java/lang/Runnable"; name="run"; sig="()V"; arg=NULL;
    }
    static unsigned logged;
    if (logged++<24) {
        fprintf(trace,"JAVA_DISPATCH %s.%s target=%s invoke=%d\n",iface,name,p ? "proxy" : "other",invoke!=NULL);
        diag_flush(trace);
    }
    if (!p || !invoke) return;
    void *cls=stub_class(iface);
    void *method=instance_method_id((void *)&env,cls,name,sig);
    void *args=new_array('L',arg ? 1 : 0);
    if (args && arg) ((void **)((JArray *)args)->data)[0]=arg;
    invoke((void *)&env,stub_class("bitter/jnibridge/JNIBridge"),p->ptr,cls,method,args);
    if (args) array_free(args,0);
}
static void *bridge_thread(void *unused) {
    (void)unused;
    /* A Java thread has a Looper: Unity code run here may ask for it. */
    ALooper_prepare(0);
    pthread_mutex_lock(&bridge_lock);
    for (;;) {
        int64_t now=bridge_now();
        BridgeTask **best=NULL;
        for (BridgeTask **q=&bridge_tasks;*q;q=&(*q)->next)
            if (!best || (*q)->due<(*best)->due) best=q;
        if (best && (*best)->due<=now) {
            BridgeTask *t=*best; *best=t->next;
            pthread_mutex_unlock(&bridge_lock);
            bridge_dispatch(t);
            free(t);
            pthread_mutex_lock(&bridge_lock);
            continue;
        }
        pthread_mutex_unlock(&bridge_lock);
        psig_safepoint();   /* Boehm's stop-the-world reaches this thread here */
        /* Native loopers on this thread (rare) get serviced too. */
        ALooper_pollOnce(0,NULL,NULL,NULL);
        pthread_mutex_lock(&bridge_lock);
        int64_t wait=best ? (*best)->due-bridge_now() : 4000000;
        if (wait>4000000) wait=4000000;
        if (wait>0) {
            struct timespec until; clock_gettime(CLOCK_MONOTONIC,&until);
            /* pthread_cond_timedwait uses CLOCK_REALTIME by default. */
            struct timespec real; clock_gettime(CLOCK_REALTIME,&real);
            real.tv_nsec+=wait%1000000000; real.tv_sec+=wait/1000000000+real.tv_nsec/1000000000; real.tv_nsec%=1000000000;
            (void)until;
            pthread_cond_timedwait(&bridge_wake,&bridge_lock,&real);
        }
    }
    return NULL;
}
static void bridge_post(int kind,void *target,void *arg,int64_t delay_ns) {
    BridgeTask *t=malloc(sizeof(*t));
    if (!t) return;
    int64_t now=bridge_now();
    if (kind==TASK_FRAME) {
        /* Next 60 Hz vsync boundary, like Choreographer. */
        const int64_t period=16666667;
        int64_t due=(now/period+1)*period;
        t->due=due+delay_ns;
    } else t->due=now+delay_ns;
    t->kind=kind; t->target=target; t->arg=arg;
    pthread_mutex_lock(&bridge_lock);
    t->next=bridge_tasks; bridge_tasks=t;
    if (!bridge_started) {
        bridge_started=1;
        PortAttr attr={0}; attr.size=1<<20;
        uintptr_t id;
        int rc=portCreate(&id,&attr,bridge_thread,NULL);
        fprintf(trace,"JAVA_THREAD_START rc=%d\n",rc);
        diag_flush(trace);
        if (rc) bridge_started=0;
    }
    pthread_cond_signal(&bridge_wake);
    pthread_mutex_unlock(&bridge_lock);
}
static void bridge_send(BridgeMessage *m,int64_t delay_ns) {
    if (!m || !m->handler) return;
    bridge_post(TASK_MESSAGE,m->handler->callback,m,delay_ns);
}

/* ---- JNI entry points used by relocate.c ---- */
/* Object-returning static calls: newInterfaceProxy, Choreographer.getInstance. */
static int bridge_static_object(StubMember *m,const BArgs *b,void **out) {
    if (!m) return 0;
    if (!strcmp(m->name,"newInterfaceProxy") && !strcmp(m->owner,"bitter/jnibridge/JNIBridge")) {
        *out=bridge_new_proxy(b->v[0],b->o[1]); return 1;
    }
    if (!strcmp(m->owner,"android/view/Choreographer") && !strcmp(m->name,"getInstance")) {
        *out=&bridge_choreographer; return 1;
    }
    if (!strcmp(m->owner,"java/lang/Long") && !strcmp(m->name,"valueOf")) { *out=bridge_box_long(b->v[0]); return 1; }
    return 0;
}
/* Handler(Looper[, Callback]) constructors. */
static int bridge_construct(StubMember *m,const BArgs *b,void **out) {
    if (!m || strcmp(m->name,"<init>")) return 0;
    if (!strcmp(m->owner,"android/os/Handler")) {
        void *cb=NULL;
        for (int i=0;i<b->n;++i) if (bridge_proxy(b->o[i])) cb=b->o[i];
        *out=bridge_new_handler(cb); return 1;
    }
    if (!strcmp(m->owner,"java/lang/Long")) { *out=bridge_box_long(b->v[0]); return 1; }
    return 0;
}
/* Object-returning instance calls: obtainMessage. */
static int bridge_object_call(void *obj,StubMember *m,const BArgs *b,void **out) {
    BridgeHandler *h=bridge_handler(obj);
    if (!m) return 0;
    if (h && !strcmp(m->name,"obtainMessage")) {
        BridgeMessage *msg=bridge_new_message(h,b->n ? (int)b->v[0] : 0,NULL);
        if (b->n==2) msg->obj=b->o[1];
        if (b->n>=3) { msg->arg1=(int)b->v[1]; msg->arg2=(int)b->v[2]; if (b->n==4) msg->obj=b->o[3]; }
        *out=msg; return 1;
    }
    if (!strcmp(m->owner,"android/os/Message") && !strcmp(m->name,"obtain")) {
        BridgeMessage *msg=bridge_new_message(b->n ? bridge_handler(b->o[0]) : NULL,b->n>1 ? (int)b->v[1] : 0,NULL);
        *out=msg; return 1;
    }
    return 0;
}
/* void / boolean instance calls. a0 is the first argument as an object, a1 the
 * second as a wide value. Returns 1 when handled. */
static int bridge_call(void *obj,StubMember *m,const BArgs *b,int64_t *result) {
    if (!m) return 0;
    void *a0=b->o[0]; int64_t a1=b->n>1 ? b->v[1] : 0;
    *result=0;
    BridgeMessage *msg=bridge_message(obj);
    BridgeHandler *h=bridge_handler(obj);
    if (msg && !strcmp(m->name,"sendToTarget")) { bridge_send(msg,0); return 1; }
    if (h && (!strcmp(m->name,"sendMessage") || !strcmp(m->name,"sendMessageAtFrontOfQueue"))) {
        BridgeMessage *mm=bridge_message(a0); if (mm) { mm->handler=h; bridge_send(mm,0); }
        *result=1; return 1;
    }
    if (h && !strcmp(m->name,"sendEmptyMessage")) { bridge_send(bridge_new_message(h,(int)b->v[0],NULL),0); *result=1; return 1; }
    if (h && !strcmp(m->name,"sendEmptyMessageDelayed")) { bridge_send(bridge_new_message(h,(int)b->v[0],NULL),a1*1000000); *result=1; return 1; }
    if (h && !strcmp(m->name,"getLooper")) return 0;
    if (h && !strcmp(m->name,"sendMessageDelayed")) {
        BridgeMessage *mm=bridge_message(a0); if (mm) { mm->handler=h; bridge_send(mm,a1*1000000); }
        *result=1; return 1;
    }
    if (h && (!strcmp(m->name,"post") || !strcmp(m->name,"postAtFrontOfQueue"))) { bridge_post(TASK_RUN,a0,NULL,0); *result=1; return 1; }
    if (h && !strcmp(m->name,"postDelayed")) { bridge_post(TASK_RUN,a0,NULL,a1*1000000); *result=1; return 1; }
    if (h && (!strcmp(m->name,"removeMessages") || !strcmp(m->name,"removeCallbacks") ||
              !strcmp(m->name,"removeCallbacksAndMessages"))) return 1;
    if (obj==&bridge_choreographer) {
        if (!strcmp(m->name,"postFrameCallback")) { bridge_post(TASK_FRAME,a0,NULL,0); return 1; }
        if (!strcmp(m->name,"postFrameCallbackDelayed")) { bridge_post(TASK_FRAME,a0,NULL,a1*1000000); return 1; }
        if (!strcmp(m->name,"removeFrameCallback")) return 1;
    }
    if (bridge_long(obj) && (!strcmp(m->name,"longValue") || !strcmp(m->name,"intValue"))) {
        *result=bridge_long(obj)->value; return 1;
    }
    return 0;
}
static int bridge_int_field(void *obj,StubMember *m,int64_t *out) {
    BridgeMessage *msg=bridge_message(obj);
    if (!msg || !m) return 0;
    if (!strcmp(m->name,"what")) { *out=msg->what; return 1; }
    if (!strcmp(m->name,"arg1")) { *out=msg->arg1; return 1; }
    if (!strcmp(m->name,"arg2")) { *out=msg->arg2; return 1; }
    return 0;
}
static int bridge_object_field(void *obj,StubMember *m,void **out) {
    BridgeMessage *msg=bridge_message(obj);
    if (!msg || !m || strcmp(m->name,"obj")) return 0;
    *out=msg->obj; return 1;
}
