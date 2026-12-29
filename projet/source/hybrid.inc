/* Unity main thread only. Resolve the public IL2CPP API from the game's loaded module.
   The bridge keeps class metadata, never managed object references, between frames. */
#include "guest_modules.h"
typedef void *HObj;
typedef struct {float x,y,z;} HVec;
typedef struct {int id,area,state,occupied; HVec pos;} HTarget;
static struct {
 HObj (*domain_get)(void),(*thread_current)(void),(*assembly_get_image)(HObj);
 HObj *(*domain_get_assemblies)(HObj,size_t *);
 const char *(*image_get_name)(HObj);
 HObj (*class_from_name)(HObj,const char*,const char*);
 HObj (*class_get_method_from_name)(HObj,const char*,int);
 HObj (*class_get_parent)(HObj),(*object_get_class)(HObj),(*object_unbox)(HObj);
 HObj (*object_new)(HObj),(*class_get_type)(HObj),(*type_get_object)(HObj);
 HObj (*runtime_invoke)(HObj,HObj,HObj*,HObj*);
 HObj (*class_get_field_from_name)(HObj,const char*);
 void (*field_get_value)(HObj,HObj,void*);
 uintptr_t (*gchandle_new)(HObj,unsigned char);
 HObj (*gchandle_get_target)(uintptr_t);
 void (*gchandle_free)(uintptr_t);
 int (*string_length)(HObj);
 const uint16_t *(*string_chars)(HObj);
 HObj slider,click;
 HObj scheme,es,pointer,module,selectable,pad,cam,game,tiles,screen;
} hx;
static int hlogs;
static int hinit(void){
 if(hx.screen) return 1;
 HObj lib=guest_module_open("libil2cpp.so");
 if(!lib)return 0;
 #define GET(k) if(!(hx.k=(void*)guest_module_sym(lib,"il2cpp_" #k))) {diag_log("HYBRID missing " #k);return 0;}
 GET(domain_get) GET(thread_current) GET(assembly_get_image) GET(domain_get_assemblies)
 GET(image_get_name) GET(class_from_name) GET(class_get_method_from_name)
 GET(class_get_parent) GET(object_get_class) GET(object_unbox) GET(object_new)
 GET(class_get_type) GET(type_get_object) GET(runtime_invoke) GET(class_get_field_from_name) GET(field_get_value)
 GET(gchandle_new) GET(gchandle_get_target) GET(gchandle_free) GET(string_length) GET(string_chars)
 #undef GET
 if(!hx.thread_current())return 0;
 HObj domain=hx.domain_get();if(!domain)return 0;
 size_t count=0;HObj *as=hx.domain_get_assemblies(domain,&count);
 HObj ui=NULL,game=NULL,core=NULL;
 for(size_t i=0;i<count;i++){
  HObj im=hx.assembly_get_image(as[i]);const char *name=hx.image_get_name(im);
  if(!strcmp(name,"Assembly-CSharp.dll"))game=im;
  if(!strcmp(name,"UnityEngine.UI.dll"))ui=im;
  if(!strcmp(name,"UnityEngine.CoreModule.dll"))core=im;
 }
 if(!game||!ui||!core)return 0;
 #define KL(k,im,ns,n) if(!(hx.k=hx.class_from_name(im,ns,n))){diag_log("HYBRID class " n);return 0;}
 KL(scheme,game,"Blukulele.CHE","ControlSchemeManager")
 KL(pad,game,"Blukulele.CHE","GamePadSelectionManager")
 KL(cam,game,"Blukulele.CHE","CameraManager")
 KL(game,game,"Blukulele.Core","GameManager")
 KL(es,ui,"UnityEngine.EventSystems","EventSystem")
 KL(pointer,ui,"UnityEngine.EventSystems","PointerEventData")
 KL(module,ui,"UnityEngine.EventSystems","BaseInputModule")
 KL(selectable,ui,"UnityEngine.UI","Selectable")
 KL(tiles,game,"Blukulele.CHE","GameplayObjectsCache")
 KL(slider,ui,"UnityEngine.UI","Slider")
 KL(click,ui,"UnityEngine.EventSystems","IPointerClickHandler")
 KL(screen,core,"UnityEngine","Screen")
 #undef KL
 diag_log("HYBRID API ready");return 1;
}
static HObj hcall(HObj cls,HObj obj,const char *name,int n,HObj a,HObj b){
 if(!cls && !obj)return NULL;
 HObj m=hx.class_get_method_from_name(cls?cls:hx.object_get_class(obj),name,n);
 HObj args[2]={a,b},exc=NULL;
 HObj val=m?hx.runtime_invoke(m,obj,args,&exc):NULL;
 if((!m||exc) && hlogs++<20)diag_log("HYBRID %s %s",name,m?"exception":"missing");
 return exc?NULL:val;
}
#define H0(o,n) hcall(NULL,o,n,0,NULL,NULL)
#define HS(c,n) hcall(c,NULL,n,0,NULL,NULL)
#define H1(o,n,a) hcall(NULL,o,n,1,a,NULL)
static HObj hinstance(HObj c){return HS(hx.class_get_parent(c),"get_Instance");}
static int hint32(HObj v,int def){int x=def;if(v)memcpy(&x,hx.object_unbox(v),4);return x;}
static int hbool(HObj v){return v && *(unsigned char*)hx.object_unbox(v);}
static int hid_obj(HObj v){return hint32(H0(v,"GetInstanceID"),0);}
static int hfield(HObj o,const char *name,void *out){
 if(!o)return 0;
 HObj f=hx.class_get_field_from_name(hx.object_get_class(o),name);
 if(!f)return 0;
 hx.field_get_value(o,f,out);return 1;
}
static int hstate(void){
 int state=-1;
 hfield(hinstance(hx.game),"CurrentState",&state);
 return state;
}
#include "ui_touch.inc"
static HObj hui(HObj es,HVec p,int state,int confirm){
 ui_single=ui_direct=0;
 HObj mod=H0(es,"get_currentInputModule"),cache=NULL;
 if(!hfield(mod,"m_RaycastResultCache",&cache)||!cache)return NULL;
 HObj data=hx.object_new(hx.pointer);
 if(!data)return NULL;
 H1(data,".ctor",es);H1(data,"set_position",&p);
 hcall(NULL,es,"RaycastAll",2,data,cache);
 HObj first=hcall(hx.module,NULL,"FindFirstRaycast",1,cache,NULL),go=NULL;
 H0(cache,"Clear");
 if(!first||!hfield(first,"m_GameObject",&go)||!go)return NULL;
 HObj ray=hx.object_unbox(first);
 H1(data,"set_pointerPressRaycast",ray);
 H1(data,"set_pointerCurrentRaycast",ray);
 H1(data,"set_pressPosition",&p);
 HObj slider=huiparent(go,hx.slider);
 if(slider && hbool(H0(slider,"get_isActiveAndEnabled")) && hbool(H0(slider,"IsInteractable"))){
  if(ui_press){
   slide.slider=hx.gchandle_new(slider,0);slide.event=hx.gchandle_new(data,0);slide.finger=ui_finger;
   if(slide.slider&&slide.event){
    H1(slider,"OnInitializePotentialDrag",data);
    H1(slider,"OnPointerDown",data);
   }else hslide_end();
  }
  return H0(slider,"get_gameObject");
 }
 HObj sel=huiparent(go,hx.selectable);
 if(sel && (!hbool(H0(sel,"get_isActiveAndEnabled"))||!hbool(H0(sel,"IsInteractable"))))return NULL;
 HObj handler=huiparent(go,hx.click);
 HObj target=sel?H0(sel,"get_gameObject"):H0(handler,"get_gameObject");
 if(!target)return NULL;
 float sx=p.x*1280/hint32(HS(hx.screen,"get_width"),1280);
 float sy=719-p.y*720/hint32(HS(hx.screen,"get_height"),720);
 ui_single=hhud(state,sx,sy)||hmenu(state)||hclose(target,sel)||hclose(go,NULL);
 if(ui_single && sel && handler && hx.class_get_method_from_name(hx.object_get_class(sel),"SymbolClicked",0)){
  ui_direct=1;
  if(confirm && hid_obj(target)==confirm)H0(sel,"SymbolClicked");
  return target;
 }
 if(!sel&&!ui_single)return NULL;
 if(ui_single && handler && (!sel || H0(handler,"get_gameObject")==target) &&
    hx.class_get_method_from_name(hx.object_get_class(handler),"OnPointerClick",1)){
  ui_direct=1;
  if(confirm && hid_obj(target)==confirm)H1(handler,"OnPointerClick",data);
 }
 return target;
}
static int hmenu_release(HTarget t,float x,float y){
 if(hstate()!=t.state)return 0;
 HVec p={x*hint32(HS(hx.screen,"get_width"),1280)/1280,(719-y)*hint32(HS(hx.screen,"get_height"),720)/720,0};
 HObj go=hui(HS(hx.es,"get_current"),p,t.state,t.id);
 return !ui_direct && ui_single && hid_obj(go)==t.id;
}
#include "shop_input.inc"
static void shop_cursor(HObj pad,HTarget t){
 HObj es=HS(hx.es,"get_current");
 if(H0(es,"get_currentSelectedGameObject"))H1(es,"SetSelectedGameObject",NULL);
 H1(pad,"set_CurrentArea",&t.area);
 H1(pad,"set_Position",&t.pos);
}
static HTarget hfocus(float x,float y,int dragging,int *same){
 HTarget t={0};*same=0;
 HObj es=HS(hx.es,"get_current");
 if(!es)return t;
 int scheme=2;
 if(hint32(HS(hx.scheme,"get_CurrentControlScheme"),-1)!=scheme)
  hcall(hx.scheme,NULL,"set_CurrentControlScheme",1,&scheme,NULL);
 /* Let ControlSchemeManager.Update reset ControlSchemeChanged each frame.
    Freezing here keeps RewiredSelectable.CheckControllerInput from running. */
 t.state=hstate();
 float w=hint32(HS(hx.screen,"get_width"),1280),h=hint32(HS(hx.screen,"get_height"),720);
 if(w<=0||h<=0)return t;
 HVec p={x*w/1280,(719-y)*h/720,0};
 HObj pad=hinstance(hx.pad);
 if(!dragging){
  HObj go=hui(es,p,t.state,0);
  if(go){
   t.area=-2;t.id=hid_obj(go);
   if(slide.slider || ui_direct)return t;
   *same=H0(es,"get_currentSelectedGameObject")==go;
   if(pad && hint32(H0(pad,"get_CurrentArea"),-1)!=-1)H0(pad,"UnFocus");
   if(!*same)H1(es,"SetSelectedGameObject",go);
   if(H0(es,"get_currentSelectedGameObject")!=go)t.id=0;
   return t;
  }
 }
 if(!pad || !(t.state==1||t.state==6||t.state==7||t.state==8||t.state==23))return t;
 HObj cam=H0(hinstance(hx.cam),"get_MainCamera");
 if(!cam)return t;
 /* The gamepad navigation filter omits some empty stock destinations.
    Resolve stock moves against actual tiles, including empty slots. */
 float best=48*48;
 HObj chosen=NULL;
 if(t.state==7)shop_count=0;
 int placement=t.state==1||t.state==6||t.state==7;
 for(int k=0;k<(dragging?1:2);k++){
  HObj list=!k && placement && dragging!=1 ? HS(hx.tiles,"get_Tiles"):NULL;
  if(!list)list=H0(pad,k?"GetSelectableGambitPlaces":"GetSelectableTiles");
  int count=hint32(H0(list,"get_Count"),0);
  for(int i=0;i<count && i<256;i++){
   HObj tile=H1(list,"get_Item",&i);
   if(!tile || !hbool(H0(H0(tile,"get_gameObject"),"get_activeInHierarchy")))continue;
   HObj pos=H0(tile,"get_Position");
   if(!pos)continue;
   HVec v;memcpy(&v,hx.object_unbox(pos),sizeof(v));
   int stock=!k && hbool(H0(tile,"get_IsStock"));
   /* Keep filtered board navigation for pickups. Reserve pieces use their
      own occupied slots even if the controller would skip that row. */
   if(t.state!=7 && !dragging && !k && placement && !stock && !hbool(H1(pad,"IsTileSelectable",tile)))continue;
   HObj piece=!k&&(stock||t.state==7)&&!dragging?H0(tile,"get_Piece"):NULL;
   for(int point=0;point<(piece?2:1);point++){
    HVec aim=v,screen;
    if(point){
     HObj at=H0(H0(piece,"get_transform"),"get_position");
     if(!at)continue;
     memcpy(&aim,hx.object_unbox(at),sizeof(aim));
    }
    HObj q=H1(cam,"WorldToScreenPoint",&aim);if(!q)continue;
    memcpy(&screen,hx.object_unbox(q),sizeof(screen));
    float dx=(screen.x-p.x)*1280/w,dy=(screen.y-p.y)*720/h;
    if(t.state==7 && !k && !point && screen.z>0 && shop_count<256){
     HTarget cell={hid_obj(tile),stock?0:1,7,piece!=NULL,v};
     shop_cells[shop_count++]=(ShopCell){cell,screen.x*1280/w,719-screen.y*720/h};
    }
    float dist=shop_distance(dx,dy,t.state==7 && piece && !point);
    if(screen.z>0 && dist<best){best=dist;chosen=tile;t.pos=v;}
   }
  }
 }
 if(!chosen)return t;
 t.area=hint32(H0(chosen,"get_Area"),-1);if(t.area<0)return t;
 t.id=hid_obj(chosen);t.occupied=hbool(H0(chosen,"get_IsOccupied"));
 HObj old=H0(pad,"get_Position");
 if(old){HVec v;memcpy(&v,hx.object_unbox(old),sizeof(v));
  *same=hint32(H0(pad,"get_CurrentArea"),-1)==t.area && fabsf(v.x-t.pos.x)<0.001f && fabsf(v.y-t.pos.y)<0.001f;}
 if(H0(es,"get_currentSelectedGameObject"))H1(es,"SetSelectedGameObject",NULL);
 H1(pad,"set_CurrentArea",&t.area);H1(pad,"MoveCursor",chosen);
 return t;
}
/* Between pickup and release, follow the finger at the depth of the source
   square. On release hfocus resolves the destination against legal targets. */
static void htrack(HObj pad,HVec origin,float x,float y){
 HObj cam=H0(hinstance(hx.cam),"get_MainCamera");
 HObj depth=H1(cam,"WorldToScreenPoint",&origin);
 if(!depth)return;
 HVec p;memcpy(&p,hx.object_unbox(depth),sizeof(p));
 if(p.z<=0)return;
 p.x=x*hint32(HS(hx.screen,"get_width"),1280)/1280;
 p.y=(719-y)*hint32(HS(hx.screen,"get_height"),720)/720;
 HObj world=H1(cam,"ScreenToWorldPoint",&p);
 if(!world)return;
 HVec v;memcpy(&v,hx.object_unbox(world),sizeof(v));
 H1(pad,"set_Position",&v);
}

static int hchanging(void){
 return hbool(HS(hx.scheme,"get_ControlSchemeChanged"));
}
static int hstillfocused(HTarget t){
 if(!t.id || hstate()!=t.state || hint32(HS(hx.scheme,"get_CurrentControlScheme"),-1)!=2)return 0;
 HObj es=HS(hx.es,"get_current");
 if(!es)return 0;
 HObj selected=H0(es,"get_currentSelectedGameObject");
 if(t.area==-2)return hid_obj(selected)==t.id;
 HObj pad=hinstance(hx.pad);
 if(selected||hint32(H0(pad,"get_CurrentArea"),-1)!=t.area)return 0;
 HObj pos=H0(pad,"get_Position");
 if(!pos)return 0;
 HVec v;memcpy(&v,hx.object_unbox(pos),sizeof(v));
 return fabsf(v.x-t.pos.x)<0.001f && fabsf(v.y-t.pos.y)<0.001f;
}
