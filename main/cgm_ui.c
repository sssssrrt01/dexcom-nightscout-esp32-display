#include "cgm_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_lvgl_port.h"
#include "sdkconfig.h"

#define COLOR_BG_MAIN       lv_color_hex(0x0B0F17)
#define COLOR_BG_CARD       lv_color_hex(0x141C28)
#define COLOR_BORDER_CARD   lv_color_hex(0x222E40)
#define COLOR_TEXT_PRIMARY  lv_color_hex(0xF3F6FA)
#define COLOR_TEXT_MUTED    lv_color_hex(0x8C99AD)
#define COLOR_GRID_LINE     lv_color_hex(0x1E293B)

#define COLOR_IN_RANGE      lv_color_hex(0x22C55E)
#define COLOR_WARNING       lv_color_hex(0xFFB020)
#define COLOR_URGENT        lv_color_hex(0xFF4757)
#define COLOR_STALE         lv_color_hex(0x7D899B)
#define COLOR_ACCENT_BLUE   lv_color_hex(0x38BDF8)

typedef struct {
    bool initialized;
    bool compact;
    int32_t hres;
    int32_t vres;

    lv_obj_t *lbl_wifi;
    lv_obj_t *lbl_age;
    lv_obj_t *lbl_unit;

    lv_obj_t *hero_card;
    lv_obj_t *lbl_bg;
    lv_obj_t *arrow_box;
    lv_obj_t *line_arrow1;
    lv_obj_t *line_arrow2;
    lv_obj_t *lbl_arrow_unknown;
    lv_obj_t *lbl_delta;
    lv_obj_t *lbl_trend_text;
    lv_obj_t *lbl_source;

    lv_obj_t *chart_card;
    lv_obj_t *chart;
    lv_chart_series_t *series;
    lv_obj_t *lbl_chart_max;
    lv_obj_t *lbl_chart_min;
    lv_obj_t *lbl_status_msg;
} ui_state_t;

static ui_state_t s_ui = {0};

/* Static backing point arrays required by LVGL lv_line (must outlive calls). */
static lv_point_precise_t s_arrow1_pts[5];
static lv_point_precise_t s_arrow2_pts[5];

static lv_color_t pick_glucose_color(int sgv_mgdl, const ns_thresholds_t *th, bool is_stale)
{
    if (is_stale) {
        return COLOR_STALE;
    }
    if (sgv_mgdl <= th->urgent_low_mgdl || sgv_mgdl >= th->urgent_high_mgdl) {
        return COLOR_URGENT;
    }
    if (sgv_mgdl < th->low_mgdl || sgv_mgdl > th->high_mgdl) {
        return COLOR_WARNING;
    }
    return COLOR_IN_RANGE;
}

static bool compute_reading_age(const ns_data_snapshot_t *snapshot, int *out_minutes, bool *out_stale)
{
    *out_minutes = -1;
    *out_stale = false;

    if (snapshot == NULL || !snapshot->valid || snapshot->count == 0) {
        return false;
    }

    int64_t reading_ms = snapshot->entries[0].timestamp_ms;
    time_t now_s = 0;
    time(&now_s);

    if (reading_ms <= 0 || now_s < 1700000000LL) {
        return false;
    }

    int64_t age_s = (int64_t)now_s - (reading_ms / 1000LL);
    if (age_s < 0) {
        age_s = 0;
    }

    int age_min = (int)(age_s / 60LL);
    *out_minutes = age_min;
    *out_stale = (age_min >= CONFIG_NS_STALE_AFTER_MIN);
    return true;
}

static void update_wifi_indicator(bool wifi_ok, int wifi_rssi)
{
    if (!wifi_ok) {
        lv_label_set_text(s_ui.lbl_wifi, LV_SYMBOL_WARNING " No Wi-Fi");
        lv_obj_set_style_text_color(s_ui.lbl_wifi, COLOR_URGENT, 0);
        return;
    }

    if (s_ui.compact) {
        lv_label_set_text(s_ui.lbl_wifi, LV_SYMBOL_WIFI);
    } else if (wifi_rssi < 0) {
        lv_label_set_text_fmt(s_ui.lbl_wifi, LV_SYMBOL_WIFI " %d dBm", wifi_rssi);
    } else {
        lv_label_set_text(s_ui.lbl_wifi, LV_SYMBOL_WIFI " Online");
    }
    lv_obj_set_style_text_color(s_ui.lbl_wifi, COLOR_ACCENT_BLUE, 0);
}

static void update_age_label(const ns_data_snapshot_t *snapshot)
{
    int age_min = -1;
    bool stale = false;
    if (!compute_reading_age(snapshot, &age_min, &stale)) {
        lv_label_set_text(s_ui.lbl_age, "Waiting...");
        lv_obj_set_style_text_color(s_ui.lbl_age, COLOR_TEXT_MUTED, 0);
        return;
    }

    if (stale) {
        lv_label_set_text_fmt(s_ui.lbl_age, "STALE %dm", age_min);
        lv_obj_set_style_text_color(s_ui.lbl_age, COLOR_WARNING, 0);
    } else if (age_min == 0) {
        lv_label_set_text(s_ui.lbl_age, "Just now");
        lv_obj_set_style_text_color(s_ui.lbl_age, COLOR_TEXT_MUTED, 0);
    } else {
        lv_label_set_text_fmt(s_ui.lbl_age, "%dm ago", age_min);
        lv_obj_set_style_text_color(s_ui.lbl_age, COLOR_TEXT_MUTED, 0);
    }
}

static void set_scaled_arrow(lv_point_precise_t dst[5],
                             const int src[5][2],
                             int size_px,
                             int x_offset_40)
{
    const float scale = (float)size_px / 40.0f;
    for (int i = 0; i < 5; i++) {
        dst[i].x = (lv_value_precise_t)llroundf((float)(src[i][0] + x_offset_40) * scale);
        dst[i].y = (lv_value_precise_t)llroundf((float)src[i][1] * scale);
    }
}

static void update_trend_arrow(ns_direction_t dir, lv_color_t color)
{
    static const int pts_up[5][2]        = {{20, 34}, {20, 6}, {11, 15}, {20, 6}, {29, 15}};
    static const int pts_down[5][2]      = {{20, 6}, {20, 34}, {11, 25}, {20, 34}, {29, 25}};
    static const int pts_flat[5][2]      = {{6, 20}, {34, 20}, {25, 11}, {34, 20}, {25, 29}};
    static const int pts_45_up[5][2]     = {{8, 32}, {32, 8}, {20, 8}, {32, 8}, {32, 20}};
    static const int pts_45_down[5][2]   = {{8, 8}, {32, 32}, {32, 20}, {32, 32}, {20, 32}};
    static const int pts_dbl_up[5][2]    = {{20, 34}, {20, 6}, {14, 13}, {20, 6}, {26, 13}};
    static const int pts_dbl_down[5][2]  = {{20, 6}, {20, 34}, {14, 27}, {20, 34}, {26, 27}};

    const int box = s_ui.compact ? 28 : 40;
    bool show_arrow1 = true;
    bool show_arrow2 = false;

    switch (dir) {
    case NS_DIR_DOUBLE_UP:
        set_scaled_arrow(s_arrow1_pts, pts_dbl_up, box, -8);
        set_scaled_arrow(s_arrow2_pts, pts_dbl_up, box, 8);
        show_arrow2 = true;
        break;
    case NS_DIR_SINGLE_UP:
        set_scaled_arrow(s_arrow1_pts, pts_up, box, 0);
        break;
    case NS_DIR_FORTY_FIVE_UP:
        set_scaled_arrow(s_arrow1_pts, pts_45_up, box, 0);
        break;
    case NS_DIR_FLAT:
        set_scaled_arrow(s_arrow1_pts, pts_flat, box, 0);
        break;
    case NS_DIR_FORTY_FIVE_DOWN:
        set_scaled_arrow(s_arrow1_pts, pts_45_down, box, 0);
        break;
    case NS_DIR_SINGLE_DOWN:
        set_scaled_arrow(s_arrow1_pts, pts_down, box, 0);
        break;
    case NS_DIR_DOUBLE_DOWN:
        set_scaled_arrow(s_arrow1_pts, pts_dbl_down, box, -8);
        set_scaled_arrow(s_arrow2_pts, pts_dbl_down, box, 8);
        show_arrow2 = true;
        break;
    default:
        show_arrow1 = false;
        break;
    }

    if (show_arrow1) {
        lv_obj_remove_flag(s_ui.line_arrow1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_line_color(s_ui.line_arrow1, color, 0);
        lv_line_set_points(s_ui.line_arrow1, s_arrow1_pts, 5);
        lv_obj_add_flag(s_ui.lbl_arrow_unknown, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui.line_arrow1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_ui.lbl_arrow_unknown, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(s_ui.lbl_arrow_unknown, color, 0);
    }

    if (show_arrow2) {
        lv_obj_remove_flag(s_ui.line_arrow2, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_line_color(s_ui.line_arrow2, color, 0);
        lv_line_set_points(s_ui.line_arrow2, s_arrow2_pts, 5);
    } else {
        lv_obj_add_flag(s_ui.line_arrow2, LV_OBJ_FLAG_HIDDEN);
    }
}

static void update_history_chart(const ns_data_snapshot_t *snapshot, lv_color_t line_color)
{
    if (snapshot == NULL || !snapshot->valid || snapshot->count == 0) {
        return;
    }

    int min_mgdl = snapshot->thresholds.low_mgdl > 0 ? snapshot->thresholds.low_mgdl - 15 : 55;
    int max_mgdl = snapshot->thresholds.high_mgdl > 0 ? snapshot->thresholds.high_mgdl + 20 : 200;

    for (size_t i = 0; i < snapshot->count; i++) {
        int val = snapshot->entries[i].sgv_mgdl;
        if (val - 15 < min_mgdl) {
            min_mgdl = val - 15;
        }
        if (val + 15 > max_mgdl) {
            max_mgdl = val + 15;
        }
    }
    if (min_mgdl < 35) {
        min_mgdl = 35;
    }
    if (max_mgdl > 420) {
        max_mgdl = 420;
    }
    if (max_mgdl - min_mgdl < 60) {
        max_mgdl = min_mgdl + 60;
    }

    lv_chart_set_point_count(s_ui.chart, (uint32_t)snapshot->count);
    lv_chart_set_range(s_ui.chart, LV_CHART_AXIS_PRIMARY_Y, min_mgdl, max_mgdl);
    lv_chart_set_series_color(s_ui.chart, s_ui.series, line_color);
    lv_chart_set_all_values(s_ui.chart, s_ui.series, LV_CHART_POINT_NONE);

    /* Nightscout returns newest-first (index 0); push oldest -> newest for left-to-right plot. */
    for (size_t i = snapshot->count; i > 0; i--) {
        lv_chart_set_next_value(s_ui.chart, s_ui.series, (int32_t)snapshot->entries[i - 1].sgv_mgdl);
    }
    lv_chart_refresh(s_ui.chart);

    if (s_ui.lbl_chart_max != NULL && s_ui.lbl_chart_min != NULL) {
        char max_buf[16];
        char min_buf[16];
        ns_format_glucose(max_mgdl, snapshot->display_unit, max_buf, sizeof(max_buf));
        ns_format_glucose(min_mgdl, snapshot->display_unit, min_buf, sizeof(min_buf));
        lv_label_set_text(s_ui.lbl_chart_max, max_buf);
        lv_label_set_text(s_ui.lbl_chart_min, min_buf);
    }
}

static void style_card(lv_obj_t *card, int32_t pad)
{
    lv_obj_set_style_bg_color(card, COLOR_BG_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, COLOR_BORDER_CARD, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_set_style_pad_all(card, pad, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
}

esp_err_t cgm_ui_init(lv_display_t *disp)
{
    if (!lvgl_port_lock(0)) {
        return ESP_ERR_TIMEOUT;
    }

    s_ui.hres = lv_display_get_horizontal_resolution(disp);
    s_ui.vres = lv_display_get_vertical_resolution(disp);
    s_ui.compact = (s_ui.vres < 180 || s_ui.hres < 260);

    const int32_t margin = s_ui.compact ? 4 : 8;
    const int32_t top_h = s_ui.compact ? 18 : 24;
    const int32_t hero_h = s_ui.compact ? 56 : 96;
    const int32_t chart_y = margin + top_h + margin + hero_h + margin;
    const int32_t chart_h = s_ui.vres - chart_y - margin;

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, COLOR_BG_MAIN, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* Top Status Bar */
    lv_obj_t *top_bar = lv_obj_create(scr);
    lv_obj_set_pos(top_bar, margin, margin);
    lv_obj_set_size(top_bar, s_ui.hres - 2 * margin, top_h);
    lv_obj_set_style_bg_opa(top_bar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(top_bar, 0, 0);
    lv_obj_set_style_pad_all(top_bar, 0, 0);
    lv_obj_remove_flag(top_bar, LV_OBJ_FLAG_SCROLLABLE);

    s_ui.lbl_wifi = lv_label_create(top_bar);
    lv_obj_set_style_text_font(s_ui.lbl_wifi, &lv_font_montserrat_14, 0);
    lv_label_set_text(s_ui.lbl_wifi, LV_SYMBOL_WIFI " Booting");
    lv_obj_set_style_text_color(s_ui.lbl_wifi, COLOR_TEXT_MUTED, 0);
    lv_obj_align(s_ui.lbl_wifi, LV_ALIGN_LEFT_MID, 0, 0);

    s_ui.lbl_age = lv_label_create(top_bar);
    lv_obj_set_style_text_font(s_ui.lbl_age, &lv_font_montserrat_14, 0);
    lv_label_set_text(s_ui.lbl_age, "Waiting...");
    lv_obj_set_style_text_color(s_ui.lbl_age, COLOR_TEXT_MUTED, 0);
    lv_obj_align(s_ui.lbl_age, LV_ALIGN_CENTER, 0, 0);

    s_ui.lbl_unit = lv_label_create(top_bar);
    lv_obj_set_style_text_font(s_ui.lbl_unit, &lv_font_montserrat_14, 0);
    lv_label_set_text(s_ui.lbl_unit, "mg/dL");
    lv_obj_set_style_text_color(s_ui.lbl_unit, COLOR_TEXT_MUTED, 0);
    lv_obj_align(s_ui.lbl_unit, LV_ALIGN_RIGHT_MID, 0, 0);

    /* Hero Card: Glucose + Geometric Trend Arrow + Delta */
    s_ui.hero_card = lv_obj_create(scr);
    lv_obj_set_pos(s_ui.hero_card, margin, margin + top_h + margin);
    lv_obj_set_size(s_ui.hero_card, s_ui.hres - 2 * margin, hero_h);
    style_card(s_ui.hero_card, s_ui.compact ? 6 : 12);

    s_ui.lbl_bg = lv_label_create(s_ui.hero_card);
    lv_obj_set_style_text_font(s_ui.lbl_bg,
                               s_ui.compact ? &lv_font_montserrat_28 : &lv_font_montserrat_48, 0);
    lv_label_set_text(s_ui.lbl_bg, "---");
    lv_obj_set_style_text_color(s_ui.lbl_bg, COLOR_TEXT_PRIMARY, 0);
    lv_obj_align(s_ui.lbl_bg, LV_ALIGN_LEFT_MID, 4, 0);

    const int arrow_sz = s_ui.compact ? 28 : 40;
    s_ui.arrow_box = lv_obj_create(s_ui.hero_card);
    lv_obj_set_size(s_ui.arrow_box, arrow_sz + 4, arrow_sz + 4);
    lv_obj_set_style_bg_opa(s_ui.arrow_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_ui.arrow_box, 0, 0);
    lv_obj_set_style_pad_all(s_ui.arrow_box, 2, 0);
    lv_obj_remove_flag(s_ui.arrow_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(s_ui.arrow_box, LV_ALIGN_CENTER, s_ui.compact ? -10 : 0, 0);

    const int line_w = s_ui.compact ? 3 : 4;
    s_ui.line_arrow1 = lv_line_create(s_ui.arrow_box);
    lv_obj_set_style_line_width(s_ui.line_arrow1, line_w, 0);
    lv_obj_set_style_line_rounded(s_ui.line_arrow1, true, 0);
    lv_obj_add_flag(s_ui.line_arrow1, LV_OBJ_FLAG_HIDDEN);

    s_ui.line_arrow2 = lv_line_create(s_ui.arrow_box);
    lv_obj_set_style_line_width(s_ui.line_arrow2, line_w, 0);
    lv_obj_set_style_line_rounded(s_ui.line_arrow2, true, 0);
    lv_obj_add_flag(s_ui.line_arrow2, LV_OBJ_FLAG_HIDDEN);

    s_ui.lbl_arrow_unknown = lv_label_create(s_ui.arrow_box);
    lv_obj_set_style_text_font(s_ui.lbl_arrow_unknown,
                               s_ui.compact ? &lv_font_montserrat_20 : &lv_font_montserrat_28, 0);
    lv_label_set_text(s_ui.lbl_arrow_unknown, "?");
    lv_obj_set_style_text_color(s_ui.lbl_arrow_unknown, COLOR_TEXT_MUTED, 0);
    lv_obj_center(s_ui.lbl_arrow_unknown);

    s_ui.lbl_delta = lv_label_create(s_ui.hero_card);
    lv_obj_set_style_text_font(s_ui.lbl_delta,
                               s_ui.compact ? &lv_font_montserrat_14 : &lv_font_montserrat_20, 0);
    lv_label_set_text(s_ui.lbl_delta, "--");
    lv_obj_set_style_text_color(s_ui.lbl_delta, COLOR_TEXT_PRIMARY, 0);
    lv_obj_align(s_ui.lbl_delta, LV_ALIGN_TOP_RIGHT, -2, s_ui.compact ? 2 : 6);

    s_ui.lbl_trend_text = lv_label_create(s_ui.hero_card);
    lv_obj_set_style_text_font(s_ui.lbl_trend_text, &lv_font_montserrat_14, 0);
    lv_label_set_text(s_ui.lbl_trend_text, "Connecting");
    lv_obj_set_style_text_color(s_ui.lbl_trend_text, COLOR_TEXT_MUTED, 0);
    lv_obj_align(s_ui.lbl_trend_text,
                 s_ui.compact ? LV_ALIGN_BOTTOM_RIGHT : LV_ALIGN_RIGHT_MID,
                 -2, s_ui.compact ? -2 : 4);

    if (!s_ui.compact) {
        s_ui.lbl_source = lv_label_create(s_ui.hero_card);
        lv_obj_set_style_text_font(s_ui.lbl_source, &lv_font_montserrat_14, 0);
        lv_label_set_text(s_ui.lbl_source, "Nightscout");
        lv_obj_set_style_text_color(s_ui.lbl_source, COLOR_TEXT_MUTED, 0);
        lv_obj_align(s_ui.lbl_source, LV_ALIGN_BOTTOM_RIGHT, -2, -2);
    }

    /* Bottom Card: Sparkline History Chart */
    s_ui.chart_card = lv_obj_create(scr);
    lv_obj_set_pos(s_ui.chart_card, margin, chart_y);
    lv_obj_set_size(s_ui.chart_card, s_ui.hres - 2 * margin, chart_h);
    style_card(s_ui.chart_card, s_ui.compact ? 4 : 8);

    const int32_t axis_w = s_ui.compact ? 0 : 34;
    const int32_t inner_w = (s_ui.hres - 2 * margin) - (s_ui.compact ? 8 : 16) - axis_w;
    const int32_t inner_h = chart_h - (s_ui.compact ? 8 : 16);

    if (!s_ui.compact) {
        s_ui.lbl_chart_max = lv_label_create(s_ui.chart_card);
        lv_obj_set_style_text_font(s_ui.lbl_chart_max, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_ui.lbl_chart_max, COLOR_TEXT_MUTED, 0);
        lv_label_set_text(s_ui.lbl_chart_max, "200");
        lv_obj_align(s_ui.lbl_chart_max, LV_ALIGN_TOP_LEFT, 0, 0);

        s_ui.lbl_chart_min = lv_label_create(s_ui.chart_card);
        lv_obj_set_style_text_font(s_ui.lbl_chart_min, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_ui.lbl_chart_min, COLOR_TEXT_MUTED, 0);
        lv_label_set_text(s_ui.lbl_chart_min, "55");
        lv_obj_align(s_ui.lbl_chart_min, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    }

    s_ui.chart = lv_chart_create(s_ui.chart_card);
    lv_obj_set_size(s_ui.chart, inner_w, inner_h);
    lv_obj_align(s_ui.chart, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_chart_set_type(s_ui.chart, LV_CHART_TYPE_LINE);
    lv_chart_set_update_mode(s_ui.chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_point_count(s_ui.chart, CONFIG_NS_HISTORY_COUNT);
    lv_chart_set_range(s_ui.chart, LV_CHART_AXIS_PRIMARY_Y, 55, 220);
    lv_chart_set_div_line_count(s_ui.chart, 3, 4);

    lv_obj_set_style_bg_opa(s_ui.chart, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_ui.chart, 0, 0);
    lv_obj_set_style_pad_all(s_ui.chart, 2, 0);
    lv_obj_set_style_line_color(s_ui.chart, COLOR_GRID_LINE, LV_PART_MAIN);
    lv_obj_set_style_line_width(s_ui.chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_size(s_ui.chart, s_ui.compact ? 3 : 4, s_ui.compact ? 3 : 4, LV_PART_INDICATOR);

    s_ui.series = lv_chart_add_series(s_ui.chart, COLOR_IN_RANGE, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(s_ui.chart, s_ui.series, LV_CHART_POINT_NONE);

    s_ui.lbl_status_msg = lv_label_create(s_ui.chart_card);
    lv_obj_set_style_text_font(s_ui.lbl_status_msg, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_ui.lbl_status_msg, COLOR_TEXT_MUTED, 0);
    lv_label_set_text(s_ui.lbl_status_msg, "Waiting for Nightscout...");
    lv_obj_center(s_ui.lbl_status_msg);

    s_ui.initialized = true;
    lvgl_port_unlock();
    return ESP_OK;
}

void cgm_ui_set_boot_status(const char *status_text, bool wifi_ok)
{
    if (!s_ui.initialized || !lvgl_port_lock(0)) {
        return;
    }

    update_wifi_indicator(wifi_ok, 0);
    if (status_text != NULL) {
        lv_label_set_text(s_ui.lbl_trend_text, status_text);
        lv_label_set_text(s_ui.lbl_status_msg, status_text);
        lv_obj_remove_flag(s_ui.lbl_status_msg, LV_OBJ_FLAG_HIDDEN);
    }

    lvgl_port_unlock();
}

void cgm_ui_update_snapshot(const ns_data_snapshot_t *snapshot, bool wifi_ok, int wifi_rssi)
{
    if (!s_ui.initialized || snapshot == NULL || !lvgl_port_lock(0)) {
        return;
    }

    update_wifi_indicator(wifi_ok, wifi_rssi);
    lv_label_set_text(s_ui.lbl_unit, ns_unit_label(snapshot->display_unit));

    if (!snapshot->valid || snapshot->count == 0) {
        lv_label_set_text(s_ui.lbl_bg, "---");
        lv_obj_set_style_text_color(s_ui.lbl_bg, COLOR_STALE, 0);
        lv_label_set_text(s_ui.lbl_delta, "--");
        lv_label_set_text(s_ui.lbl_trend_text, snapshot->status_msg[0] ? snapshot->status_msg : "No data");
        update_trend_arrow(NS_DIR_NONE, COLOR_STALE);
        lv_label_set_text(s_ui.lbl_status_msg,
                          snapshot->status_msg[0] ? snapshot->status_msg : "No readings yet");
        lv_obj_remove_flag(s_ui.lbl_status_msg, LV_OBJ_FLAG_HIDDEN);
        update_age_label(snapshot);
        lvgl_port_unlock();
        return;
    }

    int age_min = -1;
    bool stale = false;
    compute_reading_age(snapshot, &age_min, &stale);

    const ns_entry_t *latest = &snapshot->entries[0];
    const lv_color_t val_color = pick_glucose_color(latest->sgv_mgdl, &snapshot->thresholds, stale);

    char bg_buf[16];
    ns_format_glucose(latest->sgv_mgdl, snapshot->display_unit, bg_buf, sizeof(bg_buf));
    lv_label_set_text(s_ui.lbl_bg, bg_buf);
    lv_obj_set_style_text_color(s_ui.lbl_bg, val_color, 0);

    update_trend_arrow(latest->direction, val_color);

    if (latest->has_delta) {
        char delta_buf[16];
        ns_format_delta(latest->delta_mgdl, snapshot->display_unit, delta_buf, sizeof(delta_buf));
        if (s_ui.compact) {
            lv_label_set_text(s_ui.lbl_delta, delta_buf);
        } else {
            lv_label_set_text_fmt(s_ui.lbl_delta, "%s %s",
                                  delta_buf, ns_unit_label(snapshot->display_unit));
        }
    } else {
        lv_label_set_text(s_ui.lbl_delta, "--");
    }

    lv_label_set_text(s_ui.lbl_trend_text, ns_direction_to_label(latest->direction));

    if (s_ui.lbl_source != NULL) {
        if (snapshot->http_status == 200) {
            lv_label_set_text(s_ui.lbl_source,
                              latest->device[0] != '\0' ? latest->device : "Nightscout");
            lv_obj_set_style_text_color(s_ui.lbl_source, COLOR_TEXT_MUTED, 0);
        } else {
            lv_label_set_text(s_ui.lbl_source, snapshot->status_msg);
            lv_obj_set_style_text_color(s_ui.lbl_source, COLOR_WARNING, 0);
        }
    }

    lv_obj_add_flag(s_ui.lbl_status_msg, LV_OBJ_FLAG_HIDDEN);
    update_history_chart(snapshot, val_color);
    update_age_label(snapshot);

    lvgl_port_unlock();
}

void cgm_ui_refresh_age(const ns_data_snapshot_t *snapshot, bool wifi_ok, int wifi_rssi)
{
    if (!s_ui.initialized || snapshot == NULL || !lvgl_port_lock(0)) {
        return;
    }

    update_wifi_indicator(wifi_ok, wifi_rssi);
    update_age_label(snapshot);

    if (snapshot->valid && snapshot->count > 0) {
        int age_min = -1;
        bool stale = false;
        compute_reading_age(snapshot, &age_min, &stale);
        const lv_color_t val_color =
            pick_glucose_color(snapshot->entries[0].sgv_mgdl, &snapshot->thresholds, stale);
        lv_obj_set_style_text_color(s_ui.lbl_bg, val_color, 0);
        update_trend_arrow(snapshot->entries[0].direction, val_color);
    }

    lvgl_port_unlock();
}

