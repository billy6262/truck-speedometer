#include "hw.h"
#include "board.h"
#include "logger.h"

#include "driver/twai.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "can";

static bool s_installed;
static volatile uint32_t s_rx_count;
static uint32_t s_rx_last, s_rx_t, s_rx_rate;
static uint32_t s_wait = BUS_T_BUSOFF_MIN_MS, s_t_off, s_t_run, s_n_off;
static bool s_off;

bool can_send(void *ctx, uint16_t id, const uint8_t *data, uint8_t len)
{
    twai_message_t m = {0};
    if (!s_installed)
        return false;
    m.identifier = id;
    m.data_length_code = len;
    memcpy(m.data, data, len);
    if (twai_transmit(&m, 0) != ESP_OK)
        return false;
    logger_can((uint64_t)esp_timer_get_time(), id | LOG_CAN_TX, len, m.data);
    return true;
}

static void rx_task(void *arg)
{
    twai_message_t m;
    for (;;)
    {
        if (twai_receive(&m, pdMS_TO_TICKS(1000)) != ESP_OK)
        {
            vTaskDelay(1); /* not running: recovery is can_poll's job */
            continue;
        }
        s_rx_count++;
        logger_can((uint64_t)esp_timer_get_time(),
                   m.identifier | (m.extd ? LOG_CAN_EXT : 0u) | (m.rtr ? LOG_CAN_RTR : 0u),
                   m.data_length_code, m.data);
        app_lock();
        dev_rx(&g_app.dev, m.identifier, m.extd, m.rtr, m.data, m.data_length_code > 8 ? 8 : m.data_length_code, now_ms());
        app_unlock();
    }
}

void can_start(void)
{
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(PIN_CAN_TX, PIN_CAN_RX, TWAI_MODE_NORMAL);
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    if (PIN_CAN_TX == GPIO_NUM_NC || PIN_CAN_RX == GPIO_NUM_NC)
    {
        ESP_LOGW(TAG, "CAN pins not set");
        return;
    }
    g.tx_queue_len = BUS_TX_QUEUE_LEN;
    g.rx_queue_len = BUS_RX_QUEUE_LEN_SPEEDO;
    if (twai_driver_install(&g, &t, &f) != ESP_OK || twai_start() != ESP_OK)
    {
        ESP_LOGE(TAG, "CAN start failed");
        return;
    }
    s_installed = true;
    xTaskCreatePinnedToCore(rx_task, "can_rx", 4096, NULL, 12, NULL, 0);
    ESP_LOGI(TAG, "CAN running, 500 kbit/s");
}

void can_poll(void)
{
    twai_status_info_t st;
    const uint32_t now = now_ms();
    if (!s_installed || twai_get_status_info(&st) != ESP_OK)
    {
        dev_set_bus_bad(&g_app.dev, true);
        return;
    }
    /* Error-passive with nobody to acknowledge counts too; devices.c ignores it
     * when no device is known. */
    dev_set_bus_bad(&g_app.dev, st.state != TWAI_STATE_RUNNING || st.tx_error_counter >= 128 || st.rx_error_counter >= 128);
    switch (st.state)
    {
    case TWAI_STATE_BUS_OFF:
        if (!s_off)
        {
            s_off = true;
            s_t_off = now;
            s_n_off++;
        }
        else if (now - s_t_off >= s_wait)
            twai_initiate_recovery();
        break;
    case TWAI_STATE_STOPPED:
        if (twai_start() == ESP_OK)
        {
            s_off = false;
            s_t_run = now;
            s_wait = s_wait * 2 > BUS_T_BUSOFF_MAX_MS ? BUS_T_BUSOFF_MAX_MS : s_wait * 2;
        }
        break;
    case TWAI_STATE_RUNNING:
        if (now - s_t_run > 5000)
            s_wait = BUS_T_BUSOFF_MIN_MS;
        break;
    default:
        break;
    }
    if (now - s_rx_t >= 1000)
    {
        s_rx_rate = s_rx_count - s_rx_last;
        s_rx_last = s_rx_count;
        s_rx_t = now;
    }
}

void can_stats(can_stats_t *o)
{
    twai_status_info_t st;
    memset(o, 0, sizeof *o);
    o->rx_per_s = s_rx_rate;
    o->bus_off = s_n_off;
    if (s_installed && twai_get_status_info(&st) == ESP_OK)
    {
        o->running = st.state == TWAI_STATE_RUNNING;
        o->tx_err = st.tx_error_counter;
        o->rx_err = st.rx_error_counter;
        o->rx_missed = st.rx_missed_count;
    }
}
