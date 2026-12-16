/* Fixed-storage SPI panel IO. Transaction sequencing follows ESP-IDF 5.5.2's
 * esp_lcd_panel_io_spi.c (Espressif Systems, Apache-2.0). This deliberately
 * supports only this board's 8-bit, single-line, write-only panel interface.
 * Complete RAMWR frames are split at the transport layer, NOT into LCD windows.
 */
#ifdef WB_LCD_HOST_TEST
#include "lcd_io_mock.h"
#else
#include "wb_lcd_io.h"
#include "esp_lcd_panel_io_interface.h"
#include "esp_heap_caps.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "hal/gpio_ll.h"
#endif
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

typedef struct lcd_io lcd_io_t;
typedef struct {
    spi_transaction_t trans;
    lcd_io_t *owner;
    uint8_t *dma;
    unsigned dc;
    bool last;
} lcd_slot_t;
struct lcd_io {
    esp_lcd_panel_io_t base;
    spi_device_handle_t dev;
    int dc_pin;
    unsigned cmd_level, param_level, data_level, inflight;
    bool poisoned;
    esp_lcd_panel_io_color_trans_done_cb_t done;
    void *context;
    lcd_slot_t slots[WB_LCD_DMA_SLOTS];
};

static void IRAM_ATTR before_spi(spi_transaction_t *t) {
    lcd_slot_t *s=t->user;
    if(s->owner->dc_pin>=0)gpio_ll_set_level(&GPIO,s->owner->dc_pin,s->dc);
}
static void after_spi(spi_transaction_t *t) {
    lcd_slot_t *s=t->user;
    if(s->last && s->owner->done)s->owner->done(&s->owner->base,NULL,s->owner->context);
}
static void slot_clear(lcd_slot_t *s) {
    memset(&s->trans,0,sizeof(s->trans));s->trans.user=s;s->last=false;
}
static esp_err_t recycle(lcd_io_t *io,lcd_slot_t **slot) {
    spi_transaction_t *t=NULL;
    esp_err_t e=spi_device_get_trans_result(io->dev,&t,pdMS_TO_TICKS(2000));
    if(e!=ESP_OK){io->poisoned=true;return e;}
    io->inflight--;
    if(slot)*slot=(lcd_slot_t *)((char *)t - offsetof(lcd_slot_t,trans));
    return ESP_OK;
}
static esp_err_t drain(lcd_io_t *io) {
    while(io->inflight){esp_err_t e=recycle(io,NULL);if(e!=ESP_OK)return e;}
    return ESP_OK;
}
static esp_err_t begin(lcd_io_t *io) {
    if(io->poisoned)return ESP_ERR_INVALID_STATE;
    /* ESP-IDF requires portMAX_DELAY for acquire_bus; this is a dedicated bus
     * with one owner. Queued DMA completion waits below are bounded. */
    esp_err_t e=spi_device_acquire_bus(io->dev,portMAX_DELAY);
    if(e!=ESP_OK)return e;
    e=drain(io);if(e!=ESP_OK)spi_device_release_bus(io->dev);
    return e;
}
static esp_err_t end(lcd_io_t *io,esp_err_t e) {
    /* Never return while a healthy transaction can still read a staging slot.
     * On timeout keep the device/buffers alive and fail closed on future calls.
     * A later full-frame retry issues its address commands afresh. */
    esp_err_t d=drain(io);
    spi_device_release_bus(io->dev);
    return e!=ESP_OK?e:d;
}
static esp_err_t command(lcd_io_t *io,int cmd,bool keep) {
    if(cmd<0)return ESP_OK;
    lcd_slot_t *s=&io->slots[0];slot_clear(s);s->dc=io->cmd_level;
    s->trans.length=8;s->trans.flags=SPI_TRANS_USE_TXDATA|(keep?SPI_TRANS_CS_KEEP_ACTIVE:0);
    s->trans.tx_data[0]=(uint8_t)cmd;
    return spi_device_polling_transmit(io->dev,&s->trans);
}
static esp_err_t tx_param(esp_lcd_panel_io_t *base,int cmd,const void *data,size_t size) {
    lcd_io_t *io=(lcd_io_t *)base;
    if((size&&!data)||size>WB_LCD_DMA_BYTES||cmd>255)return ESP_ERR_INVALID_ARG;
    esp_err_t e=begin(io);if(e!=ESP_OK)return e;
    e=command(io,cmd,size!=0);
    if(e==ESP_OK && size){
        lcd_slot_t *s=&io->slots[0];slot_clear(s);s->dc=io->param_level;
        memcpy(s->dma,data,size);s->trans.tx_buffer=s->dma;s->trans.length=size*8;
        e=spi_device_polling_transmit(io->dev,&s->trans);
    }
    return end(io,e);
}
static esp_err_t tx_color(esp_lcd_panel_io_t *base,int cmd,const void *data,size_t size) {
    lcd_io_t *io=(lcd_io_t *)base;
    if(!data||!size||cmd>255)return ESP_ERR_INVALID_ARG;
    esp_err_t e=begin(io);if(e!=ESP_OK)return e;
    e=command(io,cmd,true);
    const uint8_t *p=data;unsigned next=0;
    while(e==ESP_OK && size){
        lcd_slot_t *s;
        if(io->inflight==WB_LCD_DMA_SLOTS){e=recycle(io,&s);if(e!=ESP_OK)break;}
        else s=&io->slots[next++];
        slot_clear(s);s->dc=io->data_level;
        size_t n=size>WB_LCD_DMA_BYTES?WB_LCD_DMA_BYTES:size;
        memcpy(s->dma,p,n);s->trans.tx_buffer=s->dma;s->trans.length=n*8;
        s->last=n==size;
        if(!s->last)s->trans.flags=SPI_TRANS_CS_KEEP_ACTIVE;
        e=spi_device_queue_trans(io->dev,&s->trans,pdMS_TO_TICKS(2000));
        if(e!=ESP_OK)break;
        io->inflight++;p+=n;size-=n;
    }
    return end(io,e);
}
static esp_err_t rx_param(esp_lcd_panel_io_t *io,int cmd,void *data,size_t size) {
    (void)io;(void)cmd;(void)data;(void)size;return ESP_ERR_NOT_SUPPORTED;
}
static esp_err_t callbacks(esp_lcd_panel_io_t *base,const esp_lcd_panel_io_callbacks_t *cb,void *ctx) {
    if(!cb)return ESP_ERR_INVALID_ARG;
    lcd_io_t *io=(lcd_io_t *)base;
    esp_err_t e=drain(io);if(e!=ESP_OK)return e;
    io->done=cb->on_color_trans_done;io->context=ctx;return ESP_OK;
}
static esp_err_t destroy(esp_lcd_panel_io_t *base) {
    lcd_io_t *io=(lcd_io_t *)base;
    esp_err_t e=drain(io);if(e!=ESP_OK)return e;
    e=spi_bus_remove_device(io->dev);if(e!=ESP_OK)return e;
    for(unsigned i=0;i<WB_LCD_DMA_SLOTS;i++)free(io->slots[i].dma);
    free(io);return ESP_OK;
}
esp_err_t wb_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t bus,
    const esp_lcd_panel_io_spi_config_t *c,esp_lcd_panel_io_handle_t *out) {
    if(!c||!out)return ESP_ERR_INVALID_ARG;
    *out=NULL;
    if(c->lcd_cmd_bits!=8||c->lcd_param_bits!=8||c->trans_queue_depth!=WB_LCD_DMA_SLOTS||
       c->flags.quad_mode||c->flags.octal_mode||c->flags.sio_mode||c->flags.lsb_first)
        return ESP_ERR_NOT_SUPPORTED;
    esp_err_t e=ESP_OK;
    lcd_io_t *io=heap_caps_calloc(1,sizeof(*io),MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    if(!io)return ESP_ERR_NO_MEM;
    for(unsigned i=0;i<WB_LCD_DMA_SLOTS;i++){
        io->slots[i].owner=io;
        io->slots[i].dma=heap_caps_aligned_alloc(4,WB_LCD_DMA_BYTES,MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL);
        if(!io->slots[i].dma){e=ESP_ERR_NO_MEM;goto fail;}
    }
    io->dc_pin=c->dc_gpio_num;io->cmd_level=c->flags.dc_high_on_cmd;
    io->data_level=!c->flags.dc_low_on_data;io->param_level=!c->flags.dc_low_on_param;
    io->done=c->on_color_trans_done;io->context=c->user_ctx;
    if(io->dc_pin>=0){
        gpio_set_level(io->dc_pin,0);
        gpio_config_t gpio={.pin_bit_mask=1ULL<<io->dc_pin,.mode=GPIO_MODE_OUTPUT};
        e=gpio_config(&gpio);if(e!=ESP_OK)goto fail;
    }
    spi_device_interface_config_t cfg={.flags=SPI_DEVICE_HALFDUPLEX|(c->flags.cs_high_active?SPI_DEVICE_POSITIVE_CS:0),
        .clock_speed_hz=c->pclk_hz,.mode=c->spi_mode,.spics_io_num=c->cs_gpio_num,
        .queue_size=WB_LCD_DMA_SLOTS,.pre_cb=before_spi,.post_cb=after_spi,
        .cs_ena_pretrans=c->cs_ena_pretrans,.cs_ena_posttrans=c->cs_ena_posttrans};
    e=spi_bus_add_device((spi_host_device_t)bus,&cfg,&io->dev);if(e!=ESP_OK)goto fail;
    /* IDF creates the SPI master's host context on the first add_device.
     * Querying its transaction limit before that fails even when the bus
     * itself was initialized successfully (V21.1 cold-boot regression). */
    size_t max_bytes=0;
    e=spi_bus_get_max_transaction_len((spi_host_device_t)bus,&max_bytes);
    if(e!=ESP_OK)goto fail;
    if(max_bytes<WB_LCD_DMA_BYTES){e=ESP_ERR_INVALID_ARG;goto fail;}
    io->base=(esp_lcd_panel_io_t){.tx_param=tx_param,.tx_color=tx_color,.rx_param=rx_param,.del=destroy,.register_event_callbacks=callbacks};
    *out=&io->base;return ESP_OK;
fail:
    /* No transactions can have been submitted by this constructor. */
    if(io->dev)spi_bus_remove_device(io->dev);
    for(unsigned i=0;i<WB_LCD_DMA_SLOTS;i++)free(io->slots[i].dma);
    free(io);return e;
}
