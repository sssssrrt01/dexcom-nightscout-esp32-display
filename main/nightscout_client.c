#include "nightscout_client.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "mbedtls/sha1.h"
#include "sdkconfig.h"

static const char *TAG = "ns_client";

#define NS_HTTP_TIMEOUT_MS      15000
#define NS_MAX_RESPONSE_BYTES   32768
#define NS_INIT_BUFFER_BYTES    4096
#define NS_MAX_DELTA_GAP_MS     (15LL * 60LL * 1000LL)

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    bool overflow;
} http_resp_buf_t;

static char s_base_url[256] = {0};
#if CONFIG_NS_AUTH_API_SECRET
static char s_api_secret_sha1[41] = {0};
#endif

static void compute_sha1_hex(const char *input, char out_hex[41])
{
    unsigned char digest[20] = {0};
    mbedtls_sha1((const unsigned char *)input, strlen(input), digest);
    for (int i = 0; i < 20; i++) {
        snprintf(&out_hex[i * 2], 3, "%02x", (unsigned int)digest[i]);
    }
    out_hex[40] = '\0';
}

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id != HTTP_EVENT_ON_DATA || evt->user_data == NULL || evt->data_len <= 0) {
        return ESP_OK;
    }

    http_resp_buf_t *buf = (http_resp_buf_t *)evt->user_data;
    if (buf->overflow) {
        return ESP_OK;
    }

    size_t needed = buf->len + (size_t)evt->data_len + 1;
    if (needed > NS_MAX_RESPONSE_BYTES) {
        ESP_LOGW(TAG, "HTTP response exceeded %d bytes; truncating", NS_MAX_RESPONSE_BYTES);
        buf->overflow = true;
        return ESP_OK;
    }

    if (needed > buf->cap) {
        size_t new_cap = buf->cap == 0 ? NS_INIT_BUFFER_BYTES : buf->cap * 2;
        while (new_cap < needed) {
            new_cap *= 2;
        }
        if (new_cap > NS_MAX_RESPONSE_BYTES) {
            new_cap = NS_MAX_RESPONSE_BYTES;
        }
        char *resized = realloc(buf->data, new_cap);
        if (resized == NULL) {
            ESP_LOGE(TAG, "Out of memory allocating %zu bytes for HTTP response", new_cap);
            buf->overflow = true;
            return ESP_ERR_NO_MEM;
        }
        buf->data = resized;
        buf->cap = new_cap;
    }

    memcpy(buf->data + buf->len, evt->data, (size_t)evt->data_len);
    buf->len += (size_t)evt->data_len;
    buf->data[buf->len] = '\0';
    return ESP_OK;
}

static esp_err_t perform_get(const char *url, int *out_http_status, char **out_body)
{
    *out_http_status = 0;
    *out_body = NULL;

    http_resp_buf_t resp = {
        .data = malloc(NS_INIT_BUFFER_BYTES),
        .len = 0,
        .cap = NS_INIT_BUFFER_BYTES,
        .overflow = false,
    };
    if (resp.data == NULL) {
        return ESP_ERR_NO_MEM;
    }
    resp.data[0] = '\0';

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = NS_HTTP_TIMEOUT_MS,
        .event_handler = http_event_handler,
        .user_data = &resp,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == NULL) {
        free(resp.data);
        return ESP_FAIL;
    }

    esp_http_client_set_header(client, "Accept", "application/json");
    esp_http_client_set_header(client, "Accept-Encoding", "identity");
#if CONFIG_NS_AUTH_API_SECRET
    if (s_api_secret_sha1[0] != '\0') {
        esp_http_client_set_header(client, "api-secret", s_api_secret_sha1);
    }
#endif

    esp_err_t err = esp_http_client_perform(client);
    *out_http_status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GET %s failed: %s", url, esp_err_to_name(err));
        free(resp.data);
        return err;
    }
    if (resp.overflow) {
        free(resp.data);
        return ESP_ERR_NO_MEM;
    }

    *out_body = resp.data;
    return ESP_OK;
}

static void build_endpoint_url(const char *path_and_query, bool has_existing_query, char *out_url, size_t out_len)
{
#if CONFIG_NS_AUTH_TOKEN
    if (strlen(CONFIG_NS_API_TOKEN) > 0) {
        snprintf(out_url, out_len, "%s%s%ctoken=%s",
                 s_base_url,
                 path_and_query,
                 has_existing_query ? '&' : '?',
                 CONFIG_NS_API_TOKEN);
        return;
    }
#else
    (void)has_existing_query;
#endif
    snprintf(out_url, out_len, "%s%s", s_base_url, path_and_query);
}

static int normalize_threshold_mgdl(double raw_val)
{
    if (raw_val <= 0.0) {
        return 0;
    }
    /* Some Nightscout plugins report thresholds already converted to mmol/L (<= 30). */
    if (raw_val <= 30.0) {
        return (int)llround(raw_val * NS_MGDL_PER_MMOLL);
    }
    return (int)llround(raw_val);
}

static void read_threshold_field(const cJSON *parent, const char *key, int *target_mgdl)
{
    if (parent == NULL || target_mgdl == NULL) {
        return;
    }
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(parent, key);
    if (cJSON_IsNumber(item)) {
        int val = normalize_threshold_mgdl(item->valuedouble);
        if (val > 0) {
            *target_mgdl = val;
        }
    }
}

esp_err_t nightscout_client_init(void)
{
    strlcpy(s_base_url, CONFIG_NS_BASE_URL, sizeof(s_base_url));
    size_t len = strlen(s_base_url);
    while (len > 0 && s_base_url[len - 1] == '/') {
        s_base_url[--len] = '\0';
    }

    if (len == 0) {
        ESP_LOGE(TAG, "CONFIG_NS_BASE_URL is empty");
        return ESP_ERR_INVALID_ARG;
    }

#if CONFIG_NS_AUTH_API_SECRET
    if (strlen(CONFIG_NS_API_SECRET) > 0) {
        compute_sha1_hex(CONFIG_NS_API_SECRET, s_api_secret_sha1);
        ESP_LOGI(TAG, "Nightscout client initialized with SHA-1 api-secret auth");
    } else {
        ESP_LOGW(TAG, "API Secret mode selected, but CONFIG_NS_API_SECRET is empty");
    }
#elif CONFIG_NS_AUTH_TOKEN
    ESP_LOGI(TAG, "Nightscout client initialized with token auth");
#else
    ESP_LOGI(TAG, "Nightscout client initialized (no auth)");
#endif

    return ESP_OK;
}

esp_err_t nightscout_fetch_status(ns_unit_t *out_unit, ns_thresholds_t *out_thresholds)
{
    char url[512];
    build_endpoint_url("/api/v1/status.json", false, url, sizeof(url));

    int status = 0;
    char *body = NULL;
    esp_err_t err = perform_get(url, &status, &body);
    if (err != ESP_OK) {
        return err;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "status.json returned HTTP %d", status);
        free(body);
        return ESP_FAIL;
    }

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (root == NULL) {
        ESP_LOGE(TAG, "Failed to parse status.json");
        return ESP_ERR_INVALID_RESPONSE;
    }

    const cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    if (cJSON_IsObject(settings)) {
        if (out_unit != NULL) {
            const cJSON *units_item = cJSON_GetObjectItemCaseSensitive(settings, "units");
            if (cJSON_IsString(units_item) && units_item->valuestring != NULL) {
                if (strncasecmp(units_item->valuestring, "mmol", 4) == 0) {
                    *out_unit = NS_UNIT_MODE_MMOLL;
                } else {
                    *out_unit = NS_UNIT_MODE_MGDL;
                }
                ESP_LOGI(TAG, "Server unit preference: %s", ns_unit_label(*out_unit));
            }
        }

        if (out_thresholds != NULL) {
            const cJSON *thresholds = cJSON_GetObjectItemCaseSensitive(settings, "thresholds");
            const cJSON *src = cJSON_IsObject(thresholds) ? thresholds : settings;
            read_threshold_field(src, "bgLow", &out_thresholds->urgent_low_mgdl);
            read_threshold_field(src, "bgTargetBottom", &out_thresholds->low_mgdl);
            read_threshold_field(src, "bgTargetTop", &out_thresholds->high_mgdl);
            read_threshold_field(src, "bgHigh", &out_thresholds->urgent_high_mgdl);
        }
    }

    cJSON_Delete(root);
    return ESP_OK;
}

esp_err_t nightscout_fetch_entries(ns_data_snapshot_t *snapshot, size_t max_count)
{
    if (snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (max_count == 0) {
        max_count = 1;
    } else if (max_count > NS_MAX_HISTORY_ENTRIES) {
        max_count = NS_MAX_HISTORY_ENTRIES;
    }

    char path[64];
    snprintf(path, sizeof(path), "/api/v1/entries/sgv.json?count=%u", (unsigned int)max_count);

    char url[512];
    build_endpoint_url(path, true, url, sizeof(url));

    int http_status = 0;
    char *body = NULL;
    esp_err_t err = perform_get(url, &http_status, &body);
    snapshot->http_status = http_status;

    if (err != ESP_OK) {
        snprintf(snapshot->status_msg, sizeof(snapshot->status_msg),
                 "Network error (%s)", esp_err_to_name(err));
        return err;
    }

    if (http_status != 200) {
        snprintf(snapshot->status_msg, sizeof(snapshot->status_msg),
                 "HTTP %d from Nightscout", http_status);
        free(body);
        return ESP_FAIL;
    }

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (root == NULL || !cJSON_IsArray(root)) {
        snprintf(snapshot->status_msg, sizeof(snapshot->status_msg), "Invalid JSON array");
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    size_t parsed_count = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, root) {
        if (parsed_count >= max_count) {
            break;
        }
        if (!cJSON_IsObject(item)) {
            continue;
        }

        const cJSON *sgv_item = cJSON_GetObjectItemCaseSensitive(item, "sgv");
        if (!cJSON_IsNumber(sgv_item)) {
            continue;
        }

        ns_entry_t *entry = &snapshot->entries[parsed_count];
        memset(entry, 0, sizeof(*entry));
        entry->sgv_mgdl = (int)llround(sgv_item->valuedouble);

        const cJSON *date_item = cJSON_GetObjectItemCaseSensitive(item, "date");
        if (cJSON_IsNumber(date_item)) {
            /* Epoch ms exceeds 32-bit int; read via valuedouble to avoid truncation. */
            entry->timestamp_ms = (int64_t)date_item->valuedouble;
        }

        const cJSON *dir_item = cJSON_GetObjectItemCaseSensitive(item, "direction");
        if (cJSON_IsString(dir_item) && dir_item->valuestring != NULL) {
            entry->direction = ns_direction_from_str(dir_item->valuestring);
        } else {
            const cJSON *trend_item = cJSON_GetObjectItemCaseSensitive(item, "trend");
            if (cJSON_IsNumber(trend_item)) {
                entry->direction = ns_direction_from_trend_num((int)trend_item->valuedouble);
            }
        }

        const cJSON *delta_item = cJSON_GetObjectItemCaseSensitive(item, "delta");
        if (cJSON_IsNumber(delta_item)) {
            entry->delta_mgdl = delta_item->valuedouble;
            entry->has_delta = true;
        }

        const cJSON *noise_item = cJSON_GetObjectItemCaseSensitive(item, "noise");
        if (cJSON_IsNumber(noise_item)) {
            entry->noise = (int)noise_item->valuedouble;
        }

        const cJSON *dev_item = cJSON_GetObjectItemCaseSensitive(item, "device");
        if (cJSON_IsString(dev_item) && dev_item->valuestring != NULL) {
            strlcpy(entry->device, dev_item->valuestring, sizeof(entry->device));
        }

        parsed_count++;
    }

    cJSON_Delete(root);

    if (parsed_count == 0) {
        snprintf(snapshot->status_msg, sizeof(snapshot->status_msg), "No SGV entries returned");
        return ESP_ERR_NOT_FOUND;
    }

    /* Fallback delta computation when Nightscout/uploader omits the 'delta' field. */
    if (!snapshot->entries[0].has_delta && parsed_count >= 2) {
        int64_t gap_ms = snapshot->entries[0].timestamp_ms - snapshot->entries[1].timestamp_ms;
        if (gap_ms > 0 && gap_ms <= NS_MAX_DELTA_GAP_MS) {
            snapshot->entries[0].delta_mgdl =
                (double)(snapshot->entries[0].sgv_mgdl - snapshot->entries[1].sgv_mgdl);
            snapshot->entries[0].has_delta = true;
        }
    }

    snapshot->count = parsed_count;
    snapshot->valid = true;
    snapshot->last_fetch_epoch_s = (int64_t)time(NULL);
    snprintf(snapshot->status_msg, sizeof(snapshot->status_msg), "OK");

    ESP_LOGI(TAG, "Fetched %zu SGV entries (latest: %d mg/dL, dir: %s)",
             parsed_count,
             snapshot->entries[0].sgv_mgdl,
             ns_direction_to_label(snapshot->entries[0].direction));

    return ESP_OK;
}

ns_direction_t ns_direction_from_str(const char *dir_str)
{
    if (dir_str == NULL || dir_str[0] == '\0') {
        return NS_DIR_NONE;
    }
    if (strcasecmp(dir_str, "DoubleUp") == 0) return NS_DIR_DOUBLE_UP;
    if (strcasecmp(dir_str, "SingleUp") == 0) return NS_DIR_SINGLE_UP;
    if (strcasecmp(dir_str, "FortyFiveUp") == 0) return NS_DIR_FORTY_FIVE_UP;
    if (strcasecmp(dir_str, "Flat") == 0) return NS_DIR_FLAT;
    if (strcasecmp(dir_str, "FortyFiveDown") == 0) return NS_DIR_FORTY_FIVE_DOWN;
    if (strcasecmp(dir_str, "SingleDown") == 0) return NS_DIR_SINGLE_DOWN;
    if (strcasecmp(dir_str, "DoubleDown") == 0) return NS_DIR_DOUBLE_DOWN;
    if (strcasecmp(dir_str, "NOT COMPUTABLE") == 0) return NS_DIR_NOT_COMPUTABLE;
    if (strcasecmp(dir_str, "RATE OUT OF RANGE") == 0) return NS_DIR_RATE_OUT_OF_RANGE;
    return NS_DIR_NONE;
}

ns_direction_t ns_direction_from_trend_num(int trend)
{
    switch (trend) {
    case 1: return NS_DIR_DOUBLE_UP;
    case 2: return NS_DIR_SINGLE_UP;
    case 3: return NS_DIR_FORTY_FIVE_UP;
    case 4: return NS_DIR_FLAT;
    case 5: return NS_DIR_FORTY_FIVE_DOWN;
    case 6: return NS_DIR_SINGLE_DOWN;
    case 7: return NS_DIR_DOUBLE_DOWN;
    case 8: return NS_DIR_NOT_COMPUTABLE;
    case 9: return NS_DIR_RATE_OUT_OF_RANGE;
    default: return NS_DIR_NONE;
    }
}

const char *ns_direction_to_label(ns_direction_t dir)
{
    switch (dir) {
    case NS_DIR_DOUBLE_UP:        return "Rapid Rise";
    case NS_DIR_SINGLE_UP:        return "Rising";
    case NS_DIR_FORTY_FIVE_UP:    return "Rising Slowly";
    case NS_DIR_FLAT:             return "Steady";
    case NS_DIR_FORTY_FIVE_DOWN:  return "Falling Slowly";
    case NS_DIR_SINGLE_DOWN:      return "Falling";
    case NS_DIR_DOUBLE_DOWN:      return "Rapid Fall";
    case NS_DIR_NOT_COMPUTABLE:   return "Not Computable";
    case NS_DIR_RATE_OUT_OF_RANGE:return "Out of Range";
    default:                      return "Unknown";
    }
}

void ns_format_glucose(int sgv_mgdl, ns_unit_t unit, char *buf, size_t buf_len)
{
    if (buf == NULL || buf_len == 0) {
        return;
    }
    if (unit == NS_UNIT_MODE_MMOLL) {
        snprintf(buf, buf_len, "%.1f", ns_mgdl_to_mmoll((double)sgv_mgdl));
    } else {
        snprintf(buf, buf_len, "%d", sgv_mgdl);
    }
}

void ns_format_delta(double delta_mgdl, ns_unit_t unit, char *buf, size_t buf_len)
{
    if (buf == NULL || buf_len == 0) {
        return;
    }
    if (unit == NS_UNIT_MODE_MMOLL) {
        double val = ns_mgdl_to_mmoll(delta_mgdl);
        /* Avoid displaying "-0.0" when rounded to 1 decimal place. */
        if (fabs(val) < 0.05) {
            snprintf(buf, buf_len, "+0.0");
        } else {
            snprintf(buf, buf_len, "%+.1f", val);
        }
    } else {
        int rounded = (int)llround(delta_mgdl);
        snprintf(buf, buf_len, "%+d", rounded);
    }
}

