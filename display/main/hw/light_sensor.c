/*
 * VEML7700 ambient light sensor on its own I2C port.
 */
#include "hw.h"
#include "board.h"
#include "veml7700.h"

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "light";
static i2c_master_dev_handle_t s_dev;
static volatile float s_lux;
static volatile uint32_t s_t;
static volatile bool s_have;

static bool wr(uint8_t reg, uint16_t v)
{
    const uint8_t b[3] = {reg, (uint8_t)v, (uint8_t)(v >> 8)};
    return i2c_master_transmit(s_dev, b, sizeof b, 50) == ESP_OK;
}

static bool rd(uint8_t reg, uint16_t *v)
{
    uint8_t b[2];
    if (i2c_master_transmit_receive(s_dev, &reg, 1, b, 2, 50) != ESP_OK)
        return false;
    *v = (uint16_t)(b[0] | b[1] << 8);
    return true;
}

static void light_task(void *arg)
{
    int range = VEML_START_RANGE;
    bool configured = false;
    for (;;)
    {
        uint16_t counts;
        int next;
        if (!configured)
        {
            configured = wr(VEML_REG_CONF, veml_conf(range));
            vTaskDelay(pdMS_TO_TICKS(configured ? veml_settle_ms(range) : 500));
            continue;
        }
        if (!rd(VEML_REG_ALS, &counts))
        {
            configured = false; /* set it up again once it answers */
            continue;
        }
        next = veml_next_range(range, counts);
        if (next == range || counts != 0xFFFF) /* a saturated reading says nothing but "brighter" */
        {
            s_lux = veml_lux(range, counts);
            s_t = now_ms();
            s_have = true;
        }
        if (next != range)
        {
            range = next;
            configured = false;
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void light_start(void)
{
    const i2c_master_bus_config_t b = {
        .i2c_port = -1, /* any free port; the BSP has its own */
        .sda_io_num = PIN_LIGHT_SDA,
        .scl_io_num = PIN_LIGHT_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = false, /* 4.7 k fitted at this end */
    };
    const i2c_device_config_t d = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = VEML_ADDR,
        .scl_speed_hz = 100000, /* 1 m of cable */
    };
    i2c_master_bus_handle_t bus;
    if (PIN_LIGHT_SDA == GPIO_NUM_NC || PIN_LIGHT_SCL == GPIO_NUM_NC)
        return;
    if (i2c_new_master_bus(&b, &bus) != ESP_OK || i2c_master_bus_add_device(bus, &d, &s_dev) != ESP_OK)
    {
        ESP_LOGE(TAG, "I2C failed");
        return;
    }
    xTaskCreate(light_task, "light", 3072, NULL, 4, NULL);
}

bool light_read(float *lux)
{
    *lux = s_lux;
    return s_have && now_ms() - s_t < 3000u;
}
