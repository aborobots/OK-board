/* Small procedural RGB565 artwork. No assets, heap allocation or gameplay changes. */
static void arcade_gradient(uint16_t *f,int x,int y,int w,int h,uint16_t top,uint16_t bottom){
  for(int j=0;j<h;j++)box(f,x,y+j,w,1,blend565(top,bottom,j*280/(h?h:1)));
}
static void arcade_balloon(uint16_t *f,int x,int y,int r){
  agent_dot(f,x+2,y+2,r+1,0x1847);agent_dot(f,x,y,r,0xfaf4);
  agent_dot(f,x-2,y-2,r-2,0xfc7b);box(f,x-1,y-r+1,3,r*2-1,0xfbb5);
  agent_dot(f,x-r/2,y-r/2,2,0xff7d);box(f,x-3,y+r,1,5,0xcbd6);box(f,x+3,y+r,1,5,0xcbd6);
  box(f,x-4,y+r+5,9,4,0xcaa7);box(f,x-3,y+r+5,6,1,0xff32);
}
static void arcade_star(uint16_t *f,int x,int y,int r){
  agent_dot(f,x,y,r+3,0x2925);
  for(int dy=-r;dy<=r;dy++){int a=abs(dy),w=a<=1?r:a<=3?3:1;box(f,x-w,y+dy,2*w+1,1,dy<1?0xffb0:0xfe04);}
  box(f,x-1,y-1,3,3,0xfffe);
}
static void arcade_ship(uint16_t *f,int x,int y,int size,unsigned frame_no){
  int r=size;for(int i=0;i<r*2;i++)box(f,x-i/3,y-r+i,1+i*2/3,1,i<r?0xbfff:0x3578);
  box(f,x-2,y-r+4,4,r,0x659f);box(f,x-r,y+2,r*2+1,3,0x87df);
  box(f,x-2,y+r,4,3+(int)(frame_no%3),0xfce4);box(f,x-1,y+r,2,2,0xffdf);
}
static void arcade_snake_icon(uint16_t *f,int x,int y){
  rounded(f,x-19,y-13,35,10,0x258b);rounded(f,x-19,y-10,11,26,0x36ae);
  rounded(f,x-17,y+6,33,11,0x57f2);rounded(f,x+9,y+1,14,16,0xaff7);
  box(f,x+13,y+3,2,3,0x0841);box(f,x+19,y+3,2,3,0x0841);box(f,x+16,y-4,2,5,0xf9ac);
}
static void arcade_emblem(uint16_t *f,int x,int y,int kind){
  static const uint16_t glow[]={0x392d,0x39a5,0x11cf,0x12aa};
  agent_dot(f,x,y,23,glow[kind]);agent_dot(f,x,y,19,0x10a5);
  if(kind==0)arcade_balloon(f,x,y-6,12);
  else if(kind==1){arcade_star(f,x-3,y-3,11);arcade_star(f,x+14,y+11,4);}
  else if(kind==2)arcade_ship(f,x,y-1,12,0);
  else arcade_snake_icon(f,x,y);
}
static void arcade_sky(uint16_t *f,int kind,unsigned elapsed){
  static const uint16_t tops[]={0x10c9,0x0826,0x0824,0x0885},bottoms[]={0x32d3,0x214c,0x1930,0x120a};
  arcade_gradient(f,12,38,536,112,tops[kind],bottoms[kind]);
  for(int i=0;i<35;i++){
    int x=16+(i*97+29)%528,y=42+(i*43+11)%101;
    if(kind==2)y=40+((y-40)+(int)(elapsed/70))%108;
    box(f,x,y,i%6==0?2:1,i%6==0?2:1,i%4==0?0xbdf7:0x52b1);
  }
  if(kind==0){
    agent_dot(f,479,60,13,0x8cfa);agent_dot(f,473,55,12,0x10c9);
    for(int i=0;i<4;i++){int x=35+(i*152+580-(int)(elapsed/90)%580)%580;
      rounded(f,x,119+i%2*13,75,13,0x2a50);rounded(f,x+18,112+i%2*13,32,18,0x2a50);}
  }else if(kind==1){agent_dot(f,491,62,13,0x73ba);agent_dot(f,486,57,12,0x1088);}
  else if(kind==3){for(int x=40;x<520;x+=12)box(f,x,38,1,96,0x1128);for(int y=38;y<134;y+=12)box(f,40,y,480,1,0x1128);}
}
static void arcade_snake(uint16_t *f){
  clip_left=12;clip_right=548;clip_top=38;clip_bottom=150;arcade_sky(f,3,0);
  frame(f,38,36,484,100,0x34ee);
  for(int i=game.length-1;i>=0;i--){int x=40+game.x[i]*12,y=37+game.y[i]*12;
    rounded(f,x,y,11,11,i?blend565(0x24aa,0x77f4,(game.length-i)*280/(game.length?game.length:1)):0xaff7);
    if(i==0){int dx=game.dx*3,dy=game.dy*3;box(f,x+4+dx+(dy?2:0),y+4+dy+(dx?2:0),2,2,0x0841);box(f,x+4+dx-(dy?2:0),y+4+dy-(dx?2:0),2,2,0x0841);}
  }
  int fx=45+game.food_x*12,fy=42+game.food_y*12;agent_dot(f,fx,fy,5,0xfaec);agent_dot(f,fx-1,fy-1,2,0xfdb4);box(f,fx,fy-7,2,3,0xaff7);
  clip_left=clip_top=0;clip_right=560;clip_bottom=170;
}
