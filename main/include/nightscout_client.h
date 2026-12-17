#pragma once

#include "esp_err.h"
#include "nightscout_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the Nightscout client (normalizes base URL and precomputes
 *        SHA-1 hash if api-secret authentication is enabled).
 */
esp_err_t nightscout_client_init(void);

/**
 * @brief Query /api/v1/status.json to retrieve server display units and BG thresholds.
 *
 * @param[out] out_unit       Optional pointer receiving detected display unit.
 * @param[out] out_thresholds Optional pointer receiving normalized thresholds (in mg/dL).
 * @return ESP_OK on HTTP 200 and valid JSON payload.
 */
esp_err_t nightscout_fetch_status(ns_unit_t *out_unit, ns_thresholds_t *out_thresholds);

/**
 * @brief Query /api/v1/entries/sgv.json?count=N and populate the snapshot.
 *        Preserves existing unit/threshold settings on snapshot; updates entries,
 *        valid flag, HTTP status, timestamp, and status_msg.
 *
 * @param[in,out] snapshot  Snapshot structure to update.
 * @param         max_count Number of recent entries to fetch (clamped to [1, NS_MAX_HISTORY_ENTRIES]).
 * @return ESP_OK on HTTP 200 and at least one valid SGV entry.
 */
esp_err_t nightscout_fetch_entries(ns_data_snapshot_t *snapshot, size_t max_count);

#ifdef __cplusplus
}
#endif

