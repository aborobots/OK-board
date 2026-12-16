#include "wb_music.h"
#include "wb_music_dsp.h"
#include "wb_music_water.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include <string.h>
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
typedef struct {wb_music_dsp_t dsp;wb_music_water_t water;wb_music_water_view_t frame;} music_engine_t;
static music_engine_t *engine;
static wb_music_view_t view;
static unsigned epoch,worker_epoch=~0u;
static int64_t last_frame;
void wb_music_init(void){engine=heap_caps_calloc(1,sizeof(*engine),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(engine)wb_music_dsp_init(&engine->dsp);view.ready=engine!=NULL;}
void wb_music_enable(bool on){portENTER_CRITICAL(&mux);on=on&&view.ready;if(on!=view.active){view.active=on;epoch++;memset(view.level,0,64);memset(view.peak,0,64);memset(&view.water,0,sizeof(view.water));view.revision++;last_frame=0;}portEXIT_CRITICAL(&mux);}
bool wb_music_listening(void){portENTER_CRITICAL(&mux);bool on=view.active&&view.ready;portEXIT_CRITICAL(&mux);return on;}
void wb_music_feed(const int16_t *pcm,size_t n){
  portENTER_CRITICAL(&mux);bool on=view.active;unsigned generation=epoch;portEXIT_CRITICAL(&mux);
  if(!on||!engine||!pcm||n>320)return;
  wb_music_dsp_t *dsp=&engine->dsp;
  // Sole writer is the existing audio task; UI never mutates DSP buffers.
  if(worker_epoch!=generation){wb_music_dsp_reset(dsp);wb_music_water_reset(&engine->water);worker_epoch=generation;}
  if(!wb_music_dsp_feed(dsp,pcm,n))return;
  wb_music_water_step(&engine->water,dsp->level,&engine->frame);
  portENTER_CRITICAL(&mux);if(view.active&&epoch==generation){memcpy(view.level,dsp->level,64);memcpy(view.peak,dsp->crest,64);view.water=engine->frame;view.revision++;last_frame=esp_timer_get_time();}portEXIT_CRITICAL(&mux);
}
void wb_music_snapshot(wb_music_view_t *out){portENTER_CRITICAL(&mux);*out=view;if(!last_frame||esp_timer_get_time()-last_frame>300000){memset(out->level,0,64);memset(out->peak,0,64);memset(&out->water,0,sizeof(out->water));}portEXIT_CRITICAL(&mux);}
