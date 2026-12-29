/* Shop board geometry in 1280x720 touch coordinates. Cache plain values
   during one gesture, never retain a managed TileBehaviour across frames. */
typedef struct { HTarget tile; float x,y; } ShopCell;
static ShopCell shop_cells[256];
static int shop_count;
static float shop_distance(float dx,float dy,int pickup){
 /* Sprites extend above their square. Enlarge only the upper pickup edge.
    Empty destinations always use the physical centre of the square. */
 if(pickup && dy>0)dy=dy>29?dy-29:0;
 return dx*dx+dy*dy;
}
static HTarget shop_cell(float x,float y){
 HTarget target={0};
 float best=48*48;
 for(int i=0;i<shop_count;i++){
  const ShopCell *c=shop_cells+i;
  float d=shop_distance(c->x-x,c->y-y,0);
  if(d<best){best=d;target=c->tile;}
 }
 return target;
}
