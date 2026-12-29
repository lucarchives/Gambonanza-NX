/* Use Unity's own slider drag math, including the canvas camera and handle offset. */
static struct {uintptr_t slider,event;int finger; } slide;
static int ui_single,ui_press,ui_finger,ui_direct;
static HObj huiparent(HObj go,HObj cls){
 unsigned char inactive=0;
 HObj type=hx.type_get_object(hx.class_get_type(cls));
 return hcall(NULL,go,"GetComponentInParent",2,type,&inactive);
}
static int hmenu(int state){
 switch(state){
 case 0:case 12:case 13:case 14:case 15:case 16:case 17:case 18:case 19:case 20:case 21:case 22:case 23:case 24:return 1;
 default:return 0;
 }
}
/* Only called for actual UI hits. Never steal the adjacent stock slots. */
static int hhud(int state,float x,float y){
 if(state!=1 && state!=6 && state!=7 && state!=8)return 0;
 return (x>=10 && x<=104 && y>=8 && y<=84) ||
        (x>=10 && x<=117 && y>=631 && y<=710);
}
static int hclose(HObj go,HObj sel){
 int act=-1;
 if(sel && hfield(sel,"_inputAction",&act) && act==1)return 1;
 HObj name=H0(go,"get_name");if(!name)return 0;
 int n=hx.string_length(name);const uint16_t *p=hx.string_chars(name);
 char key[96];int j=0;
 for(int i=0;i<n&&j<95;i++){
  int c=p[i];if(c>='A'&&c<='Z')c+=32;
  if(c>='a'&&c<='z')key[j++]=c;
 }
 key[j]=0;
 return strstr(key,"pause")||strstr(key,"runinfo")||strstr(key,"helpbutton")||
        strstr(key,"buttonhelp")||!strcmp(key,"help")||strstr(key,"close")||!strcmp(key,"back")||!strcmp(key,"backbutton")||
        !strcmp(key,"buttonback")||!strcmp(key,"x")||!strcmp(key,"xbutton")||
        !strcmp(key,"buttonx")||strstr(key,"crossbutton")||strstr(key,"buttoncross");
}
static void hslide_end(void){
 if(slide.slider)hx.gchandle_free(slide.slider);
 if(slide.event)hx.gchandle_free(slide.event);
 slide.slider=slide.event=0;
}
static void hslide_move(float x,float y,int up){
 HObj s=hx.gchandle_get_target(slide.slider),data=hx.gchandle_get_target(slide.event);
 if(!s||!data||!hbool(H0(s,"get_isActiveAndEnabled"))){hslide_end();return;}
 HVec p={x*hint32(HS(hx.screen,"get_width"),1280)/1280,(719-y)*hint32(HS(hx.screen,"get_height"),720)/720,0};
 H1(data,"set_position",&p);
 H1(s,up?"OnPointerUp":"OnDrag",data);
 if(up)hslide_end();
}
