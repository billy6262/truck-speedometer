#include "hw.h"
#include "board.h"
#include "logger.h"

#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

static const char *TAG = "io";
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static adc_channel_t s_chan;
static bool s_batt_low;

static void in_pin(gpio_num_t p)
{
    if (p == GPIO_NUM_NC)
        return;
    gpio_set_direction(p, GPIO_MODE_INPUT);
    gpio_set_pull_mode(p, GPIO_FLOATING); /* the dividers pull down */
}

static void out_pin(gpio_num_t p)
{
    if (p == GPIO_NUM_NC)
        return;
    gpio_set_level(p, 0);
    gpio_set_direction(p, GPIO_MODE_OUTPUT);
}

static void init_adc(void)
{
    adc_unit_t unit;
    if (PIN_BATT == GPIO_NUM_NC || adc_oneshot_io_to_channel(PIN_BATT, &unit, &s_chan) != ESP_OK)
        return;
    const adc_oneshot_unit_init_cfg_t u = {.unit_id = unit};
    const adc_oneshot_chan_cfg_t c = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (adc_oneshot_new_unit(&u, &s_adc) != ESP_OK)
    {
        s_adc = NULL;
        ESP_LOGE(TAG, "battery ADC failed");
        return;
    }
    adc_oneshot_config_channel(s_adc, s_chan, &c);
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    const adc_cali_curve_fitting_config_t k = {.unit_id = unit, .chan = s_chan, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (adc_cali_create_scheme_curve_fitting(&k, &s_cali) != ESP_OK)
        s_cali = NULL;
#endif
}

void io_init(void)
{
    out_pin(PIN_PWR_HOLD);
    out_pin(PIN_HL_OUT); /* off until the light sensor has spoken */
    in_pin(PIN_HIGH_BEAM);
    in_pin(PIN_ACC);
    in_pin(PIN_IGN);
    init_adc();
}

/* A missing IGN or ACC pin reads as on, so a bench build runs. */
static bool level(gpio_num_t p, bool missing) { return p == GPIO_NUM_NC ? missing : gpio_get_level(p) != 0; }

void io_read(inputs_t *in)
{
    int raw, mv;
    memset(in, 0, sizeof *in);
    in->ign = level(PIN_IGN, true);
    in->acc = level(PIN_ACC, true);
    in->high_beam = level(PIN_HIGH_BEAM, false);
    in->batt_v = NAN;
    if (s_adc && adc_oneshot_read(s_adc, s_chan, &raw) == ESP_OK)
    {
        if (!s_cali || adc_cali_raw_to_voltage(s_cali, raw, &mv) != ESP_OK)
            mv = raw * 3300 / 4095;
        in->batt_v = (float)mv * 0.001f * BATT_DIVIDER;
        if (in->batt_v < BATT_LOW_V)
            s_batt_low = true;
        else if (in->batt_v > BATT_OK_V)
            s_batt_low = false;
    }
    in->power_low = s_batt_low;
    in->lux_ok = light_read(&in->lux);
    logger_status(&in->sd_ok, &in->logging, &in->sd_free);
}

void io_headlights(bool on)
{
    if (PIN_HL_OUT != GPIO_NUM_NC)
        gpio_set_level(PIN_HL_OUT, on);
}

void io_power_hold(bool on)
{
    if (PIN_PWR_HOLD != GPIO_NUM_NC)
        gpio_set_level(PIN_PWR_HOLD, on);
}
