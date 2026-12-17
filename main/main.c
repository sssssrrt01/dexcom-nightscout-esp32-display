#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "cgm_ui.h"
#include "display_driver.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nightscout_client.h"
#include "nightscout_types.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "wifi_manager.h"

static const char *TAG = "app_main";

#define POLL_TASK_STACK_BYTES   8192
#define POLL_TASK_PRIORITY      4
#define AGE_TICK_INTERVAL_SEC   10

static ns_data_snapshot_t s_snapshot;

static void init_snapshot_defaults(ns_data_snapshot_t *snap)
{
    memset(snap, 0, sizeof(*snap));
#if CONFIG_NS_UNIT_MMOLL
    snap->display_unit = NS_UNIT_MODE_MMOLL;
#else
    snap->display_unit = NS_UNIT_MODE_MGDL;
#endif
    snap->thresholds = (ns_thresholds_t){
        .urgent_low_mgdl = CONFIG_NS_BG_URGENT_LOW_MGDL,
        .low_mgdl = CONFIG_NS_BG_LOW_MGDL,
        .high_mgdl = CONFIG_NS_BG_HIGH_MGDL,
        .urgent_high_mgdl = CONFIG_NS_BG_URGENT_HIGH_MGDL,
    };
}

static void nightscout_poll_task(void *arg)
{
    (void)arg;
    bool status_synced = false;

    while (1) {
        bool wifi_ok = wifi_manager_is_connected();
        int rssi = 0;
        if (wifi_ok) {
            (void)wifi_manager_get_rssi(&rssi);
            (void)wifi_manager_wait_for_time(5000);

#if CONFIG_NS_FETCH_STATUS_AT_BOOT
            if (!status_synced) {
                ns_unit_t server_unit = s_snapshot.display_unit;
                ns_thresholds_t server_th = s_snapshot.thresholds;
                if (nightscout_fetch_status(&server_unit, &server_th) == ESP_OK) {
#if CONFIG_NS_UNIT_AUTO
                    s_snapshot.display_unit = server_unit;
#endif
                    s_snapshot.thresholds = server_th;
                    status_synced = true;
                }
            }
#else
            status_synced = true;
#endif

            esp_err_t fetch_err = nightscout_fetch_entries(&s_snapshot, CONFIG_NS_HISTORY_COUNT);
            if (fetch_err != ESP_OK) {
                ESP_LOGW(TAG, "Nightscout fetch failed: %s (%s)",
                         esp_err_to_name(fetch_err), s_snapshot.status_msg);
            }
            cgm_ui_update_snapshot(&s_snapshot, wifi_ok, rssi);
        } else {
            ESP_LOGW(TAG, "Wi-Fi offline; skipping Nightscout poll");
            if (s_snapshot.valid) {
                cgm_ui_refresh_age(&s_snapshot, false, 0);
            } else {
                cgm_ui_set_boot_status("Waiting for Wi-Fi...", false);
            }
        }

        int remaining_sec = CONFIG_NS_POLL_INTERVAL_SEC;
        while (remaining_sec > 0) {
            int step_sec = remaining_sec < AGE_TICK_INTERVAL_SEC ? remaining_sec : AGE_TICK_INTERVAL_SEC;
            vTaskDelay(pdMS_TO_TICKS((uint32_t)step_sec * 1000U));
            remaining_sec -= step_sec;

            if (remaining_sec > 0) {
                wifi_ok = wifi_manager_is_connected();
                rssi = 0;
                if (wifi_ok) {
                    (void)wifi_manager_get_rssi(&rssi);
                }
                cgm_ui_refresh_age(&s_snapshot, wifi_ok, rssi);
            }
        }
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    init_snapshot_defaults(&s_snapshot);

    lv_display_t *disp = NULL;
    ESP_ERROR_CHECK(display_driver_init(&disp));
    ESP_ERROR_CHECK(cgm_ui_init(disp));
    ESP_ERROR_CHECK(display_driver_set_brightness(CONFIG_NS_LCD_BRIGHTNESS_PCT));

    if (nightscout_client_init() != ESP_OK) {
        cgm_ui_set_boot_status("Set Nightscout URL", false);
        ESP_LOGE(TAG, "Nightscout client init failed; configure CONFIG_NS_BASE_URL via menuconfig");
        return;
    }

    cgm_ui_set_boot_status("Connecting Wi-Fi...", false);
    if (wifi_manager_init_and_connect(20000) == ESP_OK) {
        cgm_ui_set_boot_status("Syncing clock...", true);
        (void)wifi_manager_wait_for_time(15000);
        cgm_ui_set_boot_status("Fetching Nightscout...", true);
    } else {
        cgm_ui_set_boot_status("Wi-Fi retrying...", false);
    }

    BaseType_t ok = xTaskCreate(
        nightscout_poll_task,
        "ns_poll",
        POLL_TASK_STACK_BYTES,
        NULL,
        POLL_TASK_PRIORITY,
        NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "Failed to create nightscout_poll_task");
    }
}

