#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stddef.h>
#define WB_FISH_MAX 6
#define WB_FISH_FOOD 12
#define WB_FISH_MEAL 5
#define WB_FISH_THEMES 8
#define WB_FISH_DAILY 5
#define WB_FISH_DAY_MS 86400000ULL
#define WB_FISH_QUIET_MS 700ULL
#define WB_FISH_CAVE_NEAR 80.0f
#define WB_FISH_CAVE_HOLD_MS 6500ULL
#define WB_FISH_IDLE_HUD_MS 5000ULL
#define WB_FISH_SWALLOW_MS 360ULL
#define WB_FISH_CHEW_MS 900ULL
enum {WB_FISH_CALM,WB_FISH_RETREAT,WB_FISH_DIVE,WB_FISH_SHELTER,WB_FISH_RETURN,WB_FISH_RECOVER};
/* This is a relaxed virtual pet, not real-world husbandry advice. No fish dies
 * when the owner is away. Progress requires different care days, never spam. */
typedef struct {
  uint32_t magic,version,total_feeds,care_days;
  int32_t calendar_day;
  uint8_t today,fish_count,day_cared,reserved;
  uint32_t born_feed[WB_FISH_MAX],born_day[WB_FISH_MAX];
} wb_fish_save_t;
/* New economy lives in a versioned snapshot together with the legacy life
 * record. The old 72-byte record stays readable for migration/rollback. */
typedef struct {
  uint32_t coins,saved_at,eaten[WB_FISH_MAX];
  uint16_t satiety[WB_FISH_MAX]; /* 0..10000, hundredths of a percent */
  uint8_t species[WB_FISH_MAX],decor_owned,decor_on;
} wb_fish_economy_v2_t;
typedef struct {
  uint32_t coins,saved_at,eaten[WB_FISH_MAX];
  uint16_t satiety[WB_FISH_MAX];
  uint8_t species[WB_FISH_MAX],decor_owned,decor_on;
  uint16_t growth[WB_FISH_MAX]; /* Per fish: 0..10000, awarded on swallowing. */
} wb_fish_economy_t;
typedef struct {
  uint32_t magic,version;
  wb_fish_save_t life;
  wb_fish_economy_v2_t economy;
  uint32_t theme,checksum;
} wb_fish_world_v2_t;
typedef struct {
  uint32_t magic,version;
  wb_fish_save_t life;
  wb_fish_economy_t economy;
  uint32_t theme,checksum;
} wb_fish_world_t;
_Static_assert(sizeof(wb_fish_save_t)==72,"Legacy fish save layout changed");
_Static_assert(sizeof(wb_fish_world_v2_t)==140,"Old world snapshot layout changed");
_Static_assert(offsetof(wb_fish_economy_t,growth)==sizeof(wb_fish_economy_v2_t),"Economy prefix changed");
_Static_assert(sizeof(wb_fish_world_t)==152,"World snapshot layout changed");
typedef struct {
  float x,y,vx,vy,turn,pitch,phase,bend,route_x,route_y;
  float cave_x,cave_y;
  uint64_t bite_at,response_at,fear_until;
  int target,approach;
  unsigned eaten,response,meal_eaten,meal_quota;
} wb_fish_pose_t;
typedef struct {
  float x,y,origin_x,origin_y;
  uint64_t born_at,bite_at,expires_at;
  unsigned state,eater; /* 0 absent, 1 sinking, 2 being swallowed, 3 eaten */
} wb_fish_food_t;
typedef struct {
  wb_fish_save_t save;
  wb_fish_economy_t economy;
  uint64_t now,day_started,last_feed,feed_until,gather_until,hide_until,birth_until,notice_until;
  uint64_t last_tick;
  uint64_t metabolism_at,inspect_until,shop_ready_at,idle_hud_until;
  uint32_t hunger_remainder,rng;
  float food_x,food_y;
  wb_fish_pose_t fish[WB_FISH_MAX];
  wb_fish_food_t food[WB_FISH_FOOD];
  unsigned panel,theme,notice; /* 0 calm, 1 fed, 2 full, 3 hiding, 4 settling, 5 save failed */
  unsigned selected_fish,shop_tab,shop_page,shop_item;
  bool started,active,dirty,hiding,economy_dirty,epoch_checked,meal_pending;
} wb_fish_t;
enum {WB_AQ_SCENE,WB_AQ_CARE,WB_AQ_SHOP,WB_AQ_CONFIRM};
static inline bool wb_fish_idle_hud_visible(const wb_fish_t *a){
  return a->idle_hud_until&&a->now<a->idle_hud_until;
}
enum {WB_AQ_BUY_OK,WB_AQ_BUY_OWNED,WB_AQ_BUY_POOR,WB_AQ_BUY_FULL,WB_AQ_BUY_INVALID};
static const unsigned wb_fish_prices[6]={100,100,120,160,200,240};
static const unsigned wb_coral_prices[3]={40,60,80};
static inline unsigned wb_fish_species(const wb_fish_t *a,unsigned i){return a->economy.species[i]<6?a->economy.species[i]:i%6;}
static const unsigned wb_fish_unlock_feed[4]={12,24,40,60};
static const unsigned wb_fish_unlock_day[4]={3,6,10,15};
static inline void wb_fish_defaults(wb_fish_save_t *s){
  memset(s,0,sizeof(*s));s->magic=0x46495348;s->version=1;s->fish_count=2;
}
static inline bool wb_fish_valid(const wb_fish_save_t *s){
  if(s->magic!=0x46495348||s->version!=1||s->fish_count<2||s->fish_count>6||s->today>5||s->day_cared>1||
     s->care_days>s->total_feeds/3||s->total_feeds>1000000||s->calendar_day<0||s->calendar_day>60000||s->reserved>=4)return false;
  for(unsigned i=0;i<s->fish_count;i++)if(s->born_feed[i]>s->total_feeds||s->born_day[i]>s->care_days)return false;
  return true;
}
static inline unsigned wb_fish_growth(const wb_fish_save_t *s,unsigned i){
  if(i>=s->fish_count)return 0;
  unsigned a=(s->total_feeds-s->born_feed[i])*100/12,b=(s->care_days-s->born_day[i])*100/3;
  unsigned v=a<b?a:b;return v>100?100:v;
}
static inline unsigned wb_fish_progress(const wb_fish_save_t *s){
  if(s->fish_count>=6)return 100;
  unsigned i=s->fish_count-2,a=s->total_feeds*100/wb_fish_unlock_feed[i],b=s->care_days*100/wb_fish_unlock_day[i];
  unsigned v=a<b?a:b;return v>100?100:v;
}
static inline float wb_fish_limit(float x,float low,float high){return fminf(high,fmaxf(low,x));}
static inline int wb_fish_size(const wb_fish_save_t *s,unsigned i){return 14+(int)wb_fish_growth(s,i)*10/100;}
static inline unsigned wb_fish_growth_live(const wb_fish_t *a,unsigned i){return i<a->save.fish_count?a->economy.growth[i]/100:0;}
static inline int wb_fish_size_live(const wb_fish_t *a,unsigned i){return 14+(int)wb_fish_growth_live(a,i)*10/100;}
static inline uint32_t wb_fish_random(wb_fish_t *a){
  uint32_t x=a->rng?a->rng:0x9e3779b9u;x^=x<<13;x^=x>>17;x^=x<<5;return a->rng=x;
}
static inline void wb_fish_economy_init(wb_fish_t *a){
  memset(&a->economy,0,sizeof(a->economy));a->economy.coins=100;
  for(unsigned i=0;i<6;i++){a->economy.species[i]=(uint8_t)i;a->economy.satiety[i]=6000;a->economy.growth[i]=(uint16_t)(wb_fish_growth(&a->save,i)*100);}
  a->selected_fish=WB_FISH_MAX;
}
static inline unsigned wb_fish_owned(const wb_fish_t *a,unsigned species){
  for(unsigned i=0;i<a->save.fish_count;i++)if(wb_fish_species(a,i)==species)return i;
  return WB_FISH_MAX;
}
static inline unsigned wb_fish_next_species(const wb_fish_t *a){
  for(unsigned i=0;i<6;i++)if(wb_fish_owned(a,i)==WB_FISH_MAX)return i;
  return 0;
}
static inline unsigned wb_fish_owned_count(const wb_fish_t *a,unsigned species){
  unsigned count=0;for(unsigned i=0;i<a->save.fish_count;i++)if(wb_fish_species(a,i)==species)count++;return count;
}
static inline void wb_fish_credit(wb_fish_t *a,unsigned n){
  a->economy.coins=a->economy.coins+n>9999?9999:a->economy.coins+n;a->dirty=true;
}
static inline void wb_fish_add(wb_fish_t *a,unsigned species){
  unsigned i=a->save.fish_count++;
  a->save.born_feed[i]=a->save.total_feeds;a->save.born_day[i]=a->save.care_days;
  a->economy.species[i]=(uint8_t)species;a->economy.satiety[i]=6000;a->economy.eaten[i]=0;a->economy.growth[i]=0;
  a->fish[i]=(wb_fish_pose_t){.x=438,.y=112,.turn=-1,.target=-1,.phase=(float)i};
  a->birth_until=a->now+7000;a->dirty=true;
}
static inline unsigned wb_fish_buy(wb_fish_t *a,unsigned item){
  if(item>=9)return WB_AQ_BUY_INVALID;
  unsigned price=item<6?wb_fish_prices[item]:wb_coral_prices[item-6];
  if(item>=6&&(a->economy.decor_owned&(1u<<(item-6))))return WB_AQ_BUY_OWNED;
  if(item<6&&a->save.fish_count>=WB_FISH_MAX)return WB_AQ_BUY_FULL;
  if(a->economy.coins<price)return WB_AQ_BUY_POOR;
  a->economy.coins-=price;
  if(item<6)wb_fish_add(a,item);
  else {a->economy.decor_owned|=(uint8_t)(1u<<(item-6));a->economy.decor_on|=(uint8_t)(1u<<(item-6));}
  a->dirty=true;return WB_AQ_BUY_OK;
}
static inline uint32_t wb_fish_checksum(const wb_fish_world_t *w){
  const unsigned char *p=(const unsigned char *)w;uint32_t h=2166136261u;
  for(size_t i=0;i<offsetof(wb_fish_world_t,checksum);i++)h=(h^p[i])*16777619u;
  return h;
}
static inline bool wb_fish_world_valid(const wb_fish_world_t *w){
  if(w->magic!=0x41515733||w->version!=3||w->checksum!=wb_fish_checksum(w)||!wb_fish_valid(&w->life)||
     w->theme>=WB_FISH_THEMES||w->economy.coins>9999||w->economy.decor_owned>7||
     (w->economy.decor_on&~w->economy.decor_owned)||w->economy.saved_at>4102444800u)return false;
  for(unsigned i=0;i<6;i++){
    if(w->economy.satiety[i]>10000||w->economy.species[i]>=6||w->economy.eaten[i]>1000000||w->economy.growth[i]>10000)return false;
  }
  return true;
}
static inline void wb_fish_world_pack(const wb_fish_t *a,wb_fish_world_t *w){
  memset(w,0,sizeof(*w));w->magic=0x41515733;w->version=3;w->life=a->save;w->economy=a->economy;
  w->theme=a->theme;w->checksum=wb_fish_checksum(w);
}
static inline bool wb_fish_world_migrate(const wb_fish_world_v2_t *old,wb_fish_world_t *w){
  const unsigned char *p=(const unsigned char *)old;uint32_t hash=2166136261u;
  for(size_t j=0;j<offsetof(wb_fish_world_v2_t,checksum);j++)hash=(hash^p[j])*16777619u;
  if(old->magic!=0x41515732||old->version!=2||old->checksum!=hash||!wb_fish_valid(&old->life))return false;
  unsigned seen=0;
  for(unsigned i=0;i<old->life.fish_count;i++){
    if(old->economy.species[i]>=6)return false;
    unsigned bit=1u<<old->economy.species[i];if(seen&bit)return false;seen|=bit;
  }
  memset(w,0,sizeof(*w));w->magic=0x41515733;w->version=3;w->life=old->life;w->theme=old->theme;
  memcpy(&w->economy,&old->economy,sizeof(old->economy));
  for(unsigned i=0;i<6;i++)w->economy.growth[i]=(uint16_t)(wb_fish_growth(&old->life,i)*100);
  w->checksum=wb_fish_checksum(w);return wb_fish_world_valid(w);
}
static inline void wb_fish_decay(wb_fish_t *a,uint64_t units){
  for(unsigned i=0;i<a->save.fish_count;i++){
    unsigned old=a->economy.satiety[i];a->economy.satiety[i]=(uint16_t)(units>=old?0:old-units);
    if(old!=a->economy.satiety[i])a->economy_dirty=true;
  }
}
static inline void wb_fish_wall_clock(wb_fish_t *a,uint32_t epoch){
  if(epoch<1704067200u||epoch>4102444800u)return;
  if(!a->epoch_checked){
    /* Account once, only after a trustworthy clock is available. ~0.2%/hour
       while off; never use an unset clock or a backwards correction. */
    if(a->economy.saved_at&&epoch>a->economy.saved_at){
      uint32_t seconds=epoch-a->economy.saved_at;
      uint64_t uptime=a->now/1000;seconds=uptime>=seconds?0:seconds-(uint32_t)uptime;
      if(seconds>604800)seconds=604800;
      wb_fish_decay(a,seconds/173u);
    }
    a->epoch_checked=true;
  }
  if(epoch>a->economy.saved_at){a->economy.saved_at=epoch;a->economy_dirty=true;}
}
static inline int wb_fish_hit(const wb_fish_t *a,int x,int y){
  int hit=-1;float best=1.0f;
  for(unsigned i=0;i<a->save.fish_count;i++){
    const wb_fish_pose_t *p=&a->fish[i];
    if(p->response==WB_FISH_SHELTER||((p->response==WB_FISH_DIVE||p->response==WB_FISH_RETURN)&&p->y>113&&(p->x<90||p->x>470)))continue;
    float dx=x-p->x,dy=y-p->y,c=cosf(p->pitch),s=sinf(p->pitch);
    float rx=fmaxf(24,wb_fish_size_live(a,i)*1.4f),ry=fmaxf(18,wb_fish_size_live(a,i)*.8f);
    float u=(dx*c+dy*s)/rx,v=(-dx*s+dy*c)/ry,d=u*u+v*v;
    if(d<best){best=d;hit=(int)i;}
  }
  return hit;
}
static const float wb_fish_mouth_y[6]={26,31,25,25,28,26};
static inline void wb_fish_mouth(const wb_fish_t *a,unsigned i,float *x,float *y){
  const wb_fish_pose_t *p=&a->fish[i];int size=wb_fish_size_live(a,i);
  int w=(int)(size*3*(0.35f+0.65f*fminf(1,fabsf(p->turn)))),h=size*3*56/96;
  float dx=(p->turn<0?-1:1)*((93.0f/96)-0.5f)*w,dy=(wb_fish_mouth_y[wb_fish_species(a,i)]/56-0.5f)*h;
  *x=p->x+dx*cosf(p->pitch)-dy*sinf(p->pitch);*y=p->y+dx*sinf(p->pitch)+dy*cosf(p->pitch);
}
static inline float wb_fish_mouth_open(const wb_fish_t *a,unsigned i){
  const wb_fish_pose_t *p=&a->fish[i];
  if(p->bite_at&&a->now>=p->bite_at&&a->now-p->bite_at<WB_FISH_CHEW_MS){
    float age=(float)(a->now-p->bite_at);
    if(age<WB_FISH_SWALLOW_MS)return sinf((age+140)*3.14159265f/(WB_FISH_SWALLOW_MS+140));
    return fmaxf(0,sinf((age-WB_FISH_SWALLOW_MS)*3.14159265f/230))*0.55f;
  }
  if(p->target>=0&&p->target<WB_FISH_FOOD){
    const wb_fish_food_t *food=&a->food[p->target];float x,y;wb_fish_mouth(a,i,&x,&y);
    if(food->state==1&&a->now>=food->born_at&&fabsf(p->turn)>0.6f){
      float d=hypotf(x-food->x,y-food->y);return wb_fish_limit((30-d)/28,0,0.7f);
    }
  }
  return 0;
}
static inline bool wb_fish_food_pending(const wb_fish_t *a){
  for(unsigned j=0;j<WB_FISH_FOOD;j++)if(a->food[j].state==1||a->food[j].state==2)return true;
  return false;
}
static inline unsigned wb_fish_food_opacity(const wb_fish_t *a,unsigned j){
  const wb_fish_food_t *food=&a->food[j];
  if(!food->state||food->state>=3||a->now<food->born_at)return 0;
  if(food->state==2)return (unsigned)(15*(1-wb_fish_limit((float)(a->now-food->bite_at)/WB_FISH_SWALLOW_MS,0,1)));
  if(a->now>=food->expires_at)return 0;
  return (unsigned)(15*fminf(1,(float)(food->expires_at-a->now)/900));
}
static inline void wb_fish_init(wb_fish_t *a,const wb_fish_save_t *save){
  wb_fish_save_t stored;if(save&&wb_fish_valid(save))stored=*save;else wb_fish_defaults(&stored);
  memset(a,0,sizeof(*a));a->save=stored;a->theme=stored.reserved;
  wb_fish_economy_init(a);
  for(unsigned i=0;i<6;i++){a->fish[i]=(wb_fish_pose_t){.x=170+(float)(i*65%240),.y=65+(float)(i*19%70),.vx=i%2?-14:14,.turn=i%2?-1:1,.target=-1,.phase=(float)i};}
  a->food_x=280;a->food_y=65;
}
static inline void wb_fish_roll_day(wb_fish_t *a,int32_t day,uint64_t now){
  if(!a->started){a->day_started=now;a->started=true;}
  bool next=false;
  if(day>0){
    if(!a->save.calendar_day){a->save.calendar_day=day;a->dirty=true;} /* First sync does not grant extra food. */
    else if(day>a->save.calendar_day){a->save.calendar_day=day;next=true;}
    /* Backward clock changes never reset quota or roll back progress. */
  }else if(now-a->day_started>=WB_FISH_DAY_MS){if(a->save.calendar_day)a->save.calendar_day++;next=true;}
  if(next){a->save.today=0;a->save.day_cared=0;a->day_started=now;a->dirty=true;}
}
static inline bool wb_fish_feed(wb_fish_t *a,int x,int y){
  a->food_x=x<100?100:x>460?460:(float)x;a->food_y=y<48?48:y>115?115:(float)y;
  if(a->hiding){a->notice=3;a->notice_until=a->now+2200;return false;}
  a->gather_until=a->now+7000;
  if(a->save.today>=5){a->notice=2;a->notice_until=a->now+2500;return false;}
  /* One feeding animation is one event. Repeated taps never consume the quota. */
  if((a->feed_until&&a->now<a->feed_until)||wb_fish_food_pending(a)){a->notice=4;a->notice_until=a->now+1600;return false;}
  a->last_feed=a->now;a->feed_until=a->now+7000;a->save.today++;a->save.total_feeds++;
  a->meal_pending=true;
  wb_fish_credit(a,10);
  /* Five pellets per meal. At least two fish get a share; the remaining
     shares vary with hunger and a runtime random draw, never equal growth. */
  unsigned portion=WB_FISH_MEAL;
  a->rng^=(uint32_t)a->now^(uint32_t)(a->now>>32)^a->save.total_feeds*0x85ebca6bu;
  for(unsigned j=0;j<WB_FISH_MAX;j++){a->fish[j].target=-1;a->fish[j].bite_at=0;a->fish[j].meal_eaten=0;a->fish[j].meal_quota=0;}
  for(unsigned j=0;j<portion;j++){
    unsigned weights[WB_FISH_MAX]={0},total=0;
    for(unsigned k=0;k<a->save.fish_count;k++){
      if(j<2&&a->fish[k].meal_quota)continue;
      weights[k]=100+(10000-a->economy.satiety[k])/50;total+=weights[k];
    }
    unsigned choice=wb_fish_random(a)%total;
    for(unsigned k=0;k<a->save.fish_count;k++){
      if(choice<weights[k]){a->fish[k].meal_quota++;break;}choice-=weights[k];
    }
  }
  memset(a->food,0,sizeof(a->food));
  for(unsigned j=0;j<portion;j++){
    float x=a->food_x+(float)((int)(j%5)-2)*8;
    uint64_t born=a->now+j*170;
    a->food[j]=(wb_fish_food_t){.x=x,.y=33,.origin_x=x,.born_at=born,.expires_at=born+11000+j*140,.state=1};
  }
  if(a->save.today>=3&&!a->save.day_cared){a->save.day_cared=1;a->save.care_days++;wb_fish_credit(a,20);}
  unsigned i=a->save.fish_count-2;
  if(i<4&&a->save.total_feeds>=wb_fish_unlock_feed[i]&&a->save.care_days>=wb_fish_unlock_day[i]&&wb_fish_growth_live(a,0)>=100){
    wb_fish_add(a,wb_fish_next_species(a));
  }
  a->notice=1;a->notice_until=a->now+2400;a->dirty=true;return true;
}
static inline float wb_fish_bezier(float start,float control,float end,float t){float q=1-t;return q*q*start+2*q*t*control+t*t*end;}
static inline void wb_fish_react(wb_fish_pose_t *p,unsigned response,uint64_t now){
  p->response=response;p->response_at=now;p->route_x=p->x;p->route_y=p->y;
  p->target=-1;p->bite_at=0;
}
static inline void wb_fish_step(wb_fish_t *a,uint64_t now,int32_t day,bool loud){
  wb_fish_roll_day(a,day,now);a->now=now;
  if(a->metabolism_at&&now>=a->metabolism_at){
    uint64_t elapsed=now-a->metabolism_at;if(elapsed>WB_FISH_DAY_MS)elapsed=WB_FISH_DAY_MS;
    /* Balance against the five-feeds/day quota: full to empty takes 48 active
       hours, not a few hours. Other pages drain at one tenth the rate. */
    uint64_t units=elapsed*(a->active?10:1)+a->hunger_remainder;
    wb_fish_decay(a,units/172800);a->hunger_remainder=(uint32_t)(units%172800);
  }
  a->metabolism_at=now;
  if(a->inspect_until&&now>=a->inspect_until){a->selected_fish=WB_FISH_MAX;a->inspect_until=0;}
  if(a->idle_hud_until&&!wb_fish_idle_hud_visible(a)){
    a->idle_hud_until=0;
    if(a->panel==WB_AQ_SHOP||a->panel==WB_AQ_CONFIRM)a->panel=WB_AQ_SCENE;
  }
  float dt=a->last_tick?(float)(now-a->last_tick)/1000.0f:0.05f;if(dt>0.1f)dt=0.05f;a->last_tick=now;
  if(loud&&a->active){
    a->feed_until=0;a->gather_until=0;a->notice=0;a->notice_until=0;
    /* A fright stops pursuit, not the falling pellets. Already bitten food
       finishes swallowing; the rest settles independently or is eaten later. */
    for(unsigned i=0;i<a->save.fish_count;i++){
      wb_fish_pose_t *p=&a->fish[i];p->target=-1;p->bite_at=0;
      if(p->response==WB_FISH_DIVE||p->response==WB_FISH_SHELTER){p->fear_until=now+WB_FISH_CAVE_HOLD_MS;continue;}
      float cave=p->x<279.5f?55:504,depth=137+(float)(i%3)*2;
      if(hypotf(p->x-cave,p->y-depth)<=WB_FISH_CAVE_NEAR){
        p->cave_x=cave;p->cave_y=depth;wb_fish_react(p,WB_FISH_DIVE,now);
        p->fear_until=now+WB_FISH_CAVE_HOLD_MS;
      }else{
        if(p->response!=WB_FISH_RETREAT){p->cave_x=cave;p->cave_y=depth;wb_fish_react(p,WB_FISH_RETREAT,now);}
        p->fear_until=now+WB_FISH_QUIET_MS;
      }
    }
  }
  a->hiding=false;a->hide_until=0;
  bool feeding=wb_fish_food_pending(a);
  for(unsigned j=0;j<WB_FISH_FOOD;j++){
    wb_fish_food_t *food=&a->food[j];
    if(food->state==1&&now>=food->born_at){
      if(now>=food->expires_at){food->state=0;continue;}
      float age=(float)(now-food->born_at)/1000;
      food->x=food->origin_x+sinf(age*1.4f+j)*2;food->y=fminf(139,33+age*(11+j%3));
    }
  }
  bool claimed[WB_FISH_FOOD]={0};
  for(unsigned i=0;i<a->save.fish_count;i++){
    wb_fish_pose_t *p=&a->fish[i];float tx,ty,speed;
    if(p->response==WB_FISH_RETREAT&&now>=p->fear_until)wb_fish_react(p,WB_FISH_RECOVER,now);
    if(p->response==WB_FISH_DIVE&&hypotf(p->x-p->cave_x,p->y-p->cave_y)<6)wb_fish_react(p,WB_FISH_SHELTER,now);
    if(p->response==WB_FISH_SHELTER&&now>=p->fear_until&&now-p->response_at>=600)wb_fish_react(p,WB_FISH_RETURN,now);
    if((p->response==WB_FISH_RETURN&&now-p->response_at>=3000)||
       (p->response==WB_FISH_RECOVER&&now-p->response_at>=1400))p->response=WB_FISH_CALM;
    bool frightened=p->response==WB_FISH_RETREAT||p->response==WB_FISH_DIVE||p->response==WB_FISH_SHELTER;
    if(frightened){a->hiding=true;if(p->fear_until>a->hide_until)a->hide_until=p->fear_until;}
    bool chewing=p->bite_at&&now-p->bite_at<WB_FISH_CHEW_MS;
    if(p->target>=0&&(!feeding||a->food[p->target].state!=1||claimed[p->target]||now<a->food[p->target].born_at))p->target=-1;
    bool appetite=p->meal_eaten<p->meal_quota;
    if(!appetite)p->target=-1;
    if(feeding&&!frightened&&!chewing&&p->target<0&&appetite){
      float best=1e9f;
      for(unsigned j=0;j<WB_FISH_FOOD;j++){
        const wb_fish_food_t *food=&a->food[j];if(food->state!=1||claimed[j]||now<food->born_at)continue;
        float d=(p->x-food->x)*(p->x-food->x)+(p->y-food->y)*(p->y-food->y);
        if(d<best){best=d;p->target=(int)j;}
      }
      if(p->target>=0)p->approach=a->food[p->target].x>=p->x?1:-1;
    }
    if(p->target>=0)claimed[p->target]=true;
    if(p->response==WB_FISH_RETREAT||p->response==WB_FISH_DIVE){
      float distance=hypotf(p->route_x-p->cave_x,p->route_y-p->cave_y);
      float duration=p->response==WB_FISH_DIVE?fmaxf(220,distance*7):fmaxf(500,distance*5);
      float t=wb_fish_limit((float)(now-p->response_at)/duration+0.16f,0,1);
      float endx=p->cave_x,endy=p->cave_y;
      /* A far-away fish initially heads toward the entrance, not inside it.
         Only a fresh loud sample near the cave commits it to hiding. */
      if(p->response==WB_FISH_RETREAT){
        endx+=(p->route_x-p->cave_x)*64/(distance+0.01f);
        endy+=(p->route_y-p->cave_y)*64/(distance+0.01f);
      }
      float arch=p->response==WB_FISH_DIVE?fminf(16,distance*.2f):36;
      tx=wb_fish_bezier(p->route_x,p->route_x+(endx-p->route_x)*.30f,endx,t);
      ty=wb_fish_bezier(p->route_y,fmaxf(38,p->route_y-arch),endy,t);speed=120;
    }
    else if(p->response==WB_FISH_SHELTER){tx=p->cave_x;ty=p->cave_y;speed=18;}
    else if(chewing){tx=p->x;ty=p->y;speed=0;}
    else if(p->target>=0){
      const wb_fish_food_t *food=&a->food[p->target];
      tx=food->x-p->approach*wb_fish_size_live(a,i)*1.35f;ty=food->y-(wb_fish_mouth_y[wb_fish_species(a,i)]/56-0.5f)*wb_fish_size_live(a,i)*1.75f;speed=82;
    }
    else if(now<a->gather_until){tx=a->food_x+(float)((int)i*12-18);ty=a->food_y+(float)(i%2)*12;speed=40;}
    else if(p->response==WB_FISH_RETURN||p->response==WB_FISH_RECOVER){
      bool emerge=p->response==WB_FISH_RETURN;
      float t=wb_fish_limit((float)(now-p->response_at)/(emerge?2600:1400)+0.12f,0,1);
      float end=emerge?150+i*48:wb_fish_limit(p->route_x+(p->cave_x<280?50:-50),130,430);
      tx=wb_fish_bezier(p->route_x,p->route_x+(end-p->route_x)*0.18f,end,t);
      ty=wb_fish_bezier(p->route_y,82,67+(float)(i%3)*17,t);speed=emerge?22+t*32:18+t*10;
    }
    else {float t=(float)(now%900000)/1000.0f;
      tx=280+sinf(t*(0.13f+i*0.007f)+i*2.1f)*(125+i*9);
      ty=77+sinf(t*(0.22f+i*0.015f)+i*1.3f)*27+(float)(i%3)*13;speed=(16+i*2)*(a->economy.satiety[i]<1500?.65f:a->economy.satiety[i]<4000?.85f:1);}
    float dx=tx-p->x,dy=ty-p->y,d=hypotf(dx,dy),slow=fminf(1,d/(p->target>=0?10:18));
    float gain=fminf(1,dt*(frightened?7:5));
    p->vx+=(dx/(d+0.01f)*speed*slow-p->vx)*gain;p->vy+=(dy/(d+0.01f)*speed*slow-p->vy)*gain;
    p->x=wb_fish_limit(p->x+p->vx*dt,40,520);p->y=wb_fish_limit(p->y+p->vy*dt,38,143);
    float old_turn=p->turn,aim=fabsf(p->vx)>1?(p->vx>0?1:-1):p->turn;
    if(chewing)aim=p->turn;
    if((p->response==WB_FISH_DIVE||p->response==WB_FISH_SHELTER)&&d<4)aim=p->cave_x<280?-1:1;
    if(p->target>=0&&d<35)aim=(float)p->approach;
    p->turn+=(aim-p->turn)*fminf(1,dt*(frightened?8:6));
    float pitch=atan2f(p->vy,fabsf(p->vx)+12)*(p->turn<0?-1:1);
    if(p->target>=0&&d<28)pitch=0;
    if(chewing)pitch=p->pitch; /* Hold the mouth at the caught pellet while swallowing. */
    p->pitch+=(wb_fish_limit(pitch,-0.58f,0.58f)-p->pitch)*fminf(1,dt*5);
    p->bend+=((p->turn-old_turn)/(dt+0.001f)*0.14f-p->bend)*fminf(1,dt*8);
    p->phase+=dt*(5.2f+fminf(100,hypotf(p->vx,p->vy))*0.09f);
    if(p->phase>1000)p->phase-=1000;
    if(p->target>=0&&!chewing){
      wb_fish_food_t *food=&a->food[p->target];float mx,my;wb_fish_mouth(a,i,&mx,&my);
      if(hypotf(mx-food->x,my-food->y)<8&&fabsf(p->turn)>0.65f){
        food->state=2;food->eater=i;food->bite_at=now;food->origin_x=food->x;food->origin_y=food->y;
        p->bite_at=now;p->target=-1;p->vx=0;p->vy=0;
      }
    }
  }
  for(unsigned j=0;j<WB_FISH_FOOD;j++){
    wb_fish_food_t *food=&a->food[j];if(food->state!=2)continue;
    float mx,my;wb_fish_mouth(a,food->eater,&mx,&my);float u=wb_fish_limit((float)(now-food->bite_at)/WB_FISH_SWALLOW_MS,0,1);
    food->x=food->origin_x+(mx-food->origin_x)*u;food->y=food->origin_y+(my-food->origin_y)*u;
    if(u>=1){
      food->state=3;unsigned i=food->eater;a->fish[i].eaten++;a->fish[i].meal_eaten++;
      if(a->economy.eaten[i]<1000000)a->economy.eaten[i]++;
      unsigned sat=a->economy.satiety[i]+(wb_fish_size_live(a,i)<20?900:700);
      unsigned growth=a->economy.growth[i]+120+wb_fish_random(a)%141;
      a->economy.growth[i]=(uint16_t)(growth>10000?10000:growth);
      a->economy.satiety[i]=(uint16_t)(sat>10000?10000:sat);a->economy_dirty=true;
    }
  }
  if(a->meal_pending&&!wb_fish_food_pending(a)&&(!a->feed_until||now>=a->feed_until+250)){
    a->meal_pending=false;a->dirty=true; /* Persist the actual swallowed food at meal end. */
  }
}
static inline void wb_fish_tick(wb_fish_t *a,uint64_t now,int32_t day,bool loud){
  /* Fish motion and food share the same clock, including a slow LCD frame.
     Previously a >100ms frame moved fish by just 50ms while food fell by the
     full interval. Small integration steps retain mouth collision accuracy.
     Bound work after a long pause; hunger and pellet age still use wall time. */
  if(!a->last_tick||now<=a->last_tick){wb_fish_step(a,now,day,loud);return;}
  uint64_t elapsed=now-a->last_tick,at=elapsed>500?now-500:a->last_tick;
  do {
    uint64_t left=now-at;at+=left>50?50:left;
    wb_fish_step(a,at,day,loud);loud=false;
  }while(at<now);
}
/* Local loudness event detector: DC rejection + quiet baseline + 80ms hold.
 * No wake word model, speech recognition, recording buffer or network upload. */
typedef struct {float dc,energy,noise;unsigned samples,windows,hot;bool event;} wb_fish_sound_t;
static inline void wb_fish_sound_feed(wb_fish_sound_t *d,const int16_t *pcm,unsigned n){
  for(unsigned i=0;i<n;i++){
    d->dc+=(pcm[i]-d->dc)*0.02f;float v=pcm[i]-d->dc;d->energy+=v*v;
    if(++d->samples<320)continue;
    float rms=sqrtf(d->energy/320);d->samples=0;d->energy=0;d->windows++;
    if(d->windows<=75){d->noise=d->noise*0.94f+rms*0.06f;continue;}
    float threshold=fmaxf(420,d->noise*4.5f+120);
    if(rms>threshold){if(++d->hot>=4){d->event=true;d->hot=0;}}
    else {d->hot=0;d->noise+=(rms-d->noise)*0.004f;}
  }
}
