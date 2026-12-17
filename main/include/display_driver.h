#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize SPI bus, native esp_lcd panel driver (ILI9341 or ST7789),
 *        PWM backlight (initially off to avoid startup flash), and esp_lvgl_port.
 *
 * @param[out] out_disp Optional pointer receiving the registered LVGL display handle.
 * @return ESP_OK on success.
 */
esp_err_t display_driver_init(lv_display_t **out_disp);

/**
 * @brief Set display backlight brightness percentage (0..100).
 *        No-op if CONFIG_NS_LCD_PIN_BL is -1 on custom boards.
 */
esp_err_t display_driver_set_brightness(uint8_t percent);

#ifdef __cplusplus
}
#endif

