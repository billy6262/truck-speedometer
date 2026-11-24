#include "hw.h"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "storage";
#define NS "speedo"
#define METERS_PART "meters"

static bool init_part(const char *part)
{
    esp_err_t e = nvs_flash_init_partition(part);
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        /* Only ever the settings partition: never wipe the odometer. */
        if (strcmp(part, METERS_PART) == 0)
        {
            ESP_LOGE(TAG, "meters partition unreadable (%s), left alone", esp_err_to_name(e));
            return false;
        }
        nvs_flash_erase_partition(part);
        e = nvs_flash_init_partition(part);
    }
    if (e != ESP_OK)
        ESP_LOGE(TAG, "%s: %s", part, esp_err_to_name(e));
    return e == ESP_OK;
}

void storage_init(void)
{
    init_part(NVS_DEFAULT_PART_NAME);
    init_part(METERS_PART);
}

static esp_err_t open_for(const char *key, nvs_open_mode_t mode, nvs_handle_t *h)
{
    const char *part = strcmp(key, "meters") == 0 ? METERS_PART : NVS_DEFAULT_PART_NAME;
    return nvs_open_from_partition(part, NS, mode, h);
}

bool storage_save(void *ctx, const char *key, const void *buf, size_t len)
{
    nvs_handle_t h;
    esp_err_t e = open_for(key, NVS_READWRITE, &h);
    if (e == ESP_OK)
    {
        e = nvs_set_blob(h, key, buf, len);
        if (e == ESP_OK)
            e = nvs_commit(h);
        nvs_close(h);
    }
    if (e != ESP_OK)
        ESP_LOGE(TAG, "save %s: %s", key, esp_err_to_name(e));
    return e == ESP_OK;
}

size_t storage_load(void *ctx, const char *key, void *buf, size_t cap)
{
    nvs_handle_t h;
    size_t n = cap;
    if (open_for(key, NVS_READONLY, &h) != ESP_OK)
        return 0;
    if (nvs_get_blob(h, key, buf, &n) != ESP_OK)
        n = 0;
    nvs_close(h);
    return n;
}

void storage_erase(void *ctx, const char *key)
{
    nvs_handle_t h;
    if (open_for(key, NVS_READWRITE, &h) != ESP_OK)
        return;
    nvs_erase_key(h, key);
    nvs_commit(h);
    nvs_close(h);
}
