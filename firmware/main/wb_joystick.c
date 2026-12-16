#include "wb_joystick.h"
#include "wb.h"
#include "cJSON.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include <stdio.h>
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static wb_joy_config_t config;
static unsigned revision=1;
void wb_joystick_init(void) {
    config=wb_joy_default();nvs_handle_t n;
    if(nvs_open("workbench",NVS_READONLY,&n)==ESP_OK) {
        wb_joy_config_t c;size_t size=sizeof(c);
        if(nvs_get_blob(n,"joystick",&c,&size)==ESP_OK&&size==sizeof(c)&&wb_joy_valid(&c)) {
            // V1 used editor-only by default. Broaden that legacy scope as
            // requested, preserving every mode/key/speed. No boot-time write.
            // A later explicit scope choice is saved as V2 and stays intact.
            if(c.version==1){c.version=2;c.agent_only=0;}
            config=c;
        }
        nvs_close(n);
    }
}
unsigned wb_joystick_config(wb_joy_config_t *out) {
    portENTER_CRITICAL(&mux);*out=config;unsigned v=revision;portEXIT_CRITICAL(&mux);return v;
}
static int number(const cJSON *r,const char *name) {
    const cJSON *v=cJSON_GetObjectItemCaseSensitive(r,name);
    return cJSON_IsNumber(v)&&v->valuedouble==v->valueint?v->valueint:-1;
}
void wb_joystick_command(const cJSON *root) {
    const cJSON *type=cJSON_GetObjectItemCaseSensitive(root,"t");
    wb_joy_config_t c;wb_joystick_config(&c);bool ok=true;
    if(cJSON_IsString(type)&&!strcmp(type->valuestring,"joy_set")) {
        wb_joy_config_t next={.version=2};
        int mode=number(root,"mode"),speed=number(root,"speed"),only=number(root,"agent_only"),click=number(root,"click");
        ok=mode>=0&&mode<=WB_JOY_DISABLED&&speed>=1&&speed<=10&&only>=0&&only<=1&&click>=0&&click<=3;
        const cJSON *keys=cJSON_GetObjectItemCaseSensitive(root,"keys");
        ok=ok&&cJSON_IsArray(keys)&&cJSON_GetArraySize(keys)==5;
        for(int i=0;i<5&&ok;i++) {
            const cJSON *k=cJSON_GetArrayItem(keys,i);int mod=number(k,"mod"),key=number(k,"key");
            ok=mod>=0&&mod<=255&&key>=0&&key<=0xe7;
            next.keys[i]=(wb_joy_key_t){mod,key};
        }
        next.mode=mode;next.speed=speed;next.agent_only=only;next.click=click;
        if(ok) {
            nvs_handle_t n;esp_err_t e=nvs_open("workbench",NVS_READWRITE,&n);
            if(e==ESP_OK){e=nvs_set_blob(n,"joystick",&next,sizeof(next));if(e==ESP_OK)e=nvs_commit(n);nvs_close(n);}
            ok=e==ESP_OK;
            if(ok){portENTER_CRITICAL(&mux);config=next;revision++;portEXIT_CRITICAL(&mux);c=next;}
        }
    }
    char reply[512];snprintf(reply,sizeof(reply),"{\"t\":\"joy_state\",\"id\":%d,\"ok\":%d,\"mode\":%u,\"speed\":%u,\"agent_only\":%u,\"click\":%u,\"keys\":[{\"mod\":%u,\"key\":%u},{\"mod\":%u,\"key\":%u},{\"mod\":%u,\"key\":%u},{\"mod\":%u,\"key\":%u},{\"mod\":%u,\"key\":%u}]}",
        number(root,"id"),ok,c.mode,c.speed,c.agent_only,c.click,c.keys[0].mod,c.keys[0].key,c.keys[1].mod,c.keys[1].key,c.keys[2].mod,c.keys[2].key,c.keys[3].mod,c.keys[3].key,c.keys[4].mod,c.keys[4].key);
    wb_transport_send(reply);
}
