#include "logger.h"
#include "hw.h"
#include "log_format.h"

#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bsp/esp32_p4_wifi6_touch_lcd_xc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

static const char *TAG = "log";
#define MOUNT CONFIG_BSP_SD_MOUNT_POINT

typedef struct __attribute__((packed))
{
    uint64_t ts_us;
    uint32_t id;
    uint8_t dlc;
    uint8_t data[8];
} can_rec_t;

typedef struct
{
    int64_t unix_s;
    uint32_t ms;
    char text[96];
} event_rec_t;

enum
{
    F_CAN,
    F_UBX,
    F_BIN,
    F_CSV,
    F_GPX,
    F_EVENTS,
    F_COUNT
};
static const char *const NAME[F_COUNT] = {"bus.canlog", "gps.ubx", "log.bin", "log.csv", "track.gpx", "events.log"};

static QueueHandle_t s_can, s_events;
static StreamBufferHandle_t s_ubx;
static SemaphoreHandle_t s_done;
static FILE *s_f[F_COUNT];
static char s_dir[48];
static int s_part;
static log_layout_t s_layout;
static log_row_t s_row;
static uint8_t s_buf[4096];
static volatile bool s_sd, s_open, s_want_open = true, s_want_flush, s_closing;
static volatile uint64_t s_free;
static volatile uint32_t s_dropped;

/* ---------------------------- producers --------------------------------- */

void logger_can(uint64_t ts_us, uint32_t id, uint8_t dlc, const uint8_t *data)
{
    can_rec_t r = {.ts_us = ts_us, .id = id, .dlc = dlc};
    if (!s_open)
        return;
    memcpy(r.data, data, 8);
    if (xQueueSend(s_can, &r, 0) != pdTRUE)
        s_dropped++;
}

void logger_ubx(const uint8_t *data, size_t n)
{
    if (s_open && xStreamBufferSend(s_ubx, data, n, 0) != n)
        s_dropped++;
}

void logger_event(void *ctx, const char *text)
{
    event_rec_t r;
    r.unix_s = (int64_t)time(NULL);
    r.ms = now_ms();
    snprintf(r.text, sizeof r.text, "%s", text);
    ESP_LOGI("event", "%s", text);
    if (s_events)
        xQueueSend(s_events, &r, 0);
}

/* ---------------------------- files ------------------------------------- */

static void write_all(int f, const void *p, size_t n)
{
    if (s_f[f] && n && fwrite(p, 1, n, s_f[f]) != n)
    {
        ESP_LOGE(TAG, "write %s failed", NAME[f]);
        s_sd = false; /* card gone or full: the task closes and retries */
    }
}

static void sync_all(void)
{
    int i;
    for (i = 0; i < F_COUNT; i++)
        if (s_f[i])
        {
            fflush(s_f[i]);
            fsync(fileno(s_f[i]));
        }
}

static void close_files(void)
{
    int i;
    if (s_f[F_GPX])
        fputs(LOG_GPX_TAIL, s_f[F_GPX]);
    for (i = 0; i < F_COUNT; i++)
        if (s_f[i])
        {
            fflush(s_f[i]);
            fsync(fileno(s_f[i]));
            fclose(s_f[i]);
            s_f[i] = NULL;
        }
    s_open = false;
}

static bool enabled(const settings_t *s, int f)
{
    switch (f)
    {
    case F_CAN:
        return s->log_raw;
    case F_UBX:
        return s->log_ubx;
    case F_BIN:
        return s->log_bin;
    case F_CSV:
        return s->log_csv;
    case F_GPX:
        return s->log_gpx;
    default:
        return true;
    }
}

/* Part 0 is the plain name; a new layout or a full file makes _1, _2, ... */
static void open_file(int f)
{
    char path[96];
    if (s_part == 0)
        snprintf(path, sizeof path, "%s/%s", s_dir, NAME[f]);
    else
    {
        const char *dot = strchr(NAME[f], '.');
        snprintf(path, sizeof path, "%s/%.*s_%d%s", s_dir, (int)(dot - NAME[f]), NAME[f], s_part, dot);
    }
    s_f[f] = fopen(path, "wb");
    if (!s_f[f])
    {
        ESP_LOGE(TAG, "can't create %s", path);
        s_sd = false;
    }
}

static void open_files(const settings_t *s)
{
    int f;
    for (f = 0; f < F_COUNT; f++)
        if (enabled(s, f))
            open_file(f);
    write_all(F_BIN, s_buf, log_bin_header(&s_layout, s_buf, sizeof s_buf));
    write_all(F_CSV, s_buf, log_csv_header(&s_layout, (char *)s_buf, sizeof s_buf));
    write_all(F_GPX, LOG_GPX_HEAD, sizeof LOG_GPX_HEAD - 1);
    s_open = true;
}

static bool open_session(const settings_t *s)
{
    const time_t t = time(NULL);
    struct tm tm;
    int i;
    gmtime_r(&t, &tm);
    if (tm.tm_year >= 124) /* the clock is set (RTC or GPS) */
    {
        strftime(s_dir, sizeof s_dir, MOUNT "/%Y%m%d_%H%M%S", &tm);
        mkdir(s_dir, 0777);
    }
    else /* number them */
        for (i = 1; i < 10000; i++)
        {
            snprintf(s_dir, sizeof s_dir, MOUNT "/boot%04d", i);
            if (mkdir(s_dir, 0777) == 0)
                break;
        }
    s_part = 0;
    app_lock();
    log_layout(&g_app, &s_layout);
    app_unlock();
    open_files(s);
    ESP_LOGI(TAG, "session %s", s_dir);
    return s_sd;
}

static void next_part(const settings_t *s)
{
    close_files();
    s_part++;
    app_lock();
    log_layout(&g_app, &s_layout);
    app_unlock();
    open_files(s);
}

static void update_free(void)
{
    uint64_t total, free_b;
    if (esp_vfs_fat_info(MOUNT, &total, &free_b) == ESP_OK)
        s_free = free_b;
    /* TODO(logging): delete the oldest sessions when the card is nearly full */
}

/* ---------------------------- task -------------------------------------- */

static void drain(void)
{
    can_rec_t c;
    event_rec_t e;
    size_t n;
    while (xQueueReceive(s_can, &c, 0) == pdTRUE)
        write_all(F_CAN, &c, sizeof c);
    while ((n = xStreamBufferReceive(s_ubx, s_buf, sizeof s_buf, 0)) > 0)
        write_all(F_UBX, s_buf, n);
    while (s_f[F_EVENTS] && xQueueReceive(s_events, &e, 0) == pdTRUE)
        fprintf(s_f[F_EVENTS], "%lld %lu %s\n", (long long)e.unix_s, (unsigned long)e.ms, e.text);
}

static void logger_task(void *arg)
{
    uint32_t t_bin = 0, t_csv = 0, t_gpx = 0, t_flush = 0, t_check = 0, t_try = 0;
    settings_t s;
    for (;;)
    {
        const uint32_t now = now_ms();
        app_lock();
        s = g_app.set;
        app_unlock();

        if (!s_open)
        {
            if (s_want_open && (t_try == 0 || now - t_try > 5000u))
            {
                t_try = now ? now : 1u;
                s_sd = bsp_sdcard_mount() == ESP_OK;
                if (s_sd && !open_session(&s))
                    close_files();
                if (!s_sd)
                    bsp_sdcard_unmount();
            }
            if (s_closing)
            {
                s_closing = false;
                xSemaphoreGive(s_done);
            }
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        drain();
        if (now - t_bin >= 1000u / s.bin_hz || now - t_csv >= 1000u / s.csv_hz)
        {
            const bool bin = now - t_bin >= 1000u / s.bin_hz, csv = now - t_csv >= 1000u / s.csv_hz;
            app_lock();
            log_sample(&g_app, &s_layout, (uint64_t)esp_timer_get_time(), &s_row);
            app_unlock();
            if (bin)
            {
                t_bin = now;
                write_all(F_BIN, s_buf, log_bin_row(&s_layout, &s_row, s_buf, sizeof s_buf));
            }
            if (csv)
            {
                t_csv = now;
                write_all(F_CSV, s_buf, log_csv_row(&s_layout, &s_row, (char *)s_buf, sizeof s_buf));
            }
        }
        if (now - t_gpx >= 1000u)
        {
            size_t n;
            t_gpx = now;
            app_lock();
            n = log_gpx_point(&g_app, (char *)s_buf, sizeof s_buf);
            app_unlock();
            write_all(F_GPX, s_buf, n);
        }
        if (s_want_flush || now - t_flush >= 1000u)
        {
            s_want_flush = false;
            t_flush = now;
            sync_all();
        }
        if (now - t_check >= 5000u)
        {
            bool same, full = false;
            int f;
            t_check = now;
            update_free();
            app_lock();
            same = log_layout_same(&g_app, &s_layout);
            app_unlock();
            for (f = 0; f < F_COUNT; f++)
                full |= s_f[f] && (uint32_t)(ftell(s_f[f]) >> 20) >= s.rotate_mb;
            if (!same || full)
                next_part(&s);
        }
        if (s_closing || !s_sd)
        {
            const bool asked = s_closing;
            drain();
            close_files();
            bsp_sdcard_unmount();
            s_sd = false;
            if (asked)
            {
                s_want_open = false;
                s_closing = false;
                xSemaphoreGive(s_done);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

void logger_start(void)
{
    s_can = xQueueCreate(512, sizeof(can_rec_t));
    s_events = xQueueCreate(32, sizeof(event_rec_t));
    s_ubx = xStreamBufferCreate(16384, 1);
    s_done = xSemaphoreCreateBinary();
    xTaskCreatePinnedToCore(logger_task, "logger", 8192, NULL, 5, NULL, 1);
}

void logger_flush(void) { s_want_flush = true; }

void logger_close(void)
{
    s_want_open = false;
    s_closing = true;
    xSemaphoreTake(s_done, pdMS_TO_TICKS(3000));
}

void logger_open(void) { s_want_open = true; }

void logger_status(bool *sd_ok, bool *logging, uint64_t *free_bytes)
{
    *sd_ok = s_sd;
    *logging = s_open;
    *free_bytes = s_free;
}

uint32_t logger_dropped(void) { return s_dropped; }
