/* Codec-only worker: large external stack, internal TCB and synchronization.
 * No NVS, flash, networking, GPIO, logging or device control runs on this stack.
 * The original protocol worker retains its internal stack for those operations.
 * All job pointers stay owned by a single synchronous caller until completion.
 */
#include "wb_codec.h"
#include "esp_heap_caps.h"
#include "esp_opus_enc.h"
#include "esp_opus_dec.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include <string.h>

#define CODEC_STACK_BYTES (32 * 1024)
enum { OPEN_ENC,OPEN_DEC,ENCODE,DECODE,CLOSE,OPEN_VOICE,ENCODE_VOICE,CLOSE_VOICE };
typedef struct {int op,rate;const void *in;void *out;size_t n,capacity,written;bool ok;} job_t;
static void *encoder,*decoder,*voice_encoder;
static TaskHandle_t task;
static StaticTask_t task_control;
static QueueHandle_t jobs;
static StaticQueue_t queue_control;
static uint8_t queue_storage[sizeof(job_t *)];
static SemaphoreHandle_t lock,done;
static StaticSemaphore_t lock_control,done_control;
static volatile unsigned min_stack=CODEC_STACK_BYTES;
static volatile int last_error;

static bool run(job_t *j) {
    esp_audio_err_t e=ESP_AUDIO_ERR_OK;
    j->written=0;
    switch(j->op){
    case OPEN_ENC: case OPEN_VOICE: {
        bool voice=j->op==OPEN_VOICE;void **target=voice?&voice_encoder:&encoder;
        if(*target){esp_opus_enc_close(*target);*target=NULL;}
        esp_opus_enc_config_t c={.sample_rate=16000,.channel=1,.bits_per_sample=16,.bitrate=voice?16000:24000,
            .frame_duration=ESP_OPUS_ENC_FRAME_DURATION_60_MS,.application_mode=ESP_OPUS_ENC_APPLICATION_VOIP,
            .complexity=0,.enable_fec=false,.enable_dtx=false,.enable_vbr=!voice};
        e=esp_opus_enc_open(&c,sizeof(c),target);break;
    }
    case OPEN_DEC: {
        if(decoder){esp_opus_dec_close(decoder);decoder=NULL;}
        esp_opus_dec_cfg_t c={.sample_rate=j->rate,.channel=1,.frame_duration=ESP_OPUS_DEC_FRAME_DURATION_120_MS,.self_delimited=false};
        e=esp_opus_dec_open(&c,sizeof(c),&decoder);break;
    }
    case ENCODE: case ENCODE_VOICE: {
        void *target=j->op==ENCODE_VOICE?voice_encoder:encoder;
        if(!target)return false;
        esp_audio_enc_in_frame_t in={.buffer=(uint8_t *)j->in,.len=j->n*2};
        esp_audio_enc_out_frame_t out={.buffer=j->out,.len=j->capacity};
        e=esp_opus_enc_process(target,&in,&out);
        if(e==ESP_AUDIO_ERR_OK && out.encoded_bytes && out.encoded_bytes<=j->capacity)j->written=out.encoded_bytes;
        else {last_error=e?e:-1;return false;}
        break;
    }
    case DECODE: {
        if(!decoder)return false;
        esp_audio_dec_in_raw_t in={.buffer=(uint8_t *)j->in,.len=j->n};
        esp_audio_dec_out_frame_t out={.buffer=j->out,.len=j->capacity*2};
        esp_audio_dec_info_t info={0};
        e=esp_opus_dec_decode(decoder,&in,&out,&info);
        if(e==ESP_AUDIO_ERR_OK && in.consumed==j->n && out.decoded_size<=j->capacity*2 && !(out.decoded_size&1))j->written=out.decoded_size/2;
        else {last_error=e?e:-1;return false;}
        break;
    }
    case CLOSE_VOICE:
        if(voice_encoder){esp_opus_enc_close(voice_encoder);voice_encoder=NULL;}
        break;
    case CLOSE:
        if(encoder){esp_opus_enc_close(encoder);encoder=NULL;}
        if(decoder){esp_opus_dec_close(decoder);decoder=NULL;}
        break;
    default:return false;
    }
    last_error=e;return e==ESP_AUDIO_ERR_OK;
}
static void worker(void *unused) {
    (void)unused;job_t *j;
    for(;;){
        if(xQueueReceive(jobs,&j,portMAX_DELAY)!=pdTRUE)continue;
        j->ok=run(j);
        unsigned left=uxTaskGetStackHighWaterMark(NULL);
        if(left<min_stack)min_stack=left;
        if(left<4096){j->ok=false;last_error=-2;}
        xSemaphoreGive(done);
    }
}
bool wb_codec_init(void) {
    if(task)return true;
    StackType_t *stack=heap_caps_malloc(CODEC_STACK_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!stack)return false;
    jobs=xQueueCreateStatic(1,sizeof(job_t *),queue_storage,&queue_control);
    lock=xSemaphoreCreateMutexStatic(&lock_control);
    done=xSemaphoreCreateBinaryStatic(&done_control);
    task=xTaskCreateStatic(worker,"opus_codec",CODEC_STACK_BYTES,NULL,4,stack,&task_control);
    if(!task){heap_caps_free(stack);return false;}
    return true;
}
static bool call(job_t *j) {
    if(!task)return false;
    xSemaphoreTake(lock,portMAX_DELAY);
    /* Never timeout and abandon caller-owned buffers while codec still uses
     * them. Work is CPU-only; no external IO or unbounded data sizes here. */
    bool ok=xQueueSend(jobs,&j,portMAX_DELAY)==pdTRUE;
    if(ok){xSemaphoreTake(done,portMAX_DELAY);ok=j->ok;}
    xSemaphoreGive(lock);return ok;
}
bool wb_codec_open_encoder(void){job_t j={.op=OPEN_ENC};return call(&j);}
bool wb_codec_open_voice(void){job_t j={.op=OPEN_VOICE};return call(&j);}
void wb_codec_close_voice(void){job_t j={.op=CLOSE_VOICE};(void)call(&j);}
bool wb_codec_encode_voice(const int16_t *p,size_t n,uint8_t *out,size_t cap,size_t *written){
    if(written)*written=0;
    if(!p||n!=960||!out||!cap||cap>256||!written)return false;
    job_t j={.op=ENCODE_VOICE,.in=p,.n=n,.out=out,.capacity=cap};bool ok=call(&j);*written=j.written;return ok;
}
bool wb_codec_open_decoder(int rate){
    if(rate!=8000&&rate!=12000&&rate!=16000&&rate!=24000&&rate!=48000)return false;
    job_t j={.op=OPEN_DEC,.rate=rate};return call(&j);
}
void wb_codec_close(void){job_t j={.op=CLOSE};(void)call(&j);}
bool wb_codec_encode(const int16_t *p,size_t n,uint8_t *out,size_t cap,size_t *written){
    if(written)*written=0;
    if(!p||n!=960||!out||!cap||cap>1500||!written)return false;
    job_t j={.op=ENCODE,.in=p,.n=n,.out=out,.capacity=cap};bool ok=call(&j);*written=j.written;return ok;
}
bool wb_codec_decode(const uint8_t *p,size_t n,int16_t *out,size_t cap,size_t *samples){
    if(samples)*samples=0;
    if(!p||!n||n>1500||!out||!cap||cap>5760||!samples)return false;
    job_t j={.op=DECODE,.in=p,.n=n,.out=out,.capacity=cap};bool ok=call(&j);*samples=j.written;return ok;
}
unsigned wb_codec_stack_min(void){return min_stack;}
int wb_codec_last_error(void){return last_error;}
