#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NS_MAX_HISTORY_ENTRIES 48
#define NS_MGDL_PER_MMOLL 18.0182

typedef enum {
    NS_UNIT_MODE_MGDL = 0,
    NS_UNIT_MODE_MMOLL = 1,
} ns_unit_t;

typedef enum {
    NS_DIR_NONE = 0,
    NS_DIR_DOUBLE_UP,
    NS_DIR_SINGLE_UP,
    NS_DIR_FORTY_FIVE_UP,
    NS_DIR_FLAT,
    NS_DIR_FORTY_FIVE_DOWN,
    NS_DIR_SINGLE_DOWN,
    NS_DIR_DOUBLE_DOWN,
    NS_DIR_NOT_COMPUTABLE,
    NS_DIR_RATE_OUT_OF_RANGE,
} ns_direction_t;

typedef struct {
    int sgv_mgdl;
    double delta_mgdl;
    bool has_delta;
    int64_t timestamp_ms;
    ns_direction_t direction;
    int noise;
    char device[32];
} ns_entry_t;

typedef struct {
    int urgent_low_mgdl;
    int low_mgdl;
    int high_mgdl;
    int urgent_high_mgdl;
} ns_thresholds_t;

typedef struct {
    ns_entry_t entries[NS_MAX_HISTORY_ENTRIES]; /* Index 0 is the most recent reading */
    size_t count;
    ns_unit_t display_unit;
    ns_thresholds_t thresholds;
    bool valid;
    int64_t last_fetch_epoch_s;
    int http_status;
    char status_msg[64];
} ns_data_snapshot_t;

static inline double ns_mgdl_to_mmoll(double mgdl)
{
    return mgdl / NS_MGDL_PER_MMOLL;
}

static inline const char *ns_unit_label(ns_unit_t unit)
{
    return (unit == NS_UNIT_MODE_MMOLL) ? "mmol/L" : "mg/dL";
}

ns_direction_t ns_direction_from_str(const char *dir_str);
ns_direction_t ns_direction_from_trend_num(int trend);
const char *ns_direction_to_label(ns_direction_t dir);
void ns_format_glucose(int sgv_mgdl, ns_unit_t unit, char *buf, size_t buf_len);
void ns_format_delta(double delta_mgdl, ns_unit_t unit, char *buf, size_t buf_len);

#ifdef __cplusplus
}
#endif

