/* BLE microphone transport only. No cloud, playback, GPIO or text injection.
 * Single owner: audio_worker. Opus runs on the existing PSRAM codec stack. */
#include "wb.h"
#include "wb_codec.h"
#include "wb_status.h"
#include "wb_voice_wire.h"
#include "wb_voice_stream.h"
#include "esp_heap_caps.h"
#include "mbedtls/base64.h"
#include <stdio.h>
#include <stdlib.h>
typedef struct {wb_voice_stream_t stream;uint32_t generation;uint8_t packet[256];char base64[345],json[512];} wire_t;
static wire_t *wire;
static unsigned next_id;
static volatile unsigned cancelled_id;
void wb_voice_wire_cancel(unsigned id){cancelled_id=id;}
bool wb_voice_wire_alive(void) {
  return wire&&cancelled_id!=wire->stream.id&&wb_transport_data_link()==WB_LINK_BLE&&wb_transport_generation()==wire->generation;
}
static bool send_json(void){return wb_voice_wire_alive()&&wb_transport_send_generation(wire->json,wire->generation);}
static void clear(void){wb_codec_close_voice();if(wire){memset(wire,0,sizeof(*wire));free(wire);wire=NULL;}}
void wb_voice_wire_abort(void){
  if(wire){snprintf(wire->json,sizeof(wire->json),"{\"t\":\"voice_abort\",\"id\":%u}",wire->stream.id);send_json();}
  clear();
}
bool wb_voice_wire_start(void){
  if(wire)wb_voice_wire_abort();
  uint32_t generation=wb_transport_voice_generation();if(!generation)return false;
  wire=heap_caps_calloc(1,sizeof(*wire),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  if(!wire)return false;
  wire->generation=generation;
  if(++next_id>0x7fffffffu)next_id=1;
  wire->stream.id=next_id;
  cancelled_id=0;
  if(!wb_codec_open_voice()){clear();return false;}
  snprintf(wire->json,sizeof(wire->json),"{\"t\":\"voice_begin\",\"v\":2,\"id\":%u,\"codec\":\"opus\",\"rate\":16000,\"frame_ms\":60}",next_id);
  if(!send_json()){clear();return false;}return true;
}
static bool packet(const int16_t *pcm,unsigned samples,unsigned seq,void *ctx){
  (void)ctx;size_t n=0,encoded=0;
  if(!wb_voice_wire_alive()||!wb_codec_encode_voice(pcm,960,wire->packet,sizeof(wire->packet),&n))return false;
  if(mbedtls_base64_encode((uint8_t*)wire->base64,sizeof(wire->base64),&encoded,wire->packet,n))return false;
  wire->base64[encoded]=0;
  int length=snprintf(wire->json,sizeof(wire->json),"{\"t\":\"voice_data\",\"id\":%u,\"seq\":%u,\"samples\":%u,\"data\":\"%s\"}",wire->stream.id,seq,samples,wire->base64);
  return length>0&&(size_t)length<sizeof(wire->json)&&send_json();
}
bool wb_voice_wire_feed(const int16_t *pcm,size_t n){return wb_voice_wire_alive()&&wb_voice_stream_feed(&wire->stream,pcm,n,packet,NULL);}
bool wb_voice_wire_finish(void){
  if(!wb_voice_wire_alive()||!wb_voice_stream_emit(&wire->stream,packet,NULL)){wb_voice_wire_abort();return false;}
  snprintf(wire->json,sizeof(wire->json),"{\"t\":\"voice_end\",\"id\":%u,\"frames\":%u,\"samples\":%u}",wire->stream.id,wire->stream.seq,wire->stream.total);
  bool ok=send_json();if(!ok){wb_voice_wire_abort();return false;}clear();return true;
}
