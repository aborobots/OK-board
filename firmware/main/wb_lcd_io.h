#pragma once
#include "esp_lcd_panel_io.h"

/* One owner (UI task). Two internal DMA buffers, never a per-frame allocation. */
#define WB_LCD_DMA_BYTES 4092
#define WB_LCD_DMA_SLOTS 2
esp_err_t wb_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t bus,
    const esp_lcd_panel_io_spi_config_t *config, esp_lcd_panel_io_handle_t *out);
