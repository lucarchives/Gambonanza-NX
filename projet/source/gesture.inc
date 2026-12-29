/* No timing window. The same still-focused object must be tapped twice. */
static struct {
 HTarget origin,last;
 int single,pending,stock,placing,settling;
 HTarget drop;
 int finger,active,repeat,drag,moved,dirty,ending,release_a,physical_a,raw,started,pass,tries;
 float x,y,px,py;
 int64_t keytime;
} hg;
static void hkey(InjectFn fn,int action){
 FakeEvent *e=new_event(2,SRC_GAMEPAD,DEV_PAD);
 if(action==ACT_DOWN)hg.keytime=e->time_ms;
 e->action=action;e->keycode=96;e->down_ms=hg.keytime;inject(fn,e);
}
static void hpad_input(void){
 hg.stock=hg.placing=0;
 hg.pending=0;hg.last.id=0;hg.repeat=0;
 if(!hg.drag)hg.active=0;
}
static int shop_pointer_busy(void){
 return hg.origin.state==7 && ((hg.stock && hg.active)||hg.drag||hg.ending);
}
static void hbegin(InjectFn fn,int physical){
 if(hg.release_a && !physical)hkey(fn,ACT_UP);
 hg.release_a=0;hg.physical_a=physical;
 hg.started=0;
 if(physical)hg.pending=0;
}
static void hheld(int held){
 unsigned char value=held;
 H1(hinstance(hx.pad),"set_Held",&value);
}
static int htouch(InjectFn fn,const TouchSet *s,int action,int idx){
 if(touch_only || hg.raw || (hg.pass && action!=ACT_DOWN))return 0;
 hg.pass=0;
 if(slide.slider){
  if(action==ACT_DOWN)hslide_end();
  else{
   for(int i=0;i<s->count;i++)if(s->ids[i]==slide.finger){
    if(action==ACT_MOVE)hslide_move(s->x[i],s->y[i],0);
    else if((action==ACT_UP||action==ACT_POINTER_UP)&&i==idx)hslide_move(s->x[i],s->y[i],1);
    break;
   }
   return 1;
  }
 }
 if(action==ACT_DOWN){
  hg.pending=0;
  if(hg.drag||hg.ending)return 1;
  /* IL2CPP may not be ready yet: this gesture uses the original touch path
     and the next one tries again. Give up only after repeated failures. */
  if(!hinit()){
   hg.pass=1;
   if(++hg.tries>=20){hg.raw=1;diag_log("HYBRID unavailable; original touch");}
   return 0;
  }
  hg.placing=0;
  if(hg.stock){
   if(hstate()!=hg.origin.state || !hbool(H0(hinstance(hx.pad),"get_Held")))hg.stock=0;
   else {
    /* Keep the pickup cursor on the source until Unity has processed Down.
       The second tap is a destination, even when both taps fit in one frame. */
    hg.active=hg.placing=1;hg.finger=s->ids[idx];
    hg.px=hg.x=s->x[idx];hg.py=hg.y=s->y[idx];hg.moved=0;
    return 1;
   }
  }
  hg.active=1;hg.moved=0;hg.finger=s->ids[idx];
  hg.x=hg.px=s->x[idx];hg.y=hg.py=s->y[idx];
  int same=0;
  ui_press=1;ui_finger=hg.finger;ui_single=0;
  hg.origin=hfocus(hg.x,hg.y,0,&same);
  ui_press=0;
  if(slide.slider){hg.active=0;hg.last.id=0;return 1;}
  hg.single=hg.origin.area==-2 && ui_single;
  hg.repeat=same && hg.origin.id && hg.last.id==hg.origin.id && hg.last.state==hg.origin.state && hg.last.area==hg.origin.area;
  hg.last.id=0;
  if(hg.origin.id && (hg.origin.area==0 || (hg.origin.state==7 && hg.origin.area==1)) && hg.origin.occupied &&
     (hg.origin.state==1 || hg.origin.state==6 || hg.origin.state==7) &&
     !hg.physical_a && !hbool(H0(hinstance(hx.pad),"get_Held"))){
   hg.stock=hg.started=1;
   hheld(1);
   diag_log("STOCK pick id=%d state=%d",hg.origin.id,hg.origin.state);
  }
  if(hlogs++<48)diag_log("HYBRID target=%d area=%d state=%d repeat=%d",hg.origin.id,hg.origin.area,hg.origin.state,hg.repeat);
  return 1;
 }
 if(!hg.active)return 1;
 if(action==ACT_MOVE){
  int i=0;while(i<s->count && s->ids[i]!=hg.finger)i++;
  if(i==s->count)return 1;
  hg.px=s->x[i];hg.py=s->y[i];
  float dx=hg.px-hg.x,dy=hg.py-hg.y;
  if(!hg.moved && dx*dx+dy*dy>=16*16){
   hg.moved=1;
   HTarget t=hg.origin;
   if(hg.stock){
    hg.stock=hg.placing=0;hg.drag=1;
   }else if(t.id && t.occupied && (t.area==0||t.area==1) && (t.state==1||t.state==6)
      && hstate()==t.state && !hbool(H0(hinstance(hx.pad),"get_Held"))){
    hg.started=hg.drag=1;hheld(1);
   }
  }
  if(hg.drag)hg.dirty=1;
 }else if((action==ACT_UP || action==ACT_POINTER_UP) && s->ids[idx]==hg.finger){
  hg.active=0;
  if(hg.stock){
   if(!hg.placing)return 1;
   hg.stock=hg.placing=0;hg.drag=1;
  }
  if(hg.drag){hg.ending=hg.dirty=1;return 1;}
  if(!hg.moved && hg.origin.id && !hg.physical_a){
   if(hg.single){
    if(hmenu_release(hg.origin,hg.px,hg.py) && !hg.release_a){
     if(hchanging())hg.pending=3;
     else {hkey(fn,ACT_DOWN);hg.release_a=1;}
    }
   }else if(hg.repeat){
    int same=0;HTarget check=hfocus(hg.px,hg.py,0,&same);
    if(same && check.id==hg.origin.id && check.state==hg.origin.state && !hg.release_a){
     if(hchanging())hg.pending=3;
     else {hkey(fn,ACT_DOWN);hg.release_a=1;}
    }
   }else hg.last=hg.origin;
  }
 }
 return 1;
}
static void hend(void){
 /* Let the game's Update see pickup before processing a fast drop. */
 if(!hg.drag||hg.started||!hg.dirty)return;
 hg.dirty=0;
 HObj pad=hinstance(hx.pad);
 if(hstate()!=hg.origin.state||!hbool(H0(pad,"get_Held"))){
  if(hg.origin.area==0||hg.origin.state==7)diag_log("STOCK cancelled state=%d held=%d",hstate(),hbool(H0(pad,"get_Held")));
  if(pad && hbool(H0(pad,"get_Held")))hheld(0);
  hg.drag=hg.active=hg.ending=hg.settling=0;return;
 }
 if(hg.origin.state==7){
  /* Keep the pointer inside the play area. A shop card or the sell
     region is never a drop target. Give Unity one Update at the
     destination before sending Up, including for a one-frame flick. */
  if(hg.settling){
   shop_cursor(pad,hg.drop);
   hheld(0);
   diag_log("SHOP release from=%d to=%d id=%d",hg.origin.area,hg.drop.area,hg.drop.id);
   hg.settling=hg.drag=hg.ending=0;
   return;
  }
  HTarget dest=shop_cell(hg.px,hg.py);
  if(hg.ending){
   hg.drop=dest.id?dest:hg.origin;
   diag_log("SHOP drop x=%d y=%d cells=%d hit=%d",(int)hg.px,(int)hg.py,shop_count,dest.id);
   shop_cursor(pad,hg.drop);
   hg.settling=hg.dirty=1;
  }else if(dest.id){
   shop_cursor(pad,dest);
   htrack(pad,dest.pos,hg.px,hg.py);
  }
  return;
 }
 if(!hg.ending){
  htrack(pad,hg.origin.pos,hg.px,hg.py);
  return;
 }
 int same=0;
 HTarget dest=hfocus(hg.px,hg.py,hg.origin.area==0?2:1,&same);
 if(hg.ending){
  if(hg.origin.area==0)diag_log("STOCK drop id=%d area=%d state=%d",dest.id,dest.area,dest.state);
  if(!dest.id || (hg.origin.area==0 && dest.area!=0 && dest.area!=1)){
   H1(pad,"set_CurrentArea",&hg.origin.area);
   H1(pad,"set_Position",&hg.origin.pos);
  }
  hheld(0);hg.drag=hg.ending=0;
 }
}
/* Only defer a synthetic tap when both taps landed in the transition frame.
   Real pad events take priority and are never delayed. */
static void hconfirm(InjectFn fn){
 if(!hg.pending)return;
 if(hchanging()){--hg.pending;return;}
 hg.pending=0;
 if(!hg.physical_a && !hg.release_a && hstillfocused(hg.origin)){
  hkey(fn,ACT_DOWN);hg.release_a=1;
 }
}
