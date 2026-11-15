/*
 * ui.c — LVGL gauge cluster + settings + calibration + logs (SKELETON).
 * ----------------------------------------------------------------------------
 * The BSP display/touch/LVGL bring-up is board-specific: initialize it with the
 * Waveshare ESP32-P4-WIFI6-Touch-LCD-3.4C BSP (esp_lvgl_port) where marked
 * TODO(BSP). Once `lv_disp` is running, the page builders below populate it.
 *
 * This file wires the data path (model -> widgets) and the calibration actions
 * (buttons -> can_send_config). Widget layout is intentionally minimal; expand
 * the four pages per component-05-display-logging.md.
 */
#include "ui.h"
#include "model.h"
#include "can_bus.h"
#include "bus.h"

#include "lvgl.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"

static const char *TAG = "ui";

/* ---- Cluster widgets ---- */
static lv_obj_t *lbl_speed;
static lv_obj_t *lbl_rpm;
static lv_obj_t *lbl_coolant;
static lv_obj_t *lbl_oilp;
static lv_obj_t *lbl_oilt;
static lv_obj_t *lbl_volts;
static lv_obj_t *bar_fuel;
static lv_obj_t *lbl_warn;

static void grey_if_stale(lv_obj_t *o, bool stale)
{
    lv_obj_set_style_text_opa(o, stale ? LV_OPA_40 : LV_OPA_COVER, 0);
}

/* Periodic refresh: copy model -> widgets. Runs in the LVGL context. */
static void refresh_cb(lv_timer_t *t)
{
    (void)t;
    telemetry_t m;
    model_snapshot(&m);

    lv_label_set_text_fmt(lbl_speed, "%.0f", m.wheel_mph);
    grey_if_stale(lbl_speed, model_source_stale(m.t_speed_ms, 500));

    lv_label_set_text_fmt(lbl_rpm, "%u", m.rpm);
    grey_if_stale(lbl_rpm, model_source_stale(m.t_eng1_ms, 1000));

    lv_label_set_text_fmt(lbl_coolant, "%.0f C", m.coolant_c);
    grey_if_stale(lbl_coolant, model_source_stale(m.t_eng1_ms, 1000));

    lv_label_set_text_fmt(lbl_oilp, "%u kPa", m.oil_kpa);
    lv_label_set_text_fmt(lbl_oilt, "%.0f C", m.oil_c);
    grey_if_stale(lbl_oilp, model_source_stale(m.t_eng2_ms, 1000));
    grey_if_stale(lbl_oilt, model_source_stale(m.t_eng2_ms, 1000));

    lv_label_set_text_fmt(lbl_volts, "%.1f V", m.batt_v);
    lv_bar_set_value(bar_fuel, m.fuel_pct, LV_ANIM_OFF);
    grey_if_stale(lbl_volts, model_source_stale(m.t_fuel_ms, 2000));

    lv_label_set_text_fmt(lbl_warn, "%s%s%s%s%s",
                          (m.warn_flags & WARN_OIL_PRESSURE) ? "OILP " : "",
                          (m.warn_flags & WARN_COOLANT_HOT) ? "TEMP " : "",
                          (m.warn_flags & WARN_OIL_HOT) ? "OILT " : "",
                          (m.warn_flags & WARN_LOW_VOLTAGE) ? "BATT " : "",
                          (m.warn_flags & WARN_LOW_FUEL) ? "FUEL " : "");
}

/* ---- Page builders (minimal; expand per doc) ---- */
static void build_cluster(lv_obj_t *scr)
{
    lbl_speed = lv_label_create(scr);
    lbl_rpm = lv_label_create(scr);
    lbl_coolant = lv_label_create(scr);
    lbl_oilp = lv_label_create(scr);
    lbl_oilt = lv_label_create(scr);
    lbl_volts = lv_label_create(scr);
    lbl_warn = lv_label_create(scr);
    bar_fuel = lv_bar_create(scr);
    lv_bar_set_range(bar_fuel, 0, 100);

    /* TODO: real round-cluster layout (speed arc, RPM arc, gauge positions,
     * warning icons around the perimeter). Positions omitted for brevity. */
    lv_obj_align(lbl_speed, LV_ALIGN_CENTER, 0, -20);
    lv_obj_align(lbl_rpm, LV_ALIGN_CENTER, 0, 30);
    lv_obj_align(lbl_coolant, LV_ALIGN_LEFT_MID, 20, 0);
    lv_obj_align(lbl_oilp, LV_ALIGN_RIGHT_MID, -20, -20);
    lv_obj_align(lbl_oilt, LV_ALIGN_RIGHT_MID, -20, 20);
    lv_obj_align(lbl_volts, LV_ALIGN_BOTTOM_MID, 0, -40);
    lv_obj_align(bar_fuel, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_align(lbl_warn, LV_ALIGN_TOP_MID, 0, 20);
}

/* Example calibration action: NODE A "set K_sensor" from a measured GPS speed. */
void ui_cal_set_k_sensor(float measured_hz, float gps_mph)
{
    if (gps_mph < 1.0f)
        return;
    float k = measured_hz / gps_mph; /* Hz per mph */
    can_send_config(NODE_ID_A, PARAM_K_SENSOR, FLOAT_TO_MILLI(k));
}

/* Example: set motor K_cable (motor rpm per mph). */
void ui_cal_set_k_cable(float rpm_per_mph)
{
    can_send_config(NODE_ID_B, PARAM_K_CABLE, FLOAT_TO_MILLI(rpm_per_mph));
}

/* TODO: build_settings(scr), build_calibration(scr), build_logs(scr) +
 * a tabview / navigation. Calibration widgets call the ui_cal_* helpers. */

void ui_start(void)
{
    /* TODO(BSP): bring up panel + touch + LVGL, e.g.:
     *   bsp_display_start();  lv_disp_t *d = bsp_display_get();  bsp_display_backlight_on();
     * Then create the active screen below. */
    ESP_LOGW(TAG, "ui_start(): TODO(BSP) init panel/touch/LVGL for this board rev");

    lvgl_port_lock(0);
    lv_obj_t *scr = lv_scr_act();
    build_cluster(scr);
    lv_timer_create(refresh_cb, 50, NULL); /* 20 Hz UI refresh */
    lvgl_port_unlock();
}
