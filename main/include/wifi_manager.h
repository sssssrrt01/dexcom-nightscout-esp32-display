#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize NVS/netif Wi-Fi STA mode, connect to the configured AP,
 *        and start SNTP time synchronization once an IP is acquired.
 *
 * @param timeout_ms Maximum time to wait for initial Wi-Fi connection.
 * @return ESP_OK if connected within timeout, ESP_ERR_TIMEOUT or error code otherwise.
 *         Background reconnection remains active even on timeout.
 */
esp_err_t wifi_manager_init_and_connect(uint32_t timeout_ms);

/**
 * @brief Wait for SNTP wall-clock synchronization (needed for TLS verification and reading age).
 *
 * @param timeout_ms Wait timeout in milliseconds.
 * @return ESP_OK when system clock is synchronized, ESP_ERR_TIMEOUT otherwise.
 */
esp_err_t wifi_manager_wait_for_time(uint32_t timeout_ms);

/**
 * @brief Check whether Wi-Fi currently has an IP address.
 */
bool wifi_manager_is_connected(void);

/**
 * @brief Read current AP RSSI in dBm if connected.
 *
 * @param[out] out_rssi RSSI in dBm (e.g., -58).
 * @return ESP_OK on success, error if disconnected.
 */
esp_err_t wifi_manager_get_rssi(int *out_rssi);

#ifdef __cplusplus
}
#endif

