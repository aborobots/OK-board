#pragma once
#include "wb_aquarium_themes.h"
#include "wb_aquarium_sprites.h"
/* Native RGB565 artwork: no image decoder, frame allocation or online assets. */
static void aq_ellipse(uint16_t *f,int cx,int cy,int rx,int ry,uint16_t color,unsigned opacity){
  if(rx<1||ry<1)return;
  for(int y=-ry;y<=ry;y++){
    float row=(float)y/ry,extent=rx*sqrtf(fmaxf(0,1-row*row));int w=(int)extent;
    for(int x=-w;x<=w;x++)alpha_pixel(f,cx+x,cy+y,color,opacity);
    unsigned edge=(unsigned)((extent-w)*opacity);
    alpha_pixel(f,cx-w-1,cy+y,color,edge);alpha_pixel(f,cx+w+1,cy+y,color,edge);
  }
}
static void aq_fish(uint16_t *f,const wb_fish_t *a,unsigned kind){
  const wb_fish_pose_t *p=&a->fish[kind];int size=wb_fish_size_live(a,kind);
  unsigned species=wb_fish_species(a,kind);
  const unsigned sw=96,sh=56,base=species*sw*sh;
  float facing=0.35f+0.65f*fminf(1,fabsf(p->turn));
  int w=(int)(size*3*facing),h=size*3*sh/sw;
  float c=cosf(p->pitch),s=sinf(p->pitch),open=wb_fish_mouth_open(a,kind);
  float scale_x=(float)sw/w,scale_y=(float)sh/h;
  float speed=fminf(120,hypotf(p->vx,p->vy));
  /* Reuse each source-column deformation across rows: no trigonometry in
     the pixel loop, and no per-frame heap allocations. */
  float column_sway[96];
  for(unsigned sx=0;sx<sw;sx++){
    float tail=fmaxf(0,1-(float)sx/65);
    column_sway[sx]=sinf(p->phase+sx*0.045f)*tail*tail*size*(0.14f+speed*0.0012f)
      +wb_fish_limit(p->bend,-1,1)*sinf(sx*3.14159265f/96)*size*0.25f;
  }
  int rx=(int)(fabsf(c)*w/2+fabsf(s)*h/2)+8,ry=(int)(fabsf(s)*w/2+fabsf(c)*h/2)+8;
  /* Inverse sampling keeps rotated edges solid. A turning body arches while
     the tail beat speeds up under acceleration, instead of sliding a bitmap. */
  for(int y=-ry;y<=ry;y++)for(int x=-rx;x<=rx;x++){
      float u=x*c+y*s+w/2.0f,v=-x*s+y*c+h/2.0f;
      if(u<0||u>=w)continue;
      unsigned sx=(unsigned)(u*scale_x);if(sx>=sw)sx=sw-1;
      if(p->turn<0)sx=sw-1-sx;
      float syf=(v-column_sway[sx])*scale_y;
      if(sx>76&&syf>wb_fish_mouth_y[species])syf-=open*(sx-76)/20.0f*6.0f;
      if(syf<0||syf>=sh)continue;
      unsigned sy=(unsigned)syf,index=base+sy*sw+sx;
      unsigned opacity=(wb_fish_alpha[index/2]>>((index&1)*4))&15;
      if(opacity)alpha_pixel(f,(int)p->x+x,(int)p->y+y,wb_fish_colors[index],opacity);
  }
  if(open>0.12f){
    const uint16_t lips[]={0xfd0d,0x9f7f,0xfbd9,0xff30,0xafb5,0xdd7f};float mx,my;wb_fish_mouth(a,kind,&mx,&my);
    int r=1+(int)(open*(size>=20?3.4f:2.5f));
    aq_ellipse(f,(int)mx,(int)my,r+1,r+1,lips[species],14);
    aq_ellipse(f,(int)mx,(int)my,r,r,0x1084,15);
  }
}
static const char *aq_tr(unsigned l,const char *en,const char *cn,const char *tw){return l==0?en:l==1?cn:tw;}
static const char *aq_item_name(unsigned item,unsigned lang){
  const char *en[]={"Flame fish","Blue neon","Rose fish","Golden fin","Jade fish","Violet fish","Rose coral","Blue sea fan","Golden anemone"};
  const char *cn[]={"烈焰鱼","蓝霓虹","玫瑰鱼","金蝶鱼","翡翠鱼","紫罗兰","玫瑰珊瑚","蓝色海扇","金色海葵"};
  const char *tw[]={"烈焰魚","藍霓虹","玫瑰魚","金蝶魚","翡翠魚","紫羅蘭","玫瑰珊瑚","藍色海扇","金色海葵"};
  if(item>=9)item=0;
  return aq_tr(lang,en[item],cn[item],tw[item]);
}
static void aq_fish_thumb(uint16_t *f,unsigned species,int x,int y,int w){
  int h=w*56/96;
  for(int py=0;py<h;py++)for(int px=0;px<w;px++){
    unsigned index=(species%6)*96*56+(unsigned)(py*56/h)*96+(unsigned)(px*96/w);
    unsigned opacity=(wb_fish_alpha[index/2]>>((index&1)*4))&15;
    if(opacity)alpha_pixel(f,x+px,y+py,wb_fish_colors[index],opacity);
  }
}
static void aq_branch(uint16_t *f,float x,float y,float ex,float ey,float thickness,uint16_t c){
  int steps=(int)hypotf(ex-x,ey-y)+1;
  for(int i=0;i<=steps;i++){
    float t=(float)i/steps;int r=(int)fmaxf(1,thickness*(1-t*.55f));
    aq_ellipse(f,(int)(x+(ex-x)*t),(int)(y+(ey-y)*t),r,r,c,15);
  }
}
/* Small code-native corals: layered colour, rounded branches and slow sway.
   No additional full-screen textures, decoders or heap allocations. */
static void aq_coral(uint16_t *f,unsigned kind,int x,int y,float phase,float scale){
  const uint16_t dark[]={0x922f,0x12f2,0xaaa4},light[]={0xfb7a,0x4fdf,0xff2a},tip[]={0xff3d,0xbfff,0xfff1};
  aq_ellipse(f,x,y+2,(int)(20*scale),(int)(4*scale),0x1948,7);
  aq_ellipse(f,x,y,(int)(14*scale),(int)(4*scale),0x6b2a,15);
  unsigned n=kind==0?5:kind==1?9:11;
  for(unsigned j=0;j<n;j++){
    float u=(float)j/(n-1)-.5f,sway=sinf(phase*.8f+j*.7f)*2.5f;
    float ex=x+(u*(kind==1?50:36)+sway)*scale;
    float ey=y-(kind==2?22+10*cosf(u*4):34+16*cosf(u*3))*scale;
    float mx=x+(ex-x)*.35f,my=y+(ey-y)*.55f;
    aq_branch(f,x,y,mx,my,3.5f*scale,dark[kind]);
    aq_branch(f,mx,my,ex,ey,2.8f*scale,light[kind]);
    aq_ellipse(f,(int)ex,(int)ey,(int)fmaxf(1,2*scale),(int)fmaxf(1,2*scale),tip[kind],15);
    if(kind<2)for(int side=-1;side<=1;side+=2){
      float bx=mx+(ex-mx)*.55f,by=my+(ey-my)*.55f;
      float tx=bx+side*(6+sinf(j+phase*.5f))*scale,ty=by-8*scale;
      aq_branch(f,bx,by,tx,ty,1.8f*scale,light[kind]);
      aq_ellipse(f,(int)tx,(int)ty,1,1,tip[kind],15);
    }
  }
}
static void aq_coin(uint16_t *f,int x,int y){
  aq_ellipse(f,x,y,8,8,0xbbc3,15);aq_ellipse(f,x,y-1,6,6,0xff0a,15);
  box(f,x-1,y-5,2,9,0xfff3);
}
static void aq_shop(uint16_t *f,const wb_fish_t *a,unsigned lang,float phase){
  char label[80];
  for(int y=32;y<170;y++)for(int x=0;x<560;x++)alpha_pixel(f,x,y,0x0001,12);
  rounded(f,10,35,84,27,a->shop_tab==0?0x24f1:0x1948);centered(f,10,36,84,aq_tr(lang,"FISH","鱼儿","魚兒"),0xdfff);
  rounded(f,103,35,84,27,a->shop_tab==1?0x24f1:0x1948);centered(f,103,36,84,aq_tr(lang,"CORAL","珊瑚","珊瑚"),0xdfff);
  text(f,200,37,aq_tr(lang,"Feed +10 / Care +20","投喂 +10 / 照料 +20","投餵 +10 / 照料 +20"),0x9d95,255);
  if(!a->shop_tab){snprintf(label,sizeof(label),"%u/2 >",a->shop_page+1);text(f,477,36,label,0xbffc,75);}
  for(unsigned col=0;col<3;col++){
    unsigned item=a->shop_tab?6+col:a->shop_page*3+col;int x=10+(int)col*185;
    bool owned=item>=6&&(a->economy.decor_owned&(1u<<(item-6)))!=0;
    bool on=item>=6&&(a->economy.decor_on&(1u<<(item-6)));
    rounded(f,x,66,172,99,0x10e7);centered(f,x+3,67,166,aq_item_name(item,lang),0xdfff);
    if(item<6)aq_fish_thumb(f,item,x+51,92,68);else aq_coral(f,item-6,x+86,132,phase,.65f);
    if(item<6){snprintf(label,sizeof(label),"x%u",wb_fish_owned_count(a,item));text(f,x+136,104,label,0x8db4,32);}
    if(owned)snprintf(label,sizeof(label),"%s",aq_tr(lang,item<6?"OWNED":on?"PLACED":"PLACE",item<6?"已拥有":on?"已摆放":"可摆放",item<6?"已擁有":on?"已擺放":"可擺放"));
    else snprintf(label,sizeof(label),aq_tr(lang,"%u coins","%u 金币","%u 金幣"),item<6?wb_fish_prices[item]:wb_coral_prices[item-6]);
    centered(f,x+3,138,166,label,owned?0x6ef7:0xff32);
  }
  if(a->panel!=WB_AQ_CONFIRM)return;
  unsigned item=a->shop_item<9?a->shop_item:0,price=item<6?wb_fish_prices[item]:wb_coral_prices[item-6];
  bool owned=item>=6&&(a->economy.decor_owned&(1u<<(item-6)))!=0;
  bool on=item>=6&&(a->economy.decor_on&(1u<<(item-6)));
  bool can=(item>=6&&owned)||(!owned&&a->economy.coins>=price&&(item>=6||a->save.fish_count<6));
  for(int y=32;y<170;y++)for(int x=0;x<560;x++)alpha_pixel(f,x,y,0,9);
  rounded(f,106,38,348,128,0x1949);centered(f,119,42,322,aq_item_name(item,lang),0xdfff);
  if(owned)snprintf(label,sizeof(label),"%s",aq_tr(lang,item<6?"Already in your tank":on?"Put this coral away?":"Place this coral?",item<6?"已经在鱼缸里":on?"收起这株珊瑚？":"摆放这株珊瑚？",item<6?"已經在魚缸裡":on?"收起這株珊瑚？":"擺放這株珊瑚？"));
  else snprintf(label,sizeof(label),aq_tr(lang,"%u coins / balance %u","%u 金币 / 持有 %u","%u 金幣 / 持有 %u"),price,(unsigned)a->economy.coins);
  centered(f,115,78,330,label,0xff32);
  rounded(f,118,120,154,39,0x298b);centered(f,118,127,154,aq_tr(lang,"CANCEL","取消","取消"),0xc6fa);
  rounded(f,286,120,154,39,can?0x2491:0x2127);
  const char *action=item<6&&a->save.fish_count>=WB_FISH_MAX?aq_tr(lang,"TANK FULL","鱼缸已满","魚缸已滿"):
    owned?aq_tr(lang,on?"PUT AWAY":"PLACE",on?"收起":"摆放",on?"收起":"擺放"):
    aq_tr(lang,can?"BUY":"NEED COINS",can?"购买":"金币不足",can?"購買":"金幣不足");
  centered(f,286,127,154,action,can?0xdfff:0x7bcf);
}
/* Compact card reuses the existing antialiased font at 3/4 size. Exact area
   sampling keeps small Chinese strokes smooth, without a second font atlas. */
static void aq_info_text(uint16_t *f,int x,int y,const char *s,uint16_t color,int max){
  const unsigned char *p=(const unsigned char *)s;int end=x+max;
  while(*p){
    const wb_glyph_t *g=glyph(cp(&p),false);if(!g)continue;
    int w=(g->width*3+3)/4,h=(g->height*3+3)/4;if(x+w>end)break;
    const uint8_t *atlas=wb_alpha+g->offset;
    for(int dy=0;dy<h;dy++)for(int dx=0;dx<w;dx++){
      unsigned sum=0;int left=dx*4,top=dy*4;
      for(int sy=top/3;sy<=(top+3)/3&&sy<g->height;sy++)for(int sx=left/3;sx<=(left+3)/3&&sx<g->width;sx++){
        int r=(sx+1)*3<left+4?(sx+1)*3:left+4,l=sx*3>left?sx*3:left;
        int b=(sy+1)*3<top+4?(sy+1)*3:top+4,t=sy*3>top?sy*3:top;
        unsigned alpha=(atlas[sy*((g->width+1)/2)+sx/2]>>((sx%2)*4))&15;
        sum+=alpha*(r-l)*(b-t);
      }
      alpha_pixel(f,x+dx,y+dy,color,(sum+8)/16);
    }
    x+=w+1;
  }
}
static void aq_fish_info(uint16_t *f,const wb_fish_t *a,unsigned lang){
  if(!a->inspect_until||a->selected_fish>=a->save.fish_count)return;
  unsigned i=a->selected_fish,species=wb_fish_species(a,i),sat=a->economy.satiety[i]/100,growth=wb_fish_growth_live(a,i);
  char label[80];rounded(f,140,55,280,108,0x1949);
  aq_fish_thumb(f,species,151,88,63);
  snprintf(label,sizeof(label),"%s  #%02u",aq_item_name(species,lang),i+1);aq_info_text(f,152,58,label,0xdfff,235);
  aq_info_text(f,397,58,"x",0x9db6,14);
  snprintf(label,sizeof(label),aq_tr(lang,"Fullness %u%%","饱食度 %u%%","飽食度 %u%%"),sat);aq_info_text(f,228,82,label,sat<40?0xff31:0x8ffa,180);
  box(f,228,102,180,3,0x318a);box(f,228,102,(int)sat*180/100,3,sat<15?0xfbaa:sat<40?0xff31:0x5ed8);
  snprintf(label,sizeof(label),aq_tr(lang,"Growth %u%%","成长 %u%%","成長 %u%%"),growth);aq_info_text(f,228,107,label,0xd6fa,180);
  box(f,228,127,180,3,0x318a);box(f,228,127,(int)growth*180/100,3,0x7c9f);
  const char *mood=a->fish[i].response==WB_FISH_SHELTER?aq_tr(lang,"HIDING","躲藏中","躲藏中"):
    a->fish[i].response==WB_FISH_RETREAT||a->fish[i].response==WB_FISH_DIVE?aq_tr(lang,"STARTLED","受惊了","受驚了"):
    aq_tr(lang,sat>=80?"CONTENT":sat<40?"HUNGRY":"EXPLORING",sat>=80?"心情满足":sat<40?"有点饿啦":"自在游动",sat>=80?"心情滿足":sat<40?"有點餓啦":"自在游動");
  aq_info_text(f,152,138,mood,0xff32,128);
  unsigned bond=a->economy.eaten[i]>100?100:a->economy.eaten[i];
  snprintf(label,sizeof(label),aq_tr(lang,"Bond %u%%","亲密度 %u%%","親密度 %u%%"),bond);aq_info_text(f,288,138,label,0x9db6,120);
}
static void aquarium_scene(uint16_t *f,const wb_state_t *s){
  const wb_fish_t *a=&s->aquarium;const wb_fish_save_t *life=&a->save;
  unsigned lang=s->config.language;uint32_t ms=s->ui_time_ms;float phase=(ms%120000)*0.001f;
  unsigned theme=a->theme<WB_FISH_THEMES?a->theme:0;
  const uint16_t *background=wb_aquarium_themes[theme];
  memcpy(f,background,560*170*sizeof(uint16_t));
  /* One-pixel refraction in open water; plants and grotto edges stay crisp. */
  for(int y=34;y<148;y++){
    int shift=(int)(sinf(phase*0.8f+y*0.1f)*1.7f);
    if(shift)memcpy(f+y*560+130,background+y*560+130+shift,300*sizeof(uint16_t));
  }
  const int coral_x[]={144,401,326};
  for(unsigned i=0;i<3;i++)if(a->economy.decor_on&(1u<<i))aq_coral(f,i,coral_x[i],158,phase,1);
  /* Fish are drawn before foreground leaves, so hiding is real occlusion. */
  for(unsigned i=0;i<life->fish_count&&i<6;i++){
    const wb_fish_pose_t *p=&a->fish[i];
    int size=wb_fish_size_live(a,i);
    aq_fish(f,a,i);
    /* Fade into the rock/plant layer at the shelters, including on emergence. */
    float edge=p->x<120?120-p->x:p->x>440?p->x-440:0;
    bool at_shelter=p->response==WB_FISH_DIVE||p->response==WB_FISH_SHELTER||p->response==WB_FISH_RETURN;
    unsigned cover=at_shelter&&p->y>113?(unsigned)fminf(280,edge*5):0;
    if(cover)for(int y=(int)p->y-size*2;y<=(int)p->y+size*2;y++)for(int x=(int)p->x-size*2-4;x<=(int)p->x+size*2+4;x++)
      if(x>=0&&x<560&&y>=30&&y<170)f[y*560+x]=blend565(f[y*560+x],background[y*560+x],(int)cover);
  }
  {
    for(unsigned i=0;i<WB_FISH_FOOD;i++){
      const wb_fish_food_t *food=&a->food[i];unsigned opacity=wb_fish_food_opacity(a,i);if(!opacity)continue;
      float swallow=food->state==2?wb_fish_limit((float)(a->now-food->bite_at)/WB_FISH_SWALLOW_MS,0,1):0;
      int r=swallow<0.55f?2:1;
      aq_ellipse(f,(int)food->x,(int)food->y,r,r,0xc3a5,opacity);
      alpha_pixel(f,(int)food->x,(int)food->y-1,0xff92,opacity);
    }
  }
  for(int i=0;i<8;i++){
    int y=146-(int)((ms/45+i*23)%115),x=111+(i%2)*8+(int)(sinf(phase+i)*3);
    aq_ellipse(f,x,y,2+i%2,3+i%2,0x6edb,4);alpha_pixel(f,x-1,y-2,0xc7ff,8);
  }
  /* Compact glass navigation; the aquarium keeps its full-height panorama. */
  bool standby=s->page==WB_AQUARIUM_FACE;char label[96];
  bool idle_hud=standby&&wb_fish_idle_hud_visible(a);
  if(!standby||idle_hud){
    if(standby)rounded(f,94,0,384,30,0x10e7);
    else{
      for(int y=0;y<30;y++)for(int x=0;x<560;x++)alpha_pixel(f,x,y,0x0823,9);
      text(f,12,2,aq_tr(lang,"< BACK","< 返回","< 返回"),0xc6fa,90);
    }
    aq_coin(f,110,14);snprintf(label,sizeof(label),"%u",(unsigned)a->economy.coins);text(f,124,2,label,0xff32,110);
    snprintf(label,sizeof(label),aq_tr(lang,"FEED %u/5","投喂 %u/5","投餵 %u/5"),life->today);text(f,245,2,label,0xf6b4,143);
    text(f,398,2,aq_tr(lang,"SHOP","商店","商店"),0xff32,80);
    if(!standby)text(f,486,2,a->panel==WB_AQ_CARE?aq_tr(lang,"CLOSE","关闭","關閉"):aq_tr(lang,"CARE","养成","養成"),0x8fb9,73);
    else if(a->panel==WB_AQ_SHOP||a->panel==WB_AQ_CONFIRM){
      for(int i=-5;i<=5;i++){alpha_pixel(f,458+i,15+i,0xff32,15);alpha_pixel(f,458+i,15-i,0xff32,15);}
    }
  }
  bool silent_motion=a->hiding;
  for(unsigned i=0;i<life->fish_count;i++)if(a->fish[i].response==WB_FISH_RETURN||a->fish[i].response==WB_FISH_RECOVER)silent_motion=true;
  if(!silent_motion&&a->notice&&a->notice!=3&&a->now<a->notice_until){
    const char *en[]={"","Feeding +10 coins","Daily feeds used","","Still eating","Could not save","Purchased"};
    const char *cn[]={"","投喂 +10 金币","今日投喂已用完","","还在吃呢","保存失败","购买成功"};
    const char *tw[]={"","投餵 +10 金幣","今日投餵已用完","","還在吃呢","儲存失敗","購買成功"};
    unsigned n=a->notice<=6?a->notice:0;const char *msg=aq_tr(lang,en[n],cn[n],tw[n]);int w=width(msg)+24;
    rounded(f,280-w/2,140,w,27,0x10c7);centered(f,280-w/2,141,w,msg,n==5?0xfbae:0xdffb);
  }else if(!silent_motion&&a->now<a->birth_until){
    rounded(f,181,140,198,27,0x10c7);centered(f,181,141,198,aq_tr(lang,"A new little friend!","新小鱼出生啦","新小魚出生啦"),0xff92);
  }
  if(standby){
    if(idle_hud&&(a->panel==WB_AQ_SHOP||a->panel==WB_AQ_CONFIRM))aq_shop(f,a,lang,phase);
    else aq_fish_info(f,a,lang);
    return;
  }
  if(!a->panel){aq_fish_info(f,a,lang);return;}
  if(a->panel==WB_AQ_SHOP||a->panel==WB_AQ_CONFIRM){aq_shop(f,a,lang,phase);return;}
  for(int y=32;y<170;y++)for(int x=0;x<560;x++)alpha_pixel(f,x,y,0x0001,9);
  rounded(f,10,36,330,128,0x10e7);rounded(f,350,36,200,128,0x10e7);
  snprintf(label,sizeof(label),aq_tr(lang,"%u fish / next %u%%","%u 条鱼 / 新鱼 %u%%","%u 條魚 / 新魚 %u%%"),life->fish_count,wb_fish_progress(life));
  text(f,22,39,label,0xdffc,306);
  box(f,22,69,306,6,0x21cc);box(f,22,69,(int)wb_fish_progress(life)*306/100,6,0x5ed8);
  if(life->fish_count<6){
    unsigned i=life->fish_count-2;
    snprintf(label,sizeof(label),aq_tr(lang,"Meals %u/%u  Care days %u/%u","投喂 %u/%u 次  照料 %u/%u 天","投餵 %u/%u 次  照料 %u/%u 天"),life->total_feeds,wb_fish_unlock_feed[i],life->care_days,wb_fish_unlock_day[i]);
    text(f,22,81,label,0xb6d7,306);
  }else text(f,22,81,aq_tr(lang,"Your little family is complete","鱼缸大家庭已集齐","魚缸大家庭已集齊"),0xff92,306);
  text(f,22,107,aq_tr(lang,"3 feeds = 1 care day","每日喂满3次，记1天照料","每日餵滿3次，記1天照料"),0x8db4,306);
  snprintf(label,sizeof(label),aq_tr(lang,"Founders grown %u%%","首批小鱼成长 %u%%","首批小魚成長 %u%%"),wb_fish_growth_live(a,0));text(f,22,133,label,0x8db4,306);
  text(f,362,43,aq_tr(lang,"IDLE AQUARIUM","待机养鱼","待機養魚"),0xc6fa,179);
  bool on=s->aquarium_enabled;
  rounded(f,363,74,174,28,on?0x14f3:0x298b);centered(f,363,76,174,aq_tr(lang,on?"ON":"OFF",on?"已开启":"已关闭",on?"已開啟":"已關閉"),on?0xdfff:0x9d34);
  snprintf(label,sizeof(label),aq_tr(lang,"Idle %u s >","闲置 %u 秒 >","閒置 %u 秒 >"),s->clock_idle_seconds);text(f,362,108,label,0x8db4,179);
  const char *themes_en[]={"Sunny >","Coral >","Sand >","Dusk >","Fairytale >","Ink garden >","Moonlight >","Neon >"};
  const char *themes_cn[]={"水景 晴光浅滩 >","水景 珊瑚海湾 >","水景 白沙石庭 >","水景 暮色水草 >","水景 珊瑚童话 >","水景 水墨石庭 >","水景 月光洞窟 >","水景 霓虹水境 >"};
  const char *themes_tw[]={"水景 晴光淺灘 >","水景 珊瑚海灣 >","水景 白沙石庭 >","水景 暮色水草 >","水景 珊瑚童話 >","水景 水墨石庭 >","水景 月光洞窟 >","水景 霓虹水境 >"};
  if(s->clock_save_error)text(f,362,134,aq_tr(lang,"Save failed","保存失败","儲存失敗"),0xfae9,179);
  else text(f,362,134,aq_tr(lang,themes_en[theme],themes_cn[theme],themes_tw[theme]),0x9f9d,179);
}
