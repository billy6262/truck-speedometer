#include "model.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include <string.h>

/* Warning thresholds (defaults; overridable from Settings/NVS). */
static float th_oil_kpa_min = 70.0f; /* ~10 psi */
static float th_coolant_c_max = 110.0f;
static float th_oil_c_max = 135.0f;
static float th_batt_v_min = 12.0f;
static float th_fuel_pct_min = 10.0f;

static telemetry_t s_model;
static SemaphoreHandle_t s_mtx;

void model_init(void)
{
    memset(&s_model, 0, sizeof(s_model));
    s_mtx = xSemaphoreCreateMutex();
}

void model_lock(void) { xSemaphoreTake(s_mtx, portMAX_DELAY); }
void model_unlock(void) { xSemaphoreGive(s_mtx); }
telemetry_t *model_get(void) { return &s_model; }

void model_snapshot(telemetry_t *out)
{
    model_lock();
    memcpy(out, &s_model, sizeof(*out));
    model_unlock();
}

bool model_source_stale(uint32_t t_last_ms, uint32_t timeout_ms)
{
    if (t_last_ms == 0)
        return true;
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    return (now - t_last_ms) > timeout_ms;
}

void model_update_warnings(void)
{
    uint16_t w = 0;
    if (!model_source_stale(s_model.t_eng2_ms, 1000) && s_model.oil_kpa < th_oil_kpa_min)
        w |= WARN_OIL_PRESSURE;
    if (!model_source_stale(s_model.t_eng1_ms, 1000) && s_model.coolant_c > th_coolant_c_max)
        w |= WARN_COOLANT_HOT;
    if (!model_source_stale(s_model.t_eng2_ms, 1000) && s_model.oil_c > th_oil_c_max)
        w |= WARN_OIL_HOT;
    if (!model_source_stale(s_model.t_fuel_ms, 2000) && s_model.batt_v < th_batt_v_min)
        w |= WARN_LOW_VOLTAGE;
    if (!model_source_stale(s_model.t_fuel_ms, 2000) && s_model.fuel_pct < th_fuel_pct_min)
        w |= WARN_LOW_FUEL;
    s_model.warn_flags = w;
}
