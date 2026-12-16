#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "wb.h"
#include "wb_blow.h"
#include "wb_levels.h"
#include "wb_status.h"
#include "wb_audio_safety.h"
#include "wb_amp.h"
#include "wb_pcm_guard.h"
#include "wb_voice_wire.h"
#include "wb_sfx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
  bool start, chat;
  unsigned epoch;
} audio_cmd_t;
typedef struct {
  size_t bytes;
  unsigned epoch;
  uint8_t pcm[1920];
} playback_t;
typedef struct {
  int32_t in[640];
  int16_t pcm[320], stereo[1920];
  int16_t vad_pcm[320];
  char encoded[900], json[1024];
} audio_buffers_t;
static QueueHandle_t commands, playback;
static portMUX_TYPE audio_mux=portMUX_INITIALIZER_UNLOCKED;
static unsigned play_epoch;
static bool output_busy;
static struct {unsigned effect,sequence;bool enabled,sand;uint32_t seen;} sfx;
void wb_audio_sfx(unsigned effect,bool enabled,bool sand,uint32_t now){
  portENTER_CRITICAL(&audio_mux);
  sfx.enabled=enabled;sfx.sand=sand;sfx.seen=now;
  if(effect){sfx.effect=effect;sfx.sequence++;}
  portEXIT_CRITICAL(&audio_mux);
}
static volatile int audio_error;
static volatile bool audio_ready;
static audio_buffers_t *buffers;
int wb_audio_last_error(void){return audio_error;}
void wb_audio_prepare_gpio(void){
  /* CTRL LOW comes before I2S pads and LCD/network initialization. */
  esp_err_t amp_error=wb_amp_init();if(amp_error!=ESP_OK)audio_error=amp_error;
  const gpio_num_t pins[]={GPIO_NUM_9,GPIO_NUM_10,GPIO_NUM_46};
  for(unsigned i=0;i<3;i++)gpio_set_level(pins[i],0);
  gpio_config_t cfg={.pin_bit_mask=(1ULL<<9)|(1ULL<<10)|(1ULL<<46),.mode=GPIO_MODE_OUTPUT};
  esp_err_t e=gpio_config(&cfg);if(e!=ESP_OK)audio_error=e;
}
void wb_audio_flush(void){portENTER_CRITICAL(&audio_mux);play_epoch++;portEXIT_CRITICAL(&audio_mux);}
bool wb_audio_play_idle(void){portENTER_CRITICAL(&audio_mux);bool busy=output_busy;portEXIT_CRITICAL(&audio_mux);return !busy&&(!playback||uxQueueMessagesWaiting(playback)==0);}
static unsigned playback_epoch(void){portENTER_CRITICAL(&audio_mux);unsigned e=play_epoch;portEXIT_CRITICAL(&audio_mux);return e;}
bool wb_audio_play_pcm(const int16_t*pcm,size_t count){
  if(!audio_ready||!playback||!pcm||!count||count>960)return false;
  playback_t*p=heap_caps_malloc(sizeof(*p),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  if(!p)return false;
  p->bytes=count*2;p->epoch=playback_epoch();memcpy(p->pcm,pcm,p->bytes);
  if(xQueueSend(playback,&p,pdMS_TO_TICKS(120))!=pdTRUE){free(p);return false;}return true;
}
static i2s_chan_handle_t mic, speaker;
static esp_err_t channel(bool rx, i2s_chan_handle_t *out) {
  i2s_chan_config_t ch =
      I2S_CHANNEL_DEFAULT_CONFIG(rx ? I2S_NUM_0 : I2S_NUM_1, I2S_ROLE_MASTER);
  ch.dma_desc_num = 4;
  ch.dma_frame_num = 160; /* 40 ms RX / 26.7 ms TX; half the old DMA storage. */
  if(!rx)ch.auto_clear_after_cb=true;
  esp_err_t e = i2s_new_channel(&ch, rx ? NULL : out, rx ? out : NULL);
  if (e != ESP_OK)
    return e;
  i2s_std_config_t cfg = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rx ? 16000 : 24000),
      .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                      I2S_SLOT_MODE_STEREO),
      .gpio_cfg = {.mclk = I2S_GPIO_UNUSED,
                   .bclk = rx ? 12 : 9,
                   .ws = rx ? 14 : 10,
                   .dout = rx ? I2S_GPIO_UNUSED : 46,
                   .din = rx ? 13 : I2S_GPIO_UNUSED}};
  if (!rx)
    cfg.slot_cfg = (i2s_std_slot_config_t)I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
        I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  e = i2s_channel_init_std_mode(*out, &cfg);
  if (e != ESP_OK) {
    i2s_del_channel(*out);
    *out = NULL;
  }
  return e;
}
static esp_err_t silent_start(audio_buffers_t *b){
  wb_amp_stream_ready(false);
  memset(b->stereo,0,sizeof(b->stereo));
  size_t loaded=0;
  esp_err_t e=i2s_channel_preload_data(speaker,b->stereo,sizeof(b->stereo),&loaded);
  if(e!=ESP_OK)return e;
  if(loaded!=4*160*4)return ESP_ERR_INVALID_SIZE;
  e=i2s_channel_enable(speaker);
  if(e==ESP_OK){
    /* Start valid zero-filled BCLK/LRCLK before allowing CTRL HIGH. */
    vTaskDelay(pdMS_TO_TICKS(2)+1);
    wb_amp_stream_ready(true);
  }
  return e;
}
static void fail_output(esp_err_t e){
  wb_amp_stream_ready(false); /* Disable the amplifier BEFORE stopping clocks. */
  audio_error=e;audio_ready=false;
  if(speaker){(void)i2s_channel_disable(speaker);(void)i2s_del_channel(speaker);speaker=NULL;}
  wb_audio_prepare_gpio();wb_audio_failed();wb_chat_fault();
}
static esp_err_t write_pcm(const int16_t *p,size_t bytes){
  const uint8_t *at=(const uint8_t *)p;
  int64_t deadline=esp_timer_get_time()+150000;
  while(bytes){
    size_t sent=0;
    esp_err_t e=i2s_channel_write(speaker,at,bytes,&sent,25);
    if(sent>bytes || (sent&3))return ESP_ERR_INVALID_SIZE;
    at+=sent;bytes-=sent;
    if(e!=ESP_OK && e!=ESP_ERR_TIMEOUT)return e;
    if(bytes && esp_timer_get_time()>=deadline)return ESP_ERR_TIMEOUT;
  }
  return ESP_OK;
}
static esp_err_t write_audible_pcm(const int16_t *pcm,size_t bytes,int volume,int64_t *last_audio){
  bool audible=false;
  if(volume>0)for(size_t i=0;i<bytes/2;i++)if(pcm[i]){audible=true;break;}
  /* Keep CTRL off for mute/silent packets. Preserve the tail of an earlier
   * packet until the 80ms drain deadline, rather than cutting it on a zero. */
  esp_err_t e=ESP_OK;
  if(volume<=0)e=wb_amp_output(false);
  else if(audible)e=wb_amp_output(true);
  if(e==ESP_OK)e=write_pcm(pcm,bytes);
  if(e==ESP_OK&&audible)*last_audio=esp_timer_get_time();
  return e;
}
static void audio_worker(void *arg) {
  (void)arg;
  bool recording = false, chat = false;
  bool ble_voice=false;
  bool wake_rx=false;
  wb_pcm_guard_t guard={0};
  wb_sfx_voice_t fx={.rng=0x918234};unsigned fx_sequence=0;bool fx_recent=false;
  int64_t started = 0;
  int64_t last_write=0;
  unsigned capture_epoch=0;
  audio_buffers_t *b=buffers;
  esp_err_t startup=silent_start(b);
  if(startup!=ESP_OK){
    fail_output(startup);
    vTaskDelete(NULL);
    return;
  }
  audio_ready=true;
  unsigned output_epoch=playback_epoch();
  while (1) {
    // One RX owner shared by local wake and local spectrum; no second I2S bus.
    bool want_wake=!recording&&audio_ready&&(wb_music_listening()||wb_blow_listening()||wb_aquarium_listening());
    if(wb_amp_should_mute(recording,want_wake,wb_volume(),esp_timer_get_time(),last_write))
      wb_amp_output(false);
    if(wake_rx&&!want_wake){i2s_channel_disable(mic);wake_rx=false;}
    if(want_wake&&!wake_rx){wake_rx=i2s_channel_enable(mic)==ESP_OK;}
    unsigned current_epoch=playback_epoch();
    if(current_epoch!=output_epoch){
      output_epoch=current_epoch;wb_pcm_guard_reset(&guard);
      wb_amp_stream_ready(false);
      if(speaker){
        esp_err_t e=i2s_channel_disable(speaker);
        if(e==ESP_OK)e=silent_start(b);
        if(e!=ESP_OK)fail_output(e);
      }
    }
    audio_cmd_t cmd;
    if (xQueueReceive(commands, &cmd, recording ? 0 : pdMS_TO_TICKS(5)) ==
        pdTRUE) {
      if (cmd.start && !recording) {
        wb_amp_output(false);
        wb_sfx_start(&fx,0);
        /* Drain synthesized audio before the microphone starts, not into ASR. */
        if(fx_recent&&audio_ready&&speaker){memset(b->stereo,0,sizeof(b->stereo));esp_err_t quiet=write_pcm(b->stereo,sizeof(b->stereo));if(quiet!=ESP_OK)fail_output(quiet);else vTaskDelay(pdMS_TO_TICKS(30));fx_recent=false;}
        if(wake_rx){i2s_channel_disable(mic);wake_rx=false;}
        if(cmd.chat && (!wb_chat_capturing()||cmd.epoch!=wb_chat_epoch()))continue;
        int link=wb_transport_data_link();
        if(!cmd.chat && link!=WB_LINK_USB && !(link==WB_LINK_BLE&&wb_transport_voice_supported())) {
          wb_audio_failed();wb_event(cmd.chat?"chat_hold":"voice_hold",1);
          continue; /* Old companions still cannot decode compressed BLE voice. */
        }
        ble_voice=!cmd.chat&&link==WB_LINK_BLE;
        esp_err_t e = mic && audio_ready ? ESP_OK : ESP_ERR_INVALID_STATE;
        /* Encoder allocation may take longer than the RX DMA ring; prepare it
         * before enabling the microphone so the first syllable cannot overflow. */
        if(e==ESP_OK&&ble_voice&&!wb_voice_wire_start())e=ESP_ERR_NO_MEM;
        if (e == ESP_OK)
          e = i2s_channel_enable(mic);
        if (e == ESP_OK) {
          recording = true;
          chat = cmd.chat;
          capture_epoch=cmd.epoch;
          started = esp_timer_get_time();
          if(!chat&&!ble_voice)wb_event("voice_hold", 1);
        } else {
          wb_audio_failed();
          if(ble_voice){wb_voice_wire_abort();wb_transport_audio_abort();}
          if(cmd.chat)wb_chat_fault();
        }
      } else if (!cmd.start && recording && cmd.chat==chat &&
                 (!chat||cmd.epoch==capture_epoch||!wb_chat_capturing())) {
        i2s_channel_disable(mic);
        recording = false;
        if(chat)wb_chat_stopped(capture_epoch);
        else if(ble_voice){if(!wb_voice_wire_finish()){wb_audio_failed();wb_transport_audio_abort();}}
        else wb_event("voice_hold",0);
      }
    }
    if (recording) {
      size_t bytes = 0;
      esp_err_t e = i2s_channel_read(mic, b->in, sizeof(b->in), &bytes, 60);
      if ((e == ESP_OK || (ble_voice&&e==ESP_ERR_TIMEOUT)) && bytes && !(bytes%8)) {
        size_t frames = bytes / 8, out = 0;
        for (size_t i = 0; i < frames; i++) {
          /* XiaoZhi NoAudioCodec uses >>12 with saturation for digital mics.
           * Preserve the original USB voice-keyboard gain independently. */
          int32_t sample=b->in[i*2]>>(chat?12:16);
          b->pcm[i]=(int16_t)(sample>32767?32767:sample<-32768?-32768:sample);
        }
        if(chat){
          wb_chat_feed(b->pcm,frames,capture_epoch);
        }
        else if(ble_voice) {
          if(!wb_voice_wire_feed(b->pcm,frames)){
            i2s_channel_disable(mic);recording=false;wb_voice_wire_abort();wb_audio_failed();wb_transport_audio_abort();
          }
        } else {
        mbedtls_base64_encode((uint8_t *)b->encoded, sizeof(b->encoded), &out,
                              (const uint8_t *)b->pcm, frames * 2);
        b->encoded[out] = 0;
        snprintf(b->json, sizeof(b->json),
                 "{\"t\":\"audio\",\"chat\":%s,\"data\":\"%s\"}",
                 chat ? "true" : "false", b->encoded);
        if (!wb_transport_send(b->json)) {
          i2s_channel_disable(mic);
          recording = false;
          wb_audio_failed();
          wb_transport_audio_abort();
        }
        }
      }
      bool ble_fault=ble_voice&&((e!=ESP_OK&&e!=ESP_ERR_TIMEOUT)||(bytes%8)||!wb_voice_wire_alive());
      if (recording &&
          ((chat?!wb_chat_capturing():ble_voice?ble_fault:wb_transport_data_link()!=WB_LINK_USB) || esp_timer_get_time() - started > 61000000)) {
        i2s_channel_disable(mic);
        recording = false;
        if(chat){wb_chat_stopped(capture_epoch);wb_chat_record_state(false);}
        else if(ble_voice){wb_voice_wire_abort();wb_audio_failed();wb_transport_audio_abort();}
        else {wb_ptt(false,false);wb_event("voice_hold",0);}
      }
    }
    if(!recording&&wake_rx){
      size_t bytes=0;
      esp_err_t e=i2s_channel_read(mic,b->in,sizeof(b->in),&bytes,25);
      if((e==ESP_OK||e==ESP_ERR_TIMEOUT)&&bytes){
        size_t frames=bytes/8;
        if(wb_music_listening()||wb_blow_listening()||wb_aquarium_listening()){
          // All local effects use the unboosted microphone signal.
          for(size_t i=0;i<frames;i++)b->pcm[i]=(int16_t)(b->in[i*2]>>16);
          wb_music_feed(b->pcm,frames);
          wb_blow_feed(b->pcm,frames);
          wb_aquarium_pcm(b->pcm,frames);
        }
      }
    }
    playback_t *p = NULL;
    if (xQueueReceive(playback, &p, 0) == pdTRUE) {
      wb_sfx_start(&fx,0);fx_recent=false; /* Conversation audio always has priority. */
      portENTER_CRITICAL(&audio_mux);output_busy=true;portEXIT_CRITICAL(&audio_mux);
      if (!recording && !want_wake && p->epoch==playback_epoch()) {
        if (audio_ready && speaker) {
          size_t samples = p->bytes / 2;
          const int16_t *src = (const int16_t *)p->pcm;
          int volume=wb_volume();
          for (size_t i = 0; i < samples; i++) {
            b->stereo[i * 2] = b->stereo[i * 2 + 1] = wb_pcm_guard_sample(&guard,src[i],volume);
          }
          esp_err_t e=write_audible_pcm(b->stereo,samples*4,volume,&last_write);
          if(e!=ESP_OK)fail_output(e);
        }
      }
      free(p);
      portENTER_CRITICAL(&audio_mux);output_busy=false;portEXIT_CRITICAL(&audio_mux);
    } else {
      unsigned effect,sequence;bool enabled,sand;uint32_t seen;
      portENTER_CRITICAL(&audio_mux);effect=sfx.effect;sequence=sfx.sequence;enabled=sfx.enabled;sand=sfx.sand;seen=sfx.seen;portEXIT_CRITICAL(&audio_mux);
      uint32_t ms=(uint32_t)(esp_timer_get_time()/1000);
      bool allowed=wb_sfx_can_play(enabled,recording,want_wake,audio_ready,speaker!=NULL,seen,ms);
      /* A game-over event can arrive during the final local microphone read.
       * Keep that single notification for the next loop; explicit recording,
       * muted/disabled UI and stale owners still discard it immediately. */
      if(sequence!=fx_sequence&&wb_sfx_event_ready(enabled,recording,want_wake,audio_ready,speaker!=NULL,seen,ms)){
        fx_sequence=sequence;wb_sfx_start(&fx,allowed?effect:0);
      }
      if(!allowed)wb_sfx_start(&fx,0);
      if(allowed&&wb_sfx_render(&fx,b->pcm,320,sand,ms)){
        portENTER_CRITICAL(&audio_mux);output_busy=true;portEXIT_CRITICAL(&audio_mux);
        int volume=wb_volume();
        for(unsigned i=0;i<320;i++)b->stereo[i*2]=b->stereo[i*2+1]=wb_pcm_guard_sample(&guard,b->pcm[i],volume);
        esp_err_t e=write_audible_pcm(b->stereo,320*4,volume,&last_write);if(e!=ESP_OK)fail_output(e);else fx_recent=true;
        portENTER_CRITICAL(&audio_mux);output_busy=false;portEXIT_CRITICAL(&audio_mux);
      }
      /* TX remains running; auto_clear_after_cb supplies digital silence on
       * underrun. Do not stop/start the clock for every network packet gap. */
      if(esp_timer_get_time()-last_write>WB_AMP_DRAIN_US){wb_amp_output(false);wb_pcm_guard_reset(&guard);fx_recent=false;}
    }
  }
}
void wb_audio_init(void) {
  buffers=heap_caps_calloc(1,sizeof(*buffers),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  commands = xQueueCreate(8, sizeof(audio_cmd_t));
  playback = xQueueCreate(16, sizeof(playback_t *));
  esp_err_t e=audio_error?audio_error:buffers && commands && playback?ESP_OK:ESP_ERR_NO_MEM;
  /* Allocate both DMA rings before network/audio sessions. RX is enabled only
   * for a recording request or the user-requested local standby wake policy. */
  if(e==ESP_OK)e=channel(true,&mic);
  if(e==ESP_OK)e=channel(false,&speaker);
  if(e==ESP_OK && xTaskCreate(audio_worker,"wb_audio",8192,NULL,6,NULL)!=pdPASS)e=ESP_ERR_NO_MEM;
  if(e!=ESP_OK){
    wb_amp_stream_ready(false);
    audio_error=e;audio_ready=false;
    if(mic){i2s_del_channel(mic);mic=NULL;}
    if(speaker){i2s_del_channel(speaker);speaker=NULL;}
    wb_audio_prepare_gpio();
    if(commands){vQueueDelete(commands);commands=NULL;}
    if(playback){vQueueDelete(playback);playback=NULL;}
    free(buffers);buffers=NULL;
  }
}
void wb_audio_record(bool start, bool chat) {
  if(chat)return; /* XiaoZhi capture is not available in the aquarium variant. */
  if(start&&!audio_ready){wb_audio_failed();if(chat)wb_chat_fault();return;}
  if (!commands)
    return;
  audio_cmd_t cmd = {.start=start,.chat=chat,.epoch=chat?wb_chat_epoch():0};
  if (xQueueSend(commands, &cmd, pdMS_TO_TICKS(10)) != pdTRUE) {
    xQueueReset(commands);
    cmd.start = false;
    xQueueSend(commands, &cmd, 0);
  }
}
void wb_audio_receive(const char *base64) {
  if (!audio_ready || !playback || strlen(base64) > 2560)
    return;
  playback_t *p =
      heap_caps_malloc(sizeof(*p), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p)
    return;
  p->epoch=playback_epoch();
  if (mbedtls_base64_decode(p->pcm, sizeof(p->pcm), &p->bytes,
                            (const uint8_t *)base64, strlen(base64)) != 0 ||
      p->bytes % 2 || xQueueSend(playback, &p, 0) != pdTRUE)
    free(p);
}
