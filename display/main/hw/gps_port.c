#include "hw.h"
#include "board.h"
#include "logger.h"

#include <sys/time.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "gps";
#define GPS_UART UART_NUM_1
#define SILENT_MS 5000u

static void send_config(int index)
{
    uint8_t f[160];
    const size_t n = gps_config(index, f, sizeof f);
    if (n)
        uart_write_bytes(GPS_UART, f, n);
}

/* The module may be at its default baud rate or already at ours (it keeps the
 * setting on its backup cell), so the baud message goes out at both. */
static void configure(void)
{
    int i;
    uart_set_baudrate(GPS_UART, GPS_BAUD_DEFAULT);
    send_config(0);
    uart_wait_tx_done(GPS_UART, pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(100));
    uart_set_baudrate(GPS_UART, GPS_BAUD);
    send_config(0);
    uart_wait_tx_done(GPS_UART, pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(100));
    uart_flush_input(GPS_UART);
    for (i = 1; i < 4; i++)
    {
        send_config(i);
        uart_wait_tx_done(GPS_UART, pdMS_TO_TICKS(100));
        vTaskDelay(pdMS_TO_TICKS(i == 2 ? 600 : 100));
    }
}

static void set_clock(const gps_time_t *t)
{
    struct timeval tv = {.tv_sec = (time_t)gps_unix(t), .tv_usec = 0};
    settimeofday(&tv, NULL);
}

static void gps_task(void *arg)
{
    static uint8_t buf[512];
    uint32_t t_clock = 0, t_last = now_ms();
    bool clock_set = false;

    if (PIN_GPS_RST != GPIO_NUM_NC)
    {
        gpio_set_level(PIN_GPS_RST, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_set_level(PIN_GPS_RST, 1);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    configure();
    for (;;)
    {
        const int n = uart_read_bytes(GPS_UART, buf, sizeof buf, pdMS_TO_TICKS(20));
        if (n > 0)
        {
            gps_time_t utc;
            bool ok;
            logger_ubx(buf, (size_t)n);
            app_lock();
            gps_feed(&g_app.gps, buf, (size_t)n, now_ms());
            if (g_app.gps.have_pvt)
                t_last = g_app.gps.t_pvt;
            ok = g_app.gps.time_valid;
            utc = g_app.gps.utc;
            app_unlock();
            if (ok && (!clock_set || now_ms() - t_clock > 3600000u))
            {
                set_clock(&utc);
                clock_set = true;
                t_clock = now_ms();
            }
        }
        if (now_ms() - t_last > SILENT_MS) /* unplugged, or reset to its defaults */
        {
            ESP_LOGW(TAG, "no data, configuring again");
            configure();
            t_last = now_ms();
        }
    }
}

void gps_start(void)
{
    const uart_config_t c = {
        .baud_rate = GPS_BAUD_DEFAULT,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (PIN_GPS_TX == GPIO_NUM_NC || PIN_GPS_RX == GPIO_NUM_NC)
    {
        ESP_LOGW(TAG, "GPS pins not set");
        return;
    }
    if (PIN_GPS_RST != GPIO_NUM_NC)
    {
        gpio_set_level(PIN_GPS_RST, 1);
        gpio_set_direction(PIN_GPS_RST, GPIO_MODE_OUTPUT_OD);
    }
    ESP_ERROR_CHECK_WITHOUT_ABORT(uart_driver_install(GPS_UART, 4096, 1024, 0, NULL, 0));
    ESP_ERROR_CHECK_WITHOUT_ABORT(uart_param_config(GPS_UART, &c));
    ESP_ERROR_CHECK_WITHOUT_ABORT(uart_set_pin(GPS_UART, PIN_GPS_TX, PIN_GPS_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    xTaskCreatePinnedToCore(gps_task, "gps", 4096, NULL, 8, NULL, 0);
}
