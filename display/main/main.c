/*
 * main.c — app entry point for the ESP32-P4 gauge display + logger.
 * Init order: NVS -> model -> logger (SD) -> CAN RX -> UI (LVGL).
 */
#include "model.h"
#include "can_bus.h"
#include "logger.h"
#include "ui.h"

#include "nvs_flash.h"
#include "esp_log.h"

static const char *TAG = "app";

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    model_init();

    /* Default logging: all three formats, high-rate. Overridable from Settings. */
    logger_cfg_t lc = {
        .enable_raw = true,
        .enable_bin = true,
        .enable_csv = true,
        .bin_hz = 100,
        .csv_hz = 10,
        .rotate_mb = 256,
    };
    logger_start(&lc);

    can_bus_start();
    ui_start();

    ESP_LOGI(TAG, "gauge display running");
}
