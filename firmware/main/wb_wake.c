/* Local-only WakeNet worker. It never sends PCM/text or calls the network.
 * The existing audio task is the only owner of I2S RX. */
#include "wb_wake.h"
#include "wb.h"
#include "wb_wake_logic.h"
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "model_path.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
enum { WAKE_STACK=32768, WAKE_QUEUE=8, WAKE_CHUNK=320, WAKE_MAX_FRAME=1024 };
typedef struct {unsigned epoch;size_t n;int16_t pcm[WAKE_CHUNK];} wake_chunk_t;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static bool enabled,ready,latched,pending;
static unsigned generation,detections,drops,stack_min;
static unsigned init_heap_before,init_heap_after,inferences;
static int error;
static int64_t ready_at;
static QueueHandle_t queue;
static StaticQueue_t queue_control;
static StaticTask_t task_control;
extern const uint8_t wake_model_start[] asm("_binary_wb_wake_model_bin_start");
static void fault(int code){portENTER_CRITICAL(&mux);error=code;ready=false;pending=false;portEXIT_CRITICAL(&mux);}
void wb_wake_enable(bool on){
    portENTER_CRITICAL(&mux);
    if(enabled!=on){enabled=on;generation++;pending=false;latched=false;ready_at=esp_timer_get_time()+1000000;}
    portEXIT_CRITICAL(&mux);
}
bool wb_wake_listening(void){
    portENTER_CRITICAL(&mux);bool on=enabled&&ready&&!latched&&esp_timer_get_time()>=ready_at;portEXIT_CRITICAL(&mux);return on;
}
void wb_wake_feed(const int16_t *pcm,size_t count){
    if(!pcm||!count||count>WAKE_CHUNK||!queue)return;
    wake_chunk_t c;
    portENTER_CRITICAL(&mux);bool on=enabled&&ready&&!latched&&esp_timer_get_time()>=ready_at;c.epoch=generation;portEXIT_CRITICAL(&mux);
    if(!on)return;
    c.n=count;memcpy(c.pcm,pcm,count*sizeof(*pcm));
    if(xQueueSend(queue,&c,0)!=pdTRUE){portENTER_CRITICAL(&mux);drops++;generation++;portEXIT_CRITICAL(&mux);}
}
bool wb_wake_take_event(void){
    portENTER_CRITICAL(&mux);bool event=enabled&&ready&&pending;pending=false;portEXIT_CRITICAL(&mux);return event;
}
static void worker(void *unused){
    (void)unused;
    srmodel_list_t *models=srmodel_load(wake_model_start);
    char *name=models?esp_srmodel_filter(models,ESP_WN_PREFIX,"nihaoxiaozhi"):NULL;
    const esp_wn_iface_t *wn=name?esp_wn_handle_from_name(name):NULL;
    unsigned before=heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    portENTER_CRITICAL(&mux);init_heap_before=before;portEXIT_CRITICAL(&mux);
    model_iface_data_t *data=wn?wn->create(name,DET_MODE_90):NULL;
    int n=data?wn->get_samp_chunksize(data):0;
    if(!data||n<=0||n>WAKE_MAX_FRAME||wn->get_samp_rate(data)!=16000||wn->get_channel_num(data)!=1){
        if(data)wn->destroy(data);
        fault(1);vTaskDelete(NULL);return;
    }
    unsigned available=heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    portENTER_CRITICAL(&mux);init_heap_after=available;portEXIT_CRITICAL(&mux);
    if(available<24576){wn->destroy(data);fault(5);vTaskDelete(NULL);return;}
    portENTER_CRITICAL(&mux);ready=true;portEXIT_CRITICAL(&mux);
    int16_t frame[WAKE_MAX_FRAME];size_t used=0;unsigned epoch=~0u,warm_samples=32000;wake_chunk_t c;
    for(;;){
        if(xQueueReceive(queue,&c,pdMS_TO_TICKS(100))!=pdTRUE)continue;
        portENTER_CRITICAL(&mux);bool on=wb_wake_accept(ready,enabled,latched,c.epoch,generation);portEXIT_CRITICAL(&mux);
        if(!on){used=0;epoch=~0u;continue;}
        if(epoch!=c.epoch){used=0;epoch=c.epoch;warm_samples=32000;}
        for(size_t i=0;i<c.n;i++){
            frame[used++]=c.pcm[i];if(used!=(size_t)n)continue;used=0;
            bool warming=wb_wake_warm_step(&warm_samples,(unsigned)n);
            if(warming)memset(frame,0,n*sizeof(*frame));
            int result=wn->detect(data,frame);
            unsigned left=uxTaskGetStackHighWaterMark(NULL);
            portENTER_CRITICAL(&mux);inferences++;if(!stack_min||left<stack_min)stack_min=left;portEXIT_CRITICAL(&mux);
            if(left<4096){fault(2);break;}
            if(result>0&&!warming){
                portENTER_CRITICAL(&mux);
                if(wb_wake_accept(ready,enabled,latched,epoch,generation)){pending=true;latched=true;detections++;}
                portEXIT_CRITICAL(&mux);break;
            }
        }
    }
}
void wb_wake_init(void){
    uint8_t *storage=heap_caps_malloc(WAKE_QUEUE*sizeof(wake_chunk_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    StackType_t *stack=heap_caps_malloc(WAKE_STACK,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!storage||!stack){free(storage);free(stack);fault(3);return;}
    queue=xQueueCreateStatic(WAKE_QUEUE,sizeof(wake_chunk_t),storage,&queue_control);
    if(!queue||!xTaskCreateStatic(worker,"local_wake",WAKE_STACK,NULL,3,stack,&task_control)){
        queue=NULL;free(storage);free(stack);fault(4);
    }
}
void wb_wake_status(void){
    char json[360];
    portENTER_CRITICAL(&mux);
    bool r=ready,on=enabled&&!latched;int e=error;unsigned n=detections,d=drops,s=stack_min,b=init_heap_before,a=init_heap_after,f=inferences;
    portEXIT_CRITICAL(&mux);
    snprintf(json,sizeof(json),"{\"t\":\"wake_state\",\"ready\":%d,\"enabled\":%d,\"listening\":%d,\"error\":%d,\"detections\":%u,\"drops\":%u,\"stack_min\":%u,\"heap_before\":%u,\"heap_after\":%u,\"inferences\":%u}",r,on,wb_wake_listening(),e,n,d,s,b,a,f);
    wb_transport_send(json);
}
