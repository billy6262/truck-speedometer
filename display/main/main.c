/*
 * main.c  —  digital speedometer (ESP32-P4). Starts everything and runs the
 * 100 Hz core task. The logic is in core/ and has no hardware in it.
 */
#include "hw.h"
#include "alarm.h"
#include "logger.h"
#include "offload.h"
#include "ui.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "main";

app_t g_app;
static SemaphoreHandle_t s_lock;

void app_lock(void) { xSemaphoreTakeRecursive(s_lock, portMAX_DELAY); }
void app_unlock(void) { xSemaphoreGiveRecursive(s_lock); }
uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static const app_hal_t HAL = {
    .dev = {.ctx = NULL, .send = can_send, .save = storage_save, .load = storage_load, .erase = storage_erase},
    .log = logger_event,
};

/* Meters and settings are saved by now. Close the logs and let go of the power. */
static void shut_down(void)
{
    inputs_t in;
    ESP_LOGI(TAG, "shutting down");
    io_headlights(false);
    alarm_set(0, 0);
    logger_close();
    ui_brightness(0);
    io_power_hold(false);
    /* Still here: powered from USB, or ACC came back. */
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(100));
        io_read(&in);
        if (in.acc || in.ign)
            esp_restart();
    }
}

static void core_task(void *arg)
{
    TickType_t wake = xTaskGetTickCount();
    uint8_t shown = 0xFF;
    bool low = false;
    for (;;)
    {
        inputs_t in;
        outputs_t out;
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(APP_STEP_MS));
        io_read(&in);

        app_lock();
        can_poll();
        app_step(&g_app, &in, now_ms());
        out = g_app.out;
        app_unlock();

        if (in.power_low && !low)
            logger_flush();
        low = in.power_low;
        if (out.shutdown)
            shut_down();
        io_headlights(out.headlights);
        alarm_set(out.tone_hz, out.volume);
        if (out.brightness != shown)
        {
            shown = out.brightness;
            ui_brightness(shown);
        }
    }
}

void app_main(void)
{
    io_init();
    io_power_hold(true); /* first: ACC may already be gone again */
    s_lock = xSemaphoreCreateRecursiveMutex();
    storage_init();
    app_init(&g_app, &HAL, now_ms());

    light_start();
    logger_start();
    can_start();
    gps_start();
    ui_start();
    alarm_start();
    offload_start();

    /* Above the UI, below CAN receive. */
    xTaskCreatePinnedToCore(core_task, "core", 8192, NULL, 10, NULL, 0);
    ESP_LOGI(TAG, "running");
}
