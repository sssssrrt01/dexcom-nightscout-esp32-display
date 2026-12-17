#include "wifi_manager.h"

#include <string.h>
#include <time.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "sdkconfig.h"

static const char *TAG = "wifi_mgr";

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1
#define WIFI_RECONNECT_DELAY_US (10ULL * 1000ULL * 1000ULL)

static EventGroupHandle_t s_wifi_events = NULL;
static esp_timer_handle_t s_reconnect_timer = NULL;
static int s_retry_count = 0;
static bool s_initial_wait_done = false;
static bool s_connected = false;
static bool s_sntp_started = false;

static void reconnect_timer_cb(void *arg)
{
    (void)arg;
    if (!s_connected) {
        ESP_LOGI(TAG, "Attempting background Wi-Fi reconnect...");
        esp_wifi_connect();
    }
}

static void start_sntp_once(void)
{
    if (s_sntp_started) {
        return;
    }

    ESP_LOGI(TAG, "Starting SNTP sync via %s", CONFIG_NS_SNTP_SERVER);
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_NS_SNTP_SERVER);
    esp_err_t err = esp_netif_sntp_init(&config);
    if (err == ESP_OK) {
        s_sntp_started = true;
    } else {
        ESP_LOGW(TAG, "SNTP init returned %s", esp_err_to_name(err));
    }
}

static void wifi_event_handler(void *arg,
                               esp_event_base_t event_base,
                               int32_t event_id,
                               void *event_data)
{
    (void)arg;

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT);

        if (!s_initial_wait_done &&
            (CONFIG_NS_WIFI_MAX_RETRY == 0 || s_retry_count < CONFIG_NS_WIFI_MAX_RETRY)) {
            s_retry_count++;
            ESP_LOGW(TAG, "Wi-Fi disconnected, retrying (%d/%d)...",
                     s_retry_count, CONFIG_NS_WIFI_MAX_RETRY);
            esp_wifi_connect();
        } else {
            if (!s_initial_wait_done) {
                xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
            }
            if (s_reconnect_timer != NULL && !esp_timer_is_active(s_reconnect_timer)) {
                esp_timer_start_once(s_reconnect_timer, WIFI_RECONNECT_DELAY_US);
            }
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Connected with IP: " IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_count = 0;
        s_connected = true;
        if (s_reconnect_timer != NULL) {
            esp_timer_stop(s_reconnect_timer);
        }
        start_sntp_once();
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

esp_err_t wifi_manager_init_and_connect(uint32_t timeout_ms)
{
    s_wifi_events = xEventGroupCreate();
    if (s_wifi_events == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const esp_timer_create_args_t timer_args = {
        .callback = reconnect_timer_cb,
        .name = "wifi_reconn",
    };
    esp_err_t err = esp_timer_create(&timer_args, &s_reconnect_timer);
    if (err != ESP_OK) {
        return err;
    }

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t loop_err = esp_event_loop_create_default();
    if (loop_err != ESP_OK && loop_err != ESP_ERR_INVALID_STATE) {
        return loop_err;
    }

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_config_t wifi_config = {0};
    strlcpy((char *)wifi_config.sta.ssid, CONFIG_NS_WIFI_SSID, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password, CONFIG_NS_WIFI_PASSWORD, sizeof(wifi_config.sta.password));
    if (strlen(CONFIG_NS_WIFI_PASSWORD) > 0) {
        wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        wifi_config.sta.threshold.authmode = WIFI_AUTH_OPEN;
    }
    wifi_config.sta.pmf_cfg.capable = true;
    wifi_config.sta.pmf_cfg.required = false;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Connecting to SSID '%s'...", CONFIG_NS_WIFI_SSID);

    TickType_t wait_ticks = (timeout_ms == 0) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_events,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE,
        pdFALSE,
        wait_ticks);

    s_initial_wait_done = true;

    if (bits & WIFI_CONNECTED_BIT) {
        return ESP_OK;
    }
    if (bits & WIFI_FAIL_BIT) {
        ESP_LOGW(TAG, "Initial Wi-Fi connection retries exhausted; continuing in background");
        return ESP_FAIL;
    }
    ESP_LOGW(TAG, "Wi-Fi connection timed out; continuing in background");
    return ESP_ERR_TIMEOUT;
}

esp_err_t wifi_manager_wait_for_time(uint32_t timeout_ms)
{
    if (!s_sntp_started) {
        return ESP_ERR_INVALID_STATE;
    }

    time_t now = 0;
    time(&now);
    if (now > 1700000000LL) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Waiting for SNTP time synchronization...");
    esp_err_t err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(timeout_ms));
    if (err == ESP_OK) {
        struct tm timeinfo = {0};
        time(&now);
        gmtime_r(&now, &timeinfo);
        char buf[32];
        strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &timeinfo);
        ESP_LOGI(TAG, "UTC time synced: %s", buf);
    } else {
        ESP_LOGW(TAG, "SNTP sync did not complete within %lu ms", (unsigned long)timeout_ms);
    }
    return err;
}

bool wifi_manager_is_connected(void)
{
    return s_connected;
}

esp_err_t wifi_manager_get_rssi(int *out_rssi)
{
    if (out_rssi == NULL || !s_connected) {
        return ESP_ERR_INVALID_STATE;
    }
    wifi_ap_record_t ap_info;
    esp_err_t err = esp_wifi_sta_get_ap_info(&ap_info);
    if (err == ESP_OK) {
        *out_rssi = ap_info.rssi;
    }
    return err;
}

