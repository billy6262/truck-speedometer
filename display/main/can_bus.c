#include "can_bus.h"
#include "model.h"
#include "logger.h"
#include "bus.h"

#include "driver/twai.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"
#include <string.h>
#include <time.h>

static const char *TAG = "can";

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void apply_frame(const twai_message_t *m)
{
    telemetry_t *t = model_get();
    model_lock();
    switch (m->identifier)
    {
    case CAN_ID_SPEED:
    {
        can_speed_t s;
        memcpy(&s, m->data, sizeof(s));
        t->wheel_mph = s.wheel_mph_x10 / 10.0f;
        t->gps_mph = s.gps_mph_x10 / 10.0f;
        t->gps_fix = (s.flags & FLAG_GPS_FIX) != 0;
        t->t_speed_ms = now_ms();
        break;
    }
    case CAN_ID_TIME:
    {
        can_time_t tm;
        memcpy(&tm, m->data, sizeof(tm));
        t->utc.tm_year = tm.year_2000 + 100; /* years since 1900 */
        t->utc.tm_mon = tm.month - 1;
        t->utc.tm_mday = tm.day;
        t->utc.tm_hour = tm.hour;
        t->utc.tm_min = tm.minute;
        t->utc.tm_sec = tm.second;
        t->time_valid = (tm.flags & FLAG_GPS_FIX) != 0;
        break;
    }
    case CAN_ID_ENGINE1:
    {
        can_engine1_t e;
        memcpy(&e, m->data, sizeof(e));
        t->rpm = e.rpm;
        t->coolant_c = e.coolant_c_x10 / 10.0f;
        t->t_eng1_ms = now_ms();
        break;
    }
    case CAN_ID_ENGINE2:
    {
        can_engine2_t e;
        memcpy(&e, m->data, sizeof(e));
        t->oil_kpa = e.oil_kpa;
        t->oil_c = e.oil_c_x10 / 10.0f;
        t->t_eng2_ms = now_ms();
        break;
    }
    case CAN_ID_FUELAUX:
    {
        can_fuelaux_t f;
        memcpy(&f, m->data, sizeof(f));
        t->fuel_pct = f.fuel_pct;
        t->batt_v = f.batt_mv / 1000.0f;
        t->t_fuel_ms = now_ms();
        break;
    }
    case CAN_ID_MOTOR_STATUS:
    {
        can_motor_t mo;
        memcpy(&mo, m->data, sizeof(mo));
        t->motor_target_rpm = mo.target_rpm;
        t->motor_actual_rpm = mo.actual_rpm;
        t->motor_state = mo.state;
        t->t_motor_ms = now_ms();
        break;
    }
    default:
        break; /* 0x501 acks handled by the calibration UI poll */
    }
    model_update_warnings();
    model_unlock();
}

static void can_rx_task(void *arg)
{
    (void)arg;
    twai_message_t m;
    raw_frame_t raw;
    for (;;)
    {
        if (twai_receive(&m, portMAX_DELAY) != ESP_OK)
            continue;

        /* feed the raw logger sink */
        raw.ts_us = esp_timer_get_time();
        raw.id = m.identifier;
        raw.dlc = m.data_length_code;
        memcpy(raw.data, m.data, 8);
        logger_submit_raw(&raw);

        apply_frame(&m);
    }
}

void can_bus_start(void)
{
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
        DISPLAY_CAN_TX_GPIO, DISPLAY_CAN_RX_GPIO, TWAI_MODE_NORMAL);
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    ESP_ERROR_CHECK(twai_driver_install(&g, &t, &f));
    ESP_ERROR_CHECK(twai_start());
    xTaskCreate(can_rx_task, "can_rx", 4096, NULL, 6, NULL);
    ESP_LOGI(TAG, "CAN started @ 500k");
}

void can_send_config(uint8_t node_id, uint8_t param_id, int32_t value)
{
    can_config_cmd_t c = {0};
    c.node_id = node_id;
    c.param_id = param_id;
    c.value = value;
    twai_message_t m = {0};
    m.identifier = CAN_ID_CONFIG_CMD;
    m.data_length_code = sizeof(c);
    memcpy(m.data, &c, sizeof(c));
    twai_transmit(&m, pdMS_TO_TICKS(10));
}
