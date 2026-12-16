#include "wb.h"
#include "wb_aquarium.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include <time.h>
static SemaphoreHandle_t fish_lock;
static wb_fish_t tank;
static wb_fish_sound_t sound;
static portMUX_TYPE sound_mux=portMUX_INITIALIZER_UNLOCKED;
static bool listening,loud;
static unsigned sound_epoch,worker_epoch;
static bool splash_pending,sound_flush;
static uint64_t splash_at,sound_muted_until;
static uint64_t retry_at;
static uint64_t persisted_at;
void wb_aquarium_init(void){
  fish_lock=xSemaphoreCreateMutex();assert(fish_lock);
  wb_fish_save_t save={0};wb_fish_world_t world={0};bool has_world=false,migrated=false;
  nvs_handle_t n;size_t size=sizeof(save);uint8_t theme=255;
  if(nvs_open("aquarium",NVS_READONLY,&n)==ESP_OK){
    if(nvs_get_blob(n,"life",&save,&size)!=ESP_OK||size!=sizeof(save))memset(&save,0,sizeof(save));
    if(nvs_get_u8(n,"theme",&theme)!=ESP_OK)theme=255;
    size=sizeof(world);
    has_world=nvs_get_blob(n,"world3",&world,&size)==ESP_OK&&size==sizeof(world)&&wb_fish_world_valid(&world);
    if(!has_world){
      wb_fish_world_v2_t old={0};size=sizeof(old);
      migrated=nvs_get_blob(n,"world2",&old,&size)==ESP_OK&&size==sizeof(old)&&wb_fish_world_migrate(&old,&world);
      has_world=migrated;
    }
    nvs_close(n);
  }
  wb_fish_init(&tank,has_world?&world.life:&save);
  if(has_world){tank.economy=world.economy;tank.theme=world.theme;tank.dirty=migrated;}
  else {if(theme<WB_FISH_THEMES)tank.theme=theme;tank.dirty=true;}
  retry_at=persisted_at=0;
  portENTER_CRITICAL(&sound_mux);
  listening=loud=splash_pending=sound_flush=false;splash_at=sound_muted_until=0;sound_epoch++;
  portEXIT_CRITICAL(&sound_mux);
}
bool wb_aquarium_splash_active(void){
  uint64_t now=(uint64_t)esp_timer_get_time()/1000;
  portENTER_CRITICAL(&sound_mux);bool on=listening&&now<sound_muted_until;portEXIT_CRITICAL(&sound_mux);return on;
}
bool wb_aquarium_listening(void){
  uint64_t now=(uint64_t)esp_timer_get_time()/1000;
  portENTER_CRITICAL(&sound_mux);bool on=listening&&now>=sound_muted_until;portEXIT_CRITICAL(&sound_mux);return on;
}
bool wb_aquarium_take_splash(bool enabled){
  uint64_t now=(uint64_t)esp_timer_get_time()/1000;
  portENTER_CRITICAL(&sound_mux);
  bool play=splash_pending&&enabled&&listening;splash_pending=false;
  if(play){sound_muted_until=now+800;loud=false;sound_flush=true;}
  portEXIT_CRITICAL(&sound_mux);return play;
}
void wb_aquarium_pcm(const int16_t *pcm,size_t count){
  uint64_t now=(uint64_t)esp_timer_get_time()/1000;
  portENTER_CRITICAL(&sound_mux);
  bool on=listening&&now>=sound_muted_until,flush=on&&sound_flush;unsigned epoch=sound_epoch;
  if(on)sound_flush=false;
  portEXIT_CRITICAL(&sound_mux);
  if(!on)return;
  if(epoch!=worker_epoch){memset(&sound,0,sizeof(sound));worker_epoch=epoch;}
  else if(flush){sound.samples=sound.hot=0;sound.energy=0;sound.event=false;}
  wb_fish_sound_feed(&sound,pcm,(unsigned)count);
  if(sound.event){sound.event=false;portENTER_CRITICAL(&sound_mux);if(listening&&epoch==sound_epoch&&now>=sound_muted_until)loud=true;portEXIT_CRITICAL(&sound_mux);}
}
void wb_aquarium_tick(bool active){
  portENTER_CRITICAL(&sound_mux);
  if(active!=listening){listening=active;sound_epoch++;loud=false;splash_pending=false;sound_muted_until=0;}
  bool startled=loud;loud=false;portEXIT_CRITICAL(&sound_mux);
  time_t stamp=time(NULL);struct tm ti={0};int32_t day=0;
  if(stamp>=1704067200&&localtime_r(&stamp,&ti)&&ti.tm_year<200){
    /* Account for the configured local timezone, not UTC date boundaries. */
    day=(int32_t)((stamp-(ti.tm_hour*3600+ti.tm_min*60+ti.tm_sec)+43200)/86400);
  }
  uint64_t now=(uint64_t)esp_timer_get_time()/1000;
  xSemaphoreTake(fish_lock,portMAX_DELAY);tank.active=active;
  unsigned before[WB_FISH_MAX]={0};
  for(unsigned i=0;i<tank.save.fish_count;i++)before[i]=tank.fish[i].response;
  wb_fish_tick(&tank,now,day,startled);
  bool turning=false;
  for(unsigned i=0;i<tank.save.fish_count;i++)if(startled&&active&&
      (before[i]==WB_FISH_CALM||before[i]==WB_FISH_RECOVER||before[i]==WB_FISH_RETURN)&&
      (tank.fish[i].response==WB_FISH_RETREAT||tank.fish[i].response==WB_FISH_DIVE||tank.fish[i].response==WB_FISH_SHELTER))turning=true;
  if(turning&&(!splash_at||now-splash_at>=2000)){
    portENTER_CRITICAL(&sound_mux);splash_pending=true;splash_at=now;portEXIT_CRITICAL(&sound_mux);
  }
  if(day)wb_fish_wall_clock(&tank,(uint32_t)stamp);
  /* Every transaction is saved promptly; passive hunger uses a 60s checkpoint
     to avoid a flash write per frame. NVS replaces one complete world blob. */
  bool checkpoint=tank.economy_dirty&&now-persisted_at>=60000;
  if((tank.dirty||checkpoint)&&now>=retry_at){
    nvs_handle_t n;esp_err_t e=nvs_open("aquarium",NVS_READWRITE,&n);
    if(e==ESP_OK){
      wb_fish_world_t world;wb_fish_world_pack(&tank,&world);
      e=nvs_set_blob(n,"world3",&world,sizeof(world));
      if(e==ESP_OK)e=nvs_commit(n);
      nvs_close(n);
    }
    if(e==ESP_OK){tank.dirty=false;tank.economy_dirty=false;retry_at=0;persisted_at=now;}
    else {retry_at=now+10000;tank.notice=5;tank.notice_until=now+10000;}
  }
  xSemaphoreGive(fish_lock);
}
void wb_aquarium_snapshot(wb_fish_t *out){xSemaphoreTake(fish_lock,portMAX_DELAY);*out=tank;xSemaphoreGive(fish_lock);}
void wb_aquarium_reset_panel(void){xSemaphoreTake(fish_lock,portMAX_DELAY);tank.panel=0;tank.selected_fish=WB_FISH_MAX;tank.inspect_until=0;tank.idle_hud_until=0;xSemaphoreGive(fish_lock);}
static void aquarium_water_tap(int x,int y){
  int hit=wb_fish_hit(&tank,x,y);
  if(hit>=0){tank.selected_fish=(unsigned)hit;tank.inspect_until=tank.now+8000;return;}
  if(tank.inspect_until){tank.selected_fish=WB_FISH_MAX;tank.inspect_until=0;return;}
  wb_fish_feed(&tank,x,y);
}
void wb_aquarium_tap(int x,int y,bool standby){
  if(x<0||x>=560||y<0||y>=170)return;
  bool leave=false,toggle=false,delay=false;
  xSemaphoreTake(fish_lock,portMAX_DELAY);
  if(standby){
    /* No invisible shop/back/care targets. The first blank tap reveals only;
       a fish tap can still inspect it directly without consuming a meal. */
    if(tank.panel==WB_AQ_CARE)tank.panel=WB_AQ_SCENE;
    bool visible=wb_fish_idle_hud_visible(&tank);
    tank.idle_hud_until=tank.now+WB_FISH_IDLE_HUD_MS;
    if(!visible){
      tank.panel=WB_AQ_SCENE;
      if(y>=34&&wb_fish_hit(&tank,x,y)>=0)aquarium_water_tap(x,y);
      if(tank.inspect_until>tank.idle_hud_until)tank.idle_hud_until=tank.inspect_until;
      xSemaphoreGive(fish_lock);return;
    }
  }
  if(tank.inspect_until){tank.inspect_until=0;tank.selected_fish=WB_FISH_MAX;}
  else if(y<34){
    if(standby){
      if(x>=390&&x<478){tank.panel=tank.panel==WB_AQ_SHOP||tank.panel==WB_AQ_CONFIRM?WB_AQ_SCENE:WB_AQ_SHOP;tank.shop_page=0;}
    }else{
      if(x<90){if(tank.panel)tank.panel=0;else leave=true;}
      else if(x>=480)tank.panel=tank.panel==WB_AQ_CARE?WB_AQ_SCENE:WB_AQ_CARE;
      else if(x>=390){tank.panel=tank.panel==WB_AQ_SHOP?WB_AQ_SCENE:WB_AQ_SHOP;tank.shop_page=0;}
    }
  }
  else if(tank.panel==WB_AQ_CONFIRM){
    if(y>=120&&x>=115&&x<275)tank.panel=WB_AQ_SHOP;
    else if(y>=120&&x>=285&&x<445&&tank.now>=tank.shop_ready_at){
      unsigned item=tank.shop_item;
      if(item>=6&&item<9&&(tank.economy.decor_owned&(1u<<(item-6)))){
        tank.economy.decor_on^=(uint8_t)(1u<<(item-6));tank.dirty=true;tank.panel=WB_AQ_SHOP;
      }else{
        unsigned result=wb_fish_buy(&tank,item);
        if(result==WB_AQ_BUY_OK){tank.panel=WB_AQ_SHOP;tank.notice=6;tank.notice_until=tank.now+1800;}
      }
    }
  }
  else if(tank.panel==WB_AQ_SHOP){
    if(y>=34&&y<64){
      if(x<100){tank.shop_tab=0;tank.shop_page=0;}
      else if(x<200){tank.shop_tab=1;tank.shop_page=0;}
      else if(x>=460&&tank.shop_tab==0)tank.shop_page^=1;
    }else if(y>=65){
      unsigned col=(unsigned)x/186;
      if(col<3){tank.shop_item=tank.shop_tab?6+col:tank.shop_page*3+col;tank.panel=WB_AQ_CONFIRM;tank.shop_ready_at=tank.now+300;}
    }
  }
  else if(tank.panel==WB_AQ_CARE){
    if(x>=350&&y>=40&&y<103)toggle=true;
    else if(x>=350&&y>=103&&y<134)delay=true;
    else if(x>=350&&y>=134&&y<170){
      tank.theme=(tank.theme+1)%WB_FISH_THEMES;
      /* Keep the old life blob valid even if firmware rolls back to 23.0.1. */
      if(tank.theme<4)tank.save.reserved=(uint8_t)tank.theme;
      tank.dirty=true;
    }
  }
  else if(y>=34)aquarium_water_tap(x,y);
  if(standby&&tank.inspect_until>tank.idle_hud_until)tank.idle_hud_until=tank.inspect_until;
  xSemaphoreGive(fish_lock);
  if(leave)wb_aquarium_exit();
  if(toggle)wb_aquarium_standby_toggle();
  if(delay)wb_clock_setting(1);
}
void wb_aquarium_key(unsigned pressed){
  bool leave=false;
  xSemaphoreTake(fish_lock,portMAX_DELAY);
  if(pressed&1u){
    if(tank.inspect_until){tank.inspect_until=0;tank.selected_fish=WB_FISH_MAX;}
    else if(tank.panel)tank.panel=tank.panel==WB_AQ_CONFIRM?WB_AQ_SHOP:WB_AQ_SCENE;
    else leave=true;
  }else if(pressed&2u){tank.inspect_until=0;tank.selected_fish=WB_FISH_MAX;tank.panel=tank.panel==WB_AQ_CARE?WB_AQ_SCENE:WB_AQ_CARE;}
  else if(pressed&4u){tank.panel=0;tank.inspect_until=0;tank.selected_fish=WB_FISH_MAX;wb_fish_feed(&tank,280,68);}
  xSemaphoreGive(fish_lock);
  if(leave)wb_aquarium_exit();
}
