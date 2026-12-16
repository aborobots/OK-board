#include "wb_blow.h"
#include "wb_blow_dsp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static wb_blow_view_t view;
static wb_blow_dsp_t dsp;
static unsigned epoch,worker_epoch=~0u;
static int64_t last;
void wb_blow_enable(bool on){portENTER_CRITICAL(&mux);if(on!=view.active){view=(wb_blow_view_t){.active=on};last=0;epoch++;}portEXIT_CRITICAL(&mux);}
bool wb_blow_listening(void){portENTER_CRITICAL(&mux);bool on=view.active;portEXIT_CRITICAL(&mux);return on;}
void wb_blow_feed(const int16_t *pcm,size_t n){
  portENTER_CRITICAL(&mux);bool on=view.active;unsigned e=epoch;portEXIT_CRITICAL(&mux);
  if(!on||!pcm)return;
  if(worker_epoch!=e){wb_blow_reset(&dsp);worker_epoch=e;}
  wb_blow_process(&dsp,pcm,n);
  portENTER_CRITICAL(&mux);if(view.active&&e==epoch){view.ready=dsp.windows>50;view.level=dsp.level;last=esp_timer_get_time();}portEXIT_CRITICAL(&mux);
}
wb_blow_view_t wb_blow_snapshot(void){portENTER_CRITICAL(&mux);wb_blow_view_t v=view;v.signal=last&&esp_timer_get_time()-last<300000;if(!v.signal)v.level=0;portEXIT_CRITICAL(&mux);return v;}
