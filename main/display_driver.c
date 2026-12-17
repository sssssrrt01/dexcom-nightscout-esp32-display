#include "display_driver.h"

#include <stdbool.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "sdkconfig.h"

static const char *TAG = "disp_drv";

#define LCD_SPI_HOST        SPI2_HOST
#define LCD_LEDC_TIMER      LEDC_TIMER_0
#define LCD_LEDC_CHANNEL    LEDC_CHANNEL_0
#define LCD_LEDC_MODE       LEDC_LOW_SPEED_MODE
#define LCD_BUFFER_LINES    20

typedef enum {
    CTRL_ILI9341 = 0,
    CTRL_ST7789 = 1,
} lcd_controller_t;

typedef struct {
    lcd_controller_t controller;
    uint16_t hres;
    uint16_t vres;
    uint32_t spi_clk_hz;
    int pin_sclk;
    int pin_mosi;
    int pin_miso;
    int pin_cs;
    int pin_dc;
    int pin_rst;
    int pin_bl;
    bool bl_active_high;
    bool swap_xy;
    bool mirror_x;
    bool mirror_y;
    bool invert_color;
    bool bgr_order;
    bool swap_bytes;
    int x_gap;
    int y_gap;
} board_lcd_cfg_t;

static board_lcd_cfg_t s_cfg;
static bool s_bl_ready = false;

static board_lcd_cfg_t resolve_board_config(void)
{
#if CONFIG_NS_BOARD_CYD_ILI9341
    return (board_lcd_cfg_t){
        .controller = CTRL_ILI9341,
        .hres = 320,
        .vres = 240,
        .spi_clk_hz = 40 * 1000 * 1000,
        .pin_sclk = 14,
        .pin_mosi = 13,
        .pin_miso = 12,
        .pin_cs = 15,
        .pin_dc = 2,
        .pin_rst = -1,
        .pin_bl = 21,
        .bl_active_high = true,
        .swap_xy = true,
        .mirror_x = true,
        .mirror_y = false,
        .invert_color = false,
        .bgr_order = true,
        .swap_bytes = true,
        .x_gap = 0,
        .y_gap = 0,
    };
#elif CONFIG_NS_BOARD_CYD_ST7789
    return (board_lcd_cfg_t){
        .controller = CTRL_ST7789,
        .hres = 320,
        .vres = 240,
        .spi_clk_hz = 40 * 1000 * 1000,
        .pin_sclk = 14,
        .pin_mosi = 13,
        .pin_miso = 12,
        .pin_cs = 15,
        .pin_dc = 2,
        .pin_rst = -1,
        .pin_bl = 21,
        .bl_active_high = true,
        .swap_xy = true,
        .mirror_x = true,
        .mirror_y = false,
        .invert_color = true,
        .bgr_order = false,
        .swap_bytes = true,
        .x_gap = 0,
        .y_gap = 0,
    };
#elif CONFIG_NS_BOARD_TTGO_TDISPLAY
    return (board_lcd_cfg_t){
        .controller = CTRL_ST7789,
        .hres = 240,
        .vres = 135,
        .spi_clk_hz = 40 * 1000 * 1000,
        .pin_sclk = 18,
        .pin_mosi = 19,
        .pin_miso = -1,
        .pin_cs = 5,
        .pin_dc = 16,
        .pin_rst = 23,
        .pin_bl = 4,
        .bl_active_high = true,
        .swap_xy = true,
        .mirror_x = true,
        .mirror_y = false,
        .invert_color = true,
        .bgr_order = false,
        .swap_bytes = true,
        .x_gap = 40,
        .y_gap = 53,
    };
#else
    return (board_lcd_cfg_t){
#if CONFIG_NS_LCD_CTRL_ST7789
        .controller = CTRL_ST7789,
#else
        .controller = CTRL_ILI9341,
#endif
        .hres = CONFIG_NS_LCD_H_RES,
        .vres = CONFIG_NS_LCD_V_RES,
        .spi_clk_hz = (uint32_t)CONFIG_NS_LCD_SPI_CLK_MHZ * 1000U * 1000U,
        .pin_sclk = CONFIG_NS_LCD_PIN_SCLK,
        .pin_mosi = CONFIG_NS_LCD_PIN_MOSI,
        .pin_miso = CONFIG_NS_LCD_PIN_MISO,
        .pin_cs = CONFIG_NS_LCD_PIN_CS,
        .pin_dc = CONFIG_NS_LCD_PIN_DC,
        .pin_rst = CONFIG_NS_LCD_PIN_RST,
        .pin_bl = CONFIG_NS_LCD_PIN_BL,
#if CONFIG_NS_LCD_BL_ACTIVE_HIGH
        .bl_active_high = true,
#else
        .bl_active_high = false,
#endif
#if CONFIG_NS_LCD_SWAP_XY
        .swap_xy = true,
#else
        .swap_xy = false,
#endif
#if CONFIG_NS_LCD_MIRROR_X
        .mirror_x = true,
#else
        .mirror_x = false,
#endif
#if CONFIG_NS_LCD_MIRROR_Y
        .mirror_y = true,
#else
        .mirror_y = false,
#endif
#if CONFIG_NS_LCD_INVERT_COLOR
        .invert_color = true,
#else
        .invert_color = false,
#endif
#if CONFIG_NS_LCD_BGR_ORDER
        .bgr_order = true,
#else
        .bgr_order = false,
#endif
#if CONFIG_NS_LCD_SWAP_BYTES
        .swap_bytes = true,
#else
        .swap_bytes = false,
#endif
        .x_gap = CONFIG_NS_LCD_X_GAP,
        .y_gap = CONFIG_NS_LCD_Y_GAP,
    };
#endif
}

static esp_err_t backlight_init(void)
{
    if (s_cfg.pin_bl < 0) {
        return ESP_OK;
    }

    const ledc_timer_config_t timer_cfg = {
        .speed_mode = LCD_LEDC_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LCD_LEDC_TIMER,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer_cfg), TAG, "LEDC timer config failed");

    const uint32_t off_duty = s_cfg.bl_active_high ? 0 : 255;
    const ledc_channel_config_t ch_cfg = {
        .gpio_num = s_cfg.pin_bl,
        .speed_mode = LCD_LEDC_MODE,
        .channel = LCD_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LCD_LEDC_TIMER,
        .duty = off_duty,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ch_cfg), TAG, "LEDC channel config failed");

    s_bl_ready = true;
    return ESP_OK;
}

esp_err_t display_driver_set_brightness(uint8_t percent)
{
    if (!s_bl_ready) {
        return ESP_OK;
    }
    if (percent > 100) {
        percent = 100;
    }

    uint32_t duty = (uint32_t)percent * 255U / 100U;
    if (!s_cfg.bl_active_high) {
        duty = 255U - duty;
    }

    ESP_RETURN_ON_ERROR(ledc_set_duty(LCD_LEDC_MODE, LCD_LEDC_CHANNEL, duty), TAG, "set duty failed");
    ESP_RETURN_ON_ERROR(ledc_update_duty(LCD_LEDC_MODE, LCD_LEDC_CHANNEL), TAG, "update duty failed");
    return ESP_OK;
}

esp_err_t display_driver_init(lv_display_t **out_disp)
{
    s_cfg = resolve_board_config();

    ESP_LOGI(TAG, "Initializing %s panel (%ux%u) SCLK=%d MOSI=%d CS=%d DC=%d RST=%d BL=%d",
             s_cfg.controller == CTRL_ST7789 ? "ST7789" : "ILI9341",
             s_cfg.hres, s_cfg.vres,
             s_cfg.pin_sclk, s_cfg.pin_mosi, s_cfg.pin_cs,
             s_cfg.pin_dc, s_cfg.pin_rst, s_cfg.pin_bl);

    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "Backlight init failed");

    const spi_bus_config_t bus_cfg = {
        .sclk_io_num = s_cfg.pin_sclk,
        .mosi_io_num = s_cfg.pin_mosi,
        .miso_io_num = s_cfg.pin_miso,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = (int)(s_cfg.hres * LCD_BUFFER_LINES * sizeof(uint16_t)),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO),
                        TAG, "SPI bus init failed");

    esp_lcd_panel_io_handle_t io_handle = NULL;
    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num = s_cfg.pin_dc,
        .cs_gpio_num = s_cfg.pin_cs,
        .pclk_hz = s_cfg.spi_clk_hz,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_cfg, &io_handle),
        TAG, "Panel IO SPI init failed");

    esp_lcd_panel_handle_t panel_handle = NULL;
    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = s_cfg.pin_rst,
        .rgb_ele_order = s_cfg.bgr_order ? LCD_RGB_ELEMENT_ORDER_BGR : LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };

    if (s_cfg.controller == CTRL_ST7789) {
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(io_handle, &panel_cfg, &panel_handle),
                            TAG, "ST7789 panel init failed");
    } else {
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9341(io_handle, &panel_cfg, &panel_handle),
                            TAG, "ILI9341 panel init failed");
    }

    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel_handle), TAG, "Panel reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel_handle), TAG, "Panel init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(panel_handle, s_cfg.invert_color),
                        TAG, "Panel invert failed");

    if (s_cfg.x_gap > 0 || s_cfg.y_gap > 0) {
        ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(panel_handle, s_cfg.x_gap, s_cfg.y_gap),
                            TAG, "Panel set_gap failed");
    }

    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel_handle, true), TAG, "Panel disp on failed");

    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "LVGL port init failed");

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = io_handle,
        .panel_handle = panel_handle,
        .buffer_size = (uint32_t)(s_cfg.hres * LCD_BUFFER_LINES),
        .double_buffer = true,
        .hres = s_cfg.hres,
        .vres = s_cfg.vres,
        .monochrome = false,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .rotation = {
            .swap_xy = s_cfg.swap_xy,
            .mirror_x = s_cfg.mirror_x,
            .mirror_y = s_cfg.mirror_y,
        },
        .flags = {
            .buff_dma = true,
            .swap_bytes = s_cfg.swap_bytes,
        },
    };

    lv_display_t *disp = lvgl_port_add_disp(&disp_cfg);
    if (disp == NULL) {
        ESP_LOGE(TAG, "lvgl_port_add_disp failed");
        return ESP_FAIL;
    }

    if (out_disp != NULL) {
        *out_disp = disp;
    }

    ESP_LOGI(TAG, "Display driver & LVGL port initialized");
    return ESP_OK;
}

