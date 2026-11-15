/*
 * logger.c — SD/RTC data logger. Core structure implemented; SD mount is guarded
 * behind the Waveshare BSP (fill in the SDIO pin config / bsp_sdcard_mount for
 * your board revision where marked TODO(BSP)).
 */
#include "logger.h"
#include "model.h"
#include "bus.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_timer.h"
#include "esp_log.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

static const char *TAG = "logger";
#define MOUNT_POINT "/sdcard"

static logger_cfg_t s_cfg;
static QueueHandle_t s_raw_q;
static FILE *s_f_raw, *s_f_bin, *s_f_csv;
static char s_session_dir[64];
static uint64_t s_free_bytes;

/* Packed binary record (compact primary log). */
typedef struct __attribute__((packed))
{
    uint64_t uptime_us;
    float wheel_mph, gps_mph;
    uint16_t rpm;
    int16_t coolant_c_x10, oil_c_x10;
    uint16_t oil_kpa;
    uint8_t fuel_pct;
    uint16_t batt_mv;
    uint16_t motor_target_rpm, motor_actual_rpm;
    uint8_t motor_state;
    uint16_t warn_flags;
} bin_record_t;

void logger_submit_raw(const raw_frame_t *f)
{
    if (!s_cfg.enable_raw || !s_raw_q)
        return;
    xQueueSend(s_raw_q, f, 0); /* drop if full — never block CAN RX */
}

uint64_t logger_free_bytes(void) { return s_free_bytes; }
const char *logger_session_dir(void) { return s_session_dir; }

/* ---- SD mount (BSP-specific) ---- */
static bool sd_mount(void)
{
    /* TODO(BSP): mount SDIO microSD via the Waveshare BSP, e.g.:
     *   esp_vfs_fat_sdmmc_mount_config_t m = { .format_if_mount_failed=false,
     *       .max_files=6, .allocation_unit_size=16*1024 };
     *   sdmmc_card_t *card; return bsp_sdcard_mount(...) == ESP_OK;
     * Using the board's SDIO pin mapping from the Waveshare wiki. */
    ESP_LOGW(TAG, "sd_mount() TODO(BSP): wire up SDIO mount for this board rev");
    return false;
}

static void open_session(void)
{
    telemetry_t t;
    model_snapshot(&t);
    char stamp[24];
    if (t.time_valid)
    {
        strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &t.utc);
    }
    else
    {
        snprintf(stamp, sizeof(stamp), "boot_%llu", esp_timer_get_time() / 1000000ULL);
    }
    snprintf(s_session_dir, sizeof(s_session_dir), MOUNT_POINT "/%s", stamp);
    mkdir(s_session_dir, 0777);

    char path[96];
    if (s_cfg.enable_raw)
    {
        snprintf(path, sizeof(path), "%s/bus.canlog", s_session_dir);
        s_f_raw = fopen(path, "wb");
    }
    if (s_cfg.enable_bin)
    {
        snprintf(path, sizeof(path), "%s/log.bin", s_session_dir);
        s_f_bin = fopen(path, "wb");
    }
    if (s_cfg.enable_csv)
    {
        snprintf(path, sizeof(path), "%s/log.csv", s_session_dir);
        s_f_csv = fopen(path, "w");
        if (s_f_csv)
            fprintf(s_f_csv,
                    "uptime_us,wheel_mph,gps_mph,rpm,coolant_c,oil_kpa,oil_c,fuel_pct,batt_v,"
                    "motor_tgt_rpm,motor_act_rpm,motor_state,warn\n");
    }
    ESP_LOGI(TAG, "session %s", s_session_dir);
}

static void write_bin(const telemetry_t *t)
{
    if (!s_f_bin)
        return;
    bin_record_t r = {0};
    r.uptime_us = esp_timer_get_time();
    r.wheel_mph = t->wheel_mph;
    r.gps_mph = t->gps_mph;
    r.rpm = t->rpm;
    r.coolant_c_x10 = (int16_t)(t->coolant_c * 10);
    r.oil_c_x10 = (int16_t)(t->oil_c * 10);
    r.oil_kpa = t->oil_kpa;
    r.fuel_pct = t->fuel_pct;
    r.batt_mv = (uint16_t)(t->batt_v * 1000);
    r.motor_target_rpm = t->motor_target_rpm;
    r.motor_actual_rpm = t->motor_actual_rpm;
    r.motor_state = t->motor_state;
    r.warn_flags = t->warn_flags;
    fwrite(&r, sizeof(r), 1, s_f_bin);
}

static void write_csv(const telemetry_t *t)
{
    if (!s_f_csv)
        return;
    fprintf(s_f_csv, "%llu,%.1f,%.1f,%u,%.1f,%u,%.1f,%u,%.2f,%u,%u,%u,0x%04X\n",
            (unsigned long long)esp_timer_get_time(),
            t->wheel_mph, t->gps_mph, t->rpm, t->coolant_c, t->oil_kpa, t->oil_c,
            t->fuel_pct, t->batt_v, t->motor_target_rpm, t->motor_actual_rpm,
            t->motor_state, t->warn_flags);
}

static void logger_task(void *arg)
{
    (void)arg;
    if (!sd_mount())
    {
        ESP_LOGE(TAG, "SD mount failed — logging disabled");
        vTaskDelete(NULL);
        return;
    }
    open_session();

    const TickType_t bin_period = pdMS_TO_TICKS(s_cfg.bin_hz ? 1000 / s_cfg.bin_hz : 10);
    const TickType_t csv_period = pdMS_TO_TICKS(s_cfg.csv_hz ? 1000 / s_cfg.csv_hz : 100);
    TickType_t next_bin = xTaskGetTickCount(), next_csv = next_bin, next_flush = next_bin;
    raw_frame_t raw;

    for (;;)
    {
        /* drain raw frames */
        while (s_f_raw && xQueueReceive(s_raw_q, &raw, 0) == pdTRUE)
        {
            fwrite(&raw, sizeof(raw), 1, s_f_raw);
        }
        TickType_t now = xTaskGetTickCount();
        if (now >= next_bin)
        {
            telemetry_t t;
            model_snapshot(&t);
            write_bin(&t);
            next_bin = now + bin_period;
        }
        if (now >= next_csv)
        {
            telemetry_t t;
            model_snapshot(&t);
            write_csv(&t);
            next_csv = now + csv_period;
        }
        if (now >= next_flush)
        {
            if (s_f_raw)
                fflush(s_f_raw);
            if (s_f_bin)
                fflush(s_f_bin);
            if (s_f_csv)
                fflush(s_f_csv);
            next_flush = now + pdMS_TO_TICKS(1000); /* power-loss safety */
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

bool logger_start(const logger_cfg_t *cfg)
{
    s_cfg = *cfg;
    s_raw_q = xQueueCreate(256, sizeof(raw_frame_t));
    xTaskCreate(logger_task, "logger", 6144, NULL, 5, NULL);
    return true;
}

void logger_safe_close(void)
{
    if (s_f_raw)
    {
        fflush(s_f_raw);
        fclose(s_f_raw);
        s_f_raw = NULL;
    }
    if (s_f_bin)
    {
        fflush(s_f_bin);
        fclose(s_f_bin);
        s_f_bin = NULL;
    }
    if (s_f_csv)
    {
        fflush(s_f_csv);
        fclose(s_f_csv);
        s_f_csv = NULL;
    }
    ESP_LOGI(TAG, "logs closed (safe)");
}
