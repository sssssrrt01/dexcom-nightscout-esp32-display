#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "lvgl.h"
#include "nightscout_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Build the Nightscout CGM dashboard widgets on the active LVGL display.
 *        Thread-safe (acquires lvgl_port_lock internally).
 */
esp_err_t cgm_ui_init(lv_display_t *disp);

/**
 * @brief Update the status/banner text before CGM data is available
 *        (e.g., during Wi-Fi connection, SNTP sync, or initial fetch).
 */
void cgm_ui_set_boot_status(const char *status_text, bool wifi_ok);

/**
 * @brief Render a full CGM snapshot (glucose value, trend arrow, delta, age,
 *        status indicators, and history sparkline).
 */
void cgm_ui_update_snapshot(const ns_data_snapshot_t *snapshot, bool wifi_ok, int wifi_rssi);

/**
 * @brief Refresh only the relative reading age / stale indicator and Wi-Fi status
 *        (called periodically between API polls).
 */
void cgm_ui_refresh_age(const ns_data_snapshot_t *snapshot, bool wifi_ok, int wifi_rssi);

#ifdef __cplusplus
}
#endif

