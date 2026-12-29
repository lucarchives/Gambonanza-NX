/* Switch touch screen and Joy-Con delivered to Unity as Android input.
 * Unity's UnityPlayer.nativeInjectEvent(InputEvent,int) reads each event
 * back through JNI getters; this file models those MotionEvent, KeyEvent
 * and InputDevice objects. Included by relocate.c (Switch only). */

enum { ACT_DOWN=0, ACT_UP=1, ACT_MOVE=2, ACT_POINTER_DOWN=5, ACT_POINTER_UP=6 };
enum { SRC_TOUCH=0x1002, SRC_GAMEPAD=0x401, SRC_JOYSTICK=0x01000010 };
enum { DEV_TOUCH=1, DEV_PAD=2, MAX_POINTERS=10, AXIS_COUNT=48 };

typedef struct {
    int kind; /* 1 MotionEvent, 2 KeyEvent */
    int action, index, count, source, device, keycode;
    int64_t down_ms, time_ms;
    int ids[MAX_POINTERS];
    float x[MAX_POINTERS], y[MAX_POINTERS];
    float axis[AXIS_COUNT];
} FakeEvent;
typedef struct { int id, sources; const char *name; } FakeDevice;

enum { FAKE_EVENTS=256 };
/* Unity copies each MotionEvent with MotionEvent.obtain() and reads the
 * copy later on its own thread: the ring keeps a few seconds of events. */
static FakeEvent fake_events[FAKE_EVENTS];
static atomic_uint fake_next;
static FakeDevice fake_devices[2]={{DEV_TOUCH,SRC_TOUCH,"Nintendo Switch touch screen"},
                                   {DEV_PAD,SRC_GAMEPAD|SRC_JOYSTICK,"Nintendo Switch Controller"}};
static char input_static_get_device, input_static_obtain, input_static_device_ids;

typedef struct { const char *name; unsigned char nargs; char ret; } InputMethod;
static const InputMethod input_methods[]={
    {"getPointerCount",0,'I'},{"getAction",0,'I'},{"getActionMasked",0,'I'},{"getActionIndex",0,'I'},
    {"getPointerId",1,'I'},{"getToolType",1,'I'},{"findPointerIndex",1,'I'},
    {"getX",0,'F'},{"getX",1,'F'},{"getY",0,'F'},{"getY",1,'F'},
    {"getRawX",0,'F'},{"getRawY",0,'F'},{"getRawX",1,'F'},{"getRawY",1,'F'},
    {"getPressure",0,'F'},{"getPressure",1,'F'},{"getSize",0,'F'},{"getSize",1,'F'},
    {"getTouchMajor",1,'F'},{"getTouchMinor",1,'F'},{"getToolMajor",1,'F'},{"getToolMinor",1,'F'},
    {"getOrientation",1,'F'},{"getAxisValue",1,'F'},{"getAxisValue",2,'F'},
    {"getHistorySize",0,'I'},{"getHistoricalX",1,'F'},{"getHistoricalY",1,'F'},
    {"getHistoricalX",2,'F'},{"getHistoricalY",2,'F'},{"getHistoricalPressure",2,'F'},
    {"getHistoricalAxisValue",2,'F'},{"getHistoricalAxisValue",3,'F'},
    {"getHistoricalEventTime",1,'J'},{"getEventTime",0,'J'},{"getDownTime",0,'J'},
    {"getSource",0,'I'},{"getDeviceId",0,'I'},{"getButtonState",0,'I'},{"getMetaState",0,'I'},
    {"getFlags",0,'I'},{"getEdgeFlags",0,'I'},{"getDisplayId",0,'I'},{"isFromSource",1,'Z'},
    {"getKeyCode",0,'I'},{"getRepeatCount",0,'I'},{"getScanCode",0,'I'},
    {"getUnicodeChar",0,'I'},{"getUnicodeChar",1,'I'},{"isCanceled",0,'Z'},{"isLongPress",0,'Z'},
    {"getDevice",0,'L'},
    /* android.view.InputDevice */
    {"getId",0,'I'},{"getName",0,'L'},{"getSources",0,'I'},{"supportsSource",1,'Z'},
    {"getVendorId",0,'I'},{"getProductId",0,'I'},{"getControllerNumber",0,'I'},
    {"getDescriptor",0,'L'},{"isVirtual",0,'Z'},{"isExternal",0,'Z'},{"isEnabled",0,'Z'},
    {"getKeyboardType",0,'I'},{"getMotionRange",1,'L'},{"getMotionRange",2,'L'},
};
#define INPUT_METHOD_COUNT (sizeof(input_methods)/sizeof(*input_methods))

static int input_class(void *cls) {
    return cls==&input_event_class || cls==&motion_class || cls==&key_class || cls==&input_device_class;
}
static const InputMethod *input_method(void *id) {
    const InputMethod *m=id;
    return m>=input_methods && m<input_methods+INPUT_METHOD_COUNT ? m : NULL;
}
static FakeEvent *fake_event(void *obj) {
    FakeEvent *e=obj;
    return e>=fake_events && e<fake_events+FAKE_EVENTS ? e : NULL;
}
static FakeDevice *fake_device(void *obj) {
    FakeDevice *d=obj;
    return d>=fake_devices && d<fake_devices+2 ? d : NULL;
}
/* Parameter count and return kind of a JNI method signature. */
static int parse_signature(const char *sig,char *ret) {
    if (!sig || *sig!='(') return -1;
    int n=0;
    const char *p=sig+1;
    while (*p && *p!=')') {
        while (*p=='[') ++p;
        if (*p=='L') { p=strchr(p,';'); if (!p) return -1; }
        if (!*p) return -1;
        ++p; ++n;
    }
    if (*p!=')') return -1;
    *ret=p[1]=='[' ? 'L' : p[1];
    return n;
}
static void *input_method_id(void *cls,const char *name,const char *sig) {
    if (!input_class(cls) || !name) return NULL;
    char ret=0;
    int n=parse_signature(sig,&ret);
    for (size_t i=0;i<INPUT_METHOD_COUNT;++i)
        if (input_methods[i].nargs==n && input_methods[i].ret==ret && !strcmp(input_methods[i].name,name))
            return (void *)(input_methods+i);
    return NULL;
}
static void *input_static_method_id(void *cls,const char *name,const char *sig) {
    if (cls==&input_device_class && name && sig && !strcmp(name,"getDevice") &&
        !strcmp(sig,"(I)Landroid/view/InputDevice;")) return &input_static_get_device;
    if (cls==&input_device_class && name && sig && !strcmp(name,"getDeviceIds") && !strcmp(sig,"()[I"))
        return &input_static_device_ids;
    if ((cls==&motion_class || cls==&key_class) && name && sig && !strcmp(name,"obtain") &&
        (!strcmp(sig,"(Landroid/view/MotionEvent;)Landroid/view/MotionEvent;") ||
         !strcmp(sig,"(Landroid/view/KeyEvent;)Landroid/view/KeyEvent;"))) return &input_static_obtain;
    return NULL;
}
static void *device_by_id(int id) {
    for (int i=0;i<2;++i) if (fake_devices[i].id==id) return fake_devices+i;
    return NULL;
}
static int pointer_arg(const FakeEvent *e,const InputMethod *m,const int *a,int pos) {
    int i=m->nargs>pos ? a[pos] : 0;
    return i>=0 && i<e->count ? i : 0;
}
/* Integer-like results (I, J, Z); floats are written to *real. */
static int64_t input_value(void *obj,const InputMethod *m,const int *a,double *real) {
    *real=0;
    const char *n=m->name;
    FakeDevice *d=fake_device(obj);
    if (d) {
        if (!strcmp(n,"getId")) return d->id;
        if (!strcmp(n,"getSources")) return d->sources;
        if (!strcmp(n,"supportsSource")) return (d->sources & a[0])==a[0];
        if (!strcmp(n,"getVendorId")) return 0x057e;
        if (!strcmp(n,"getProductId")) return d->id==DEV_PAD ? 0x2008 : 0;
        if (!strcmp(n,"getControllerNumber")) return d->id==DEV_PAD ? 1 : 0;
        if (!strcmp(n,"isEnabled")) return 1;
        if (!strcmp(n,"isExternal")) return 0;
        if (!strcmp(n,"getKeyboardType")) return 0;
        return 0;
    }
    FakeEvent *e=fake_event(obj);
    if (!e) return 0;
    if (!strcmp(n,"getPointerCount")) return e->count;
    if (!strcmp(n,"getActionMasked")) return e->action;
    if (!strcmp(n,"getActionIndex")) return e->index;
    if (!strcmp(n,"getAction")) return e->kind==1 ? (e->action | (e->index<<8)) : e->action;
    if (!strcmp(n,"getPointerId")) return e->ids[pointer_arg(e,m,a,0)];
    if (!strcmp(n,"findPointerIndex")) {
        for (int i=0;i<e->count;++i) if (e->ids[i]==a[0]) return i;
        return -1;
    }
    if (!strcmp(n,"getToolType")) return 1; /* TOOL_TYPE_FINGER */
    if (!strcmp(n,"getEventTime") || !strcmp(n,"getHistoricalEventTime")) return e->time_ms;
    if (!strcmp(n,"getDownTime")) return e->down_ms;
    if (!strcmp(n,"getSource")) return e->source;
    if (!strcmp(n,"isFromSource")) return (e->source & a[0])==a[0];
    if (!strcmp(n,"getDeviceId")) return e->device;
    if (!strcmp(n,"getKeyCode")) return e->keycode;
    if (!strcmp(n,"getHistorySize") || !strcmp(n,"getRepeatCount") || !strcmp(n,"getDisplayId")) return 0;
    if (!strcmp(n,"getX") || !strcmp(n,"getRawX") || !strcmp(n,"getHistoricalX")) {
        *real=e->x[pointer_arg(e,m,a,0)]; return 0;
    }
    if (!strcmp(n,"getY") || !strcmp(n,"getRawY") || !strcmp(n,"getHistoricalY")) {
        *real=e->y[pointer_arg(e,m,a,0)]; return 0;
    }
    if (!strcmp(n,"getPressure") || !strcmp(n,"getHistoricalPressure")) { *real=e->kind==1 ? 1.0 : 0; return 0; }
    if (!strcmp(n,"getSize")) { *real=0.1; return 0; }
    if (!strncmp(n,"getTouch",8) || !strncmp(n,"getTool",7)) { *real=24; return 0; }
    if (!strcmp(n,"getAxisValue") || !strcmp(n,"getHistoricalAxisValue")) {
        int axis=a[0];
        if (e->kind==1 && e->source==SRC_TOUCH) {
            int p=pointer_arg(e,m,a,1);
            *real=axis==0 ? e->x[p] : axis==1 ? e->y[p] : axis==2 ? 1.0 : 0;
        } else if (axis>=0 && axis<AXIS_COUNT) *real=e->axis[axis];
        return 0;
    }
    return 0;
}
/* InputDevice.getMotionRanges(): Unity's Input System builds a gamepad's
 * axes from this list. Without it the sticks had no axis and were ignored
 * (the D-pad and buttons, sent as keys, worked). */
typedef struct { int axis, source; float min, max, flat; } FakeRange;
enum { AXIS_X=0, AXIS_Y=1, AXIS_Z=11, AXIS_RZ=14 };
static const FakeRange pad_ranges[]={
    {AXIS_X,SRC_JOYSTICK,-1,1,0.12f},{AXIS_Y,SRC_JOYSTICK,-1,1,0.12f},
    {AXIS_Z,SRC_JOYSTICK,-1,1,0.12f},{AXIS_RZ,SRC_JOYSTICK,-1,1,0.12f},
};
static const FakeRange touch_ranges[]={{AXIS_X,SRC_TOUCH,0,1279,0},{AXIS_Y,SRC_TOUCH,0,719,0}};
static char pad_range_list, touch_range_list;
typedef struct { const FakeRange *at, *end; } RangeIter;
static RangeIter range_iters[16];
static atomic_uint range_iter_next;
#define COUNT_OF(a) (sizeof(a)/sizeof(*(a)))
static const FakeRange *fake_range(void *obj) {
    const FakeRange *r=obj;
    if (r>=pad_ranges && r<pad_ranges+COUNT_OF(pad_ranges)) return r;
    if (r>=touch_ranges && r<touch_ranges+COUNT_OF(touch_ranges)) return r;
    return NULL;
}
static RangeIter *range_iter(void *obj) {
    RangeIter *i=obj;
    return i>=range_iters && i<range_iters+COUNT_OF(range_iters) ? i : NULL;
}
static int range_list(void *obj,const FakeRange **first,size_t *n) {
    if (obj==&pad_range_list) { *first=pad_ranges; *n=COUNT_OF(pad_ranges); return 1; }
    if (obj==&touch_range_list) { *first=touch_ranges; *n=COUNT_OF(touch_ranges); return 1; }
    return 0;
}
/* Object results of the List / Iterator / InputDevice members above. */
static void *range_object(void *obj,const char *name) {
    FakeDevice *d=fake_device(obj);
    const FakeRange *first; size_t n;
    if (d && !strcmp(name,"getMotionRanges")) return d->id==DEV_PAD ? &pad_range_list : &touch_range_list;
    if (range_list(obj,&first,&n) && !strcmp(name,"iterator")) {
        RangeIter *it=range_iters+(atomic_fetch_add(&range_iter_next,1)%COUNT_OF(range_iters));
        it->at=first; it->end=first+n;
        return it;
    }
    RangeIter *it=range_iter(obj);
    if (it && !strcmp(name,"next")) return it->at<it->end ? (void *)(it->at++) : NULL;
    return NULL;
}
static int range_scalar(void *obj,const char *name,int64_t *out,double *real) {
    const FakeRange *first; size_t n;
    RangeIter *it=range_iter(obj);
    if (it && !strcmp(name,"hasNext")) { *out=it->at<it->end; return 1; }
    if (range_list(obj,&first,&n)) {
        if (!strcmp(name,"size")) { *out=(int64_t)n; return 1; }
        if (!strcmp(name,"isEmpty")) { *out=0; return 1; }
    }
    const FakeRange *r=fake_range(obj);
    if (!r) return 0;
    if (!strcmp(name,"getAxis")) { *out=r->axis; return 1; }
    if (!strcmp(name,"getSource")) { *out=r->source; return 1; }
    if (!strcmp(name,"isFromSource")) { *out=1; return 1; }
    double v=!strcmp(name,"getMin") ? r->min : !strcmp(name,"getMax") ? r->max :
             !strcmp(name,"getRange") ? r->max-r->min : !strcmp(name,"getFlat") ? r->flat :
             !strcmp(name,"getFuzz") ? 0 : !strcmp(name,"getResolution") ? 0 : -1e9;
    if (v==-1e9) return 0;
    *real=v; *out=(int64_t)v;
    return 1;
}
static void *input_object(void *obj,const InputMethod *m) {
    FakeEvent *e=fake_event(obj);
    FakeDevice *d=fake_device(obj);
    if (e && !strcmp(m->name,"getDevice")) return device_by_id(e->device);
    if (d && !strcmp(m->name,"getName")) return pt_string(d->name);
    if (d && !strcmp(m->name,"getDescriptor")) return pt_string(d->id==DEV_PAD ? "switch-npad-1" : "switch-touch");
    return NULL;
}
static void collect_args(const InputMethod *m,va_list args,int *a) {
    for (int i=0;i<m->nargs && i<3;++i) a[i]=va_arg(args,int);
}
static void collect_array(const InputMethod *m,const PlayerValue *args,int *a) {
    for (int i=0;i<m->nargs && i<3 && args;++i) a[i]=(int)args[i].wide;
}
/* Call<Type>Method entries for the slots this file owns. Unknown ids keep
 * the lenient default of the slot. */
/* Stub members with a known scalar answer (String.equals, File.exists...). */
static int stub_scalar(void *obj,void *id,void *arg,int64_t *out);
static int stub_scalar_v(void *obj,void *id,va_list args,int64_t *out,double *real);
static int stub_scalar_a(void *obj,void *id,const PlayerValue *args,int64_t *out,double *real);
static int stub_takes_object(void *method);
#define INPUT_CALLS(T,R,SLOT,CONVERT) \
static R input_call_##T##_v(void *env,void *obj,void *id,va_list args) { \
    const InputMethod *m=input_method(id); \
    if (!m) { int64_t v; double real=0; (void)real; \
        if (stub_scalar_v(obj,id,args,&v,&real)) return CONVERT; \
        jni_default_hit(SLOT,(uintptr_t)__builtin_return_address(0)); return 0; } \
    int a[3]={0}; double real; collect_args(m,args,a); \
    int64_t v=input_value(obj,m,a,&real); (void)env; (void)v; return CONVERT; } \
static R input_call_##T(void *env,void *obj,void *id,...) { \
    va_list args; va_start(args,id); R r=input_call_##T##_v(env,obj,id,args); va_end(args); return r; } \
static R input_call_##T##_a(void *env,void *obj,void *id,const PlayerValue *args) { \
    const InputMethod *m=input_method(id); \
    if (!m) { int64_t v; double real=0; (void)real; \
        if (stub_scalar_a(obj,id,args,&v,&real)) return CONVERT; \
        jni_default_hit(SLOT+2,(uintptr_t)__builtin_return_address(0)); return 0; } \
    int a[3]={0}; double real; collect_array(m,args,a); \
    int64_t v=input_value(obj,m,a,&real); (void)env; (void)v; return CONVERT; }
INPUT_CALLS(bool,unsigned char,37,(unsigned char)(v!=0))
INPUT_CALLS(int,int,49,(int)v)
INPUT_CALLS(long,int64_t,52,v)
INPUT_CALLS(float,float,55,(float)real)

static void install_input_calls(void) {
    env_table[37]=(const void *)input_call_bool; env_table[38]=(const void *)input_call_bool_v; env_table[39]=(const void *)input_call_bool_a;
    env_table[49]=(const void *)input_call_int; env_table[50]=(const void *)input_call_int_v; env_table[51]=(const void *)input_call_int_a;
    env_table[52]=(const void *)input_call_long; env_table[53]=(const void *)input_call_long_v; env_table[54]=(const void *)input_call_long_a;
    env_table[55]=(const void *)input_call_float; env_table[56]=(const void *)input_call_float_v; env_table[57]=(const void *)input_call_float_a;
}

/* Event production, once per frame from the render loop. */
typedef unsigned char (*InjectFn)(void *,void *,void *,int);
static int64_t now_ms(void) { return (int64_t)(armTicksToNs(armGetSystemTick())/1000000); }
static FakeEvent *new_event(int kind,int source,int device) {
    FakeEvent *e=fake_events+(atomic_fetch_add(&fake_next,1) % FAKE_EVENTS);
    memset(e,0,sizeof(*e));
    e->kind=kind; e->source=source; e->device=device; e->time_ms=now_ms();
    return e;
}
/* MotionEvent.obtain(MotionEvent) / KeyEvent.obtain(KeyEvent). */
static void *copy_event(void *obj) {
    FakeEvent *src=fake_event(obj);
    if (!src) return NULL;
    FakeEvent *e=fake_events+(atomic_fetch_add(&fake_next,1) % FAKE_EVENTS);
    if (e!=src) memcpy(e,src,sizeof(*e));
    return e;
}
static void *new_array(char type,int32_t len);
static void *array_elements(void *e,void *arr,unsigned char *copy);
static int touch_only;
static void *input_device_ids(void) {
    void *arr=new_array('I',touch_only ? 1 : 2);
    int32_t *ids=arr ? array_elements(NULL,arr,NULL) : NULL;
    if (ids) { ids[0]=DEV_TOUCH; if (!touch_only) ids[1]=DEV_PAD; }
    return arr;
}
static unsigned inject_logged;
static unsigned inject_counts[3][8];
static void inject(InjectFn fn,FakeEvent *e) {
    unsigned char handled=fn(&env,&player_object,e,0);
    if (e->kind>=1 && e->kind<=2 && e->action>=0 && e->action<8) ++inject_counts[e->kind][e->action];
    if (inject_logged<40 && (e->kind==2 || e->action!=ACT_MOVE || inject_logged<8)) {
        ++inject_logged;
        fprintf(trace,"UNITY_INPUT kind=%d action=%d index=%d count=%d key=%d handled=%u\n",
                e->kind,e->action,e->index,e->count,e->keycode,handled);
        diag_flush(trace);
    }
}

typedef struct { int count; int ids[MAX_POINTERS]; float x[MAX_POINTERS], y[MAX_POINTERS]; } TouchSet;
#include "hybrid.inc"
#include "gesture.inc"
static TouchSet touch_prev;
static int64_t touch_down_ms;
static void touch_event(InjectFn fn,const TouchSet *set,int action,int index) {
    if(htouch(fn,set,action,index))return;
    FakeEvent *e=new_event(1,SRC_TOUCH,DEV_TOUCH);
    e->action=action; e->index=index; e->count=set->count; e->down_ms=touch_down_ms;
    memcpy(e->ids,set->ids,sizeof(e->ids)); memcpy(e->x,set->x,sizeof(e->x)); memcpy(e->y,set->y,sizeof(e->y));
    inject(fn,e);
}
static int touch_find(const TouchSet *s,int id) {
    for (int i=0;i<s->count;++i) if (s->ids[i]==id) return i;
    return -1;
}
static void apply_touch(InjectFn fn,HidTouchScreenState st) {
    TouchSet now={0};
    {
        for (int i=0;i<st.count && now.count<MAX_POINTERS;++i) {
            now.ids[now.count]=(int)st.touches[i].finger_id;
            now.x[now.count]=(float)st.touches[i].x;
            now.y[now.count]=(float)st.touches[i].y;
            ++now.count;
        }
    }
    /* Lifted fingers first, from the previous set that still contains them. */
    TouchSet cur=touch_prev;
    for (int i=cur.count-1;i>=0;--i) {
        if (touch_find(&now,cur.ids[i])>=0) continue;
        touch_event(fn,&cur,cur.count==1 ? ACT_UP : ACT_POINTER_UP,i);
        for (int j=i;j+1<cur.count;++j) { cur.ids[j]=cur.ids[j+1]; cur.x[j]=cur.x[j+1]; cur.y[j]=cur.y[j+1]; }
        --cur.count;
    }
    /* Positions of fingers that stay down. */
    int moved=0;
    for (int i=0;i<cur.count;++i) {
        int k=touch_find(&now,cur.ids[i]);
        if (cur.x[i]!=now.x[k] || cur.y[i]!=now.y[k]) { cur.x[i]=now.x[k]; cur.y[i]=now.y[k]; moved=1; }
    }
    if (moved) touch_event(fn,&cur,ACT_MOVE,0);
    /* New fingers. */
    for (int i=0;i<now.count;++i) {
        if (touch_find(&cur,now.ids[i])>=0 || cur.count>=MAX_POINTERS) continue;
        if (!cur.count) touch_down_ms=now_ms();
        cur.ids[cur.count]=now.ids[i]; cur.x[cur.count]=now.x[i]; cur.y[cur.count]=now.y[i];
        ++cur.count;
        touch_event(fn,&cur,cur.count==1 ? ACT_DOWN : ACT_POINTER_DOWN,cur.count-1);
    }
    touch_prev=cur;
}


static void pump_touch(InjectFn fn) {
    static HidTouchScreenState samples[16];
    static u64 last;
    static int started;
    size_t n=hidGetTouchScreenStates(samples,16);
    if (!n) return;
    if (!started) n=1;
    /* libnx returns newest first. Process unseen samples in time order. */
    while (n) {
        HidTouchScreenState *st=&samples[--n];
        if (started && (int64_t)(st->sampling_number-last)<=0) continue;
        last=st->sampling_number;
        started=1;
        if (st->count || touch_prev.count) {

            apply_touch(fn,*st);
        }
    }
}

/* Joy-Con as an Android gamepad: the game's UI navigation reads these
 * (0.54's stick cursor was dropped: navigation with the pad works better). */
static const struct { u64 button; int keycode; } pad_keys[]={
    /* X and Y by position: Android's BUTTON_X is the left face button and
     * BUTTON_Y the top one (Xbox layout); on the Joy-Con, X is on top and
     * Y on the left. The game names its X/Y prompts by position ("Y" =
     * left). A and B keep their labels: the game's prompts show A to confirm
     * and B to go back (only the boss cut-scene skip prompt shows B for A). */
    {HidNpadButton_A,96},{HidNpadButton_B,97},{HidNpadButton_X,100},{HidNpadButton_Y,99},
    {HidNpadButton_L,102},{HidNpadButton_R,103},{HidNpadButton_ZL,104},{HidNpadButton_ZR,105},
    {HidNpadButton_StickL,106},{HidNpadButton_StickR,107},{HidNpadButton_Plus,108},{HidNpadButton_Minus,110},  /* − = BUTTON_MODE: the game's UiSelect, run info (found by 0.62's probe; SELECT 109 does nothing) */
    {HidNpadButton_Up,19},{HidNpadButton_Down,20},{HidNpadButton_Left,21},{HidNpadButton_Right,22},
};
static float stick_prev[4];
static void pump_pad(InjectFn fn,PadState *pad) {
    u64 down=padGetButtonsDown(pad), up=padGetButtonsUp(pad);
    {   /* When the first button reaches us, and whether a pad is connected. */
        static int64_t start; static int seen, connected=-1;
        if (!start) start=now_ms();
        int c=padIsConnected(pad);
        if (c!=connected) { connected=c; fprintf(trace,"PAD_CONNECTED %d style=0x%x after_ms=%lld\n",c,(unsigned)padGetStyleSet(pad),(long long)(now_ms()-start)); }
        if (!seen && padGetButtons(pad)) { seen=1; fprintf(trace,"PAD_FIRST_INPUT buttons=0x%llx after_ms=%lld\n",(unsigned long long)padGetButtons(pad),(long long)(now_ms()-start)); }
    }
    for (size_t i=0;i<sizeof(pad_keys)/sizeof(*pad_keys);++i) {
        int act=(down & pad_keys[i].button) ? ACT_DOWN : (up & pad_keys[i].button) ? ACT_UP : -1;
        if (act<0) continue;
        if(act==ACT_DOWN)hpad_input();
        FakeEvent *e=new_event(2,SRC_GAMEPAD,DEV_PAD);
        e->action=act; e->keycode=pad_keys[i].keycode; e->down_ms=e->time_ms;
        inject(fn,e);
    }
    HidAnalogStickState l=padGetStickPos(pad,0), r=padGetStickPos(pad,1);
    float v[4]={l.x/32767.0f,-l.y/32767.0f,r.x/32767.0f,-r.y/32767.0f};
    for (int i=0;i<4;++i) if (v[i]>-0.12f && v[i]<0.12f) v[i]=0; /* dead zone */
    /* During a shop drag, small analog drift must not take ownership of
       the cursor. Buttons and deliberate stick deflections still pass. */
    if(shop_pointer_busy()){
        for(int i=0;i<4;i++)if(v[i]>-0.35f && v[i]<0.35f)v[i]=0;
    }
    if (!memcmp(v,stick_prev,sizeof(v))) return;
    if(v[0]||v[1]||v[2]||v[3])hpad_input();
    memcpy(stick_prev,v,sizeof(v));
    FakeEvent *e=new_event(1,SRC_JOYSTICK,DEV_PAD);
    e->action=ACT_MOVE; e->count=1; e->down_ms=e->time_ms;
    e->axis[0]=v[0]; e->axis[1]=v[1]; e->axis[11]=v[2]; e->axis[14]=v[3]; /* X Y Z RZ */
    inject(fn,e);
}
