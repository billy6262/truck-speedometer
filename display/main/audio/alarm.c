#include "alarm.h"

#include <math.h>
#include <stdint.h>

#include "bsp/esp32_p4_wifi6_touch_lcd_xc.h"
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "alarm";
#define RATE 16000
#define CHUNK 160 /* 10 ms */

static volatile uint16_t s_hz;
static volatile uint8_t s_volume;
static TaskHandle_t s_task;

static void alarm_task(void *arg)
{
    static int16_t pcm[CHUNK];
    esp_codec_dev_handle_t spk = bsp_audio_codec_speaker_init();
    esp_codec_dev_sample_info_t fs = {.sample_rate = RATE, .channel = 1, .bits_per_sample = 16};
    float phase = 0.0f, amp = 0.0f;
    int vol = -1;
    bool open = false;

    if (!spk)
    {
        ESP_LOGE(TAG, "no speaker");
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    for (;;)
    {
        const uint16_t hz = s_hz;
        int i;
        if (!hz && amp <= 0.0f)
        {
            if (open) /* amplifier off between alarms */
            {
                esp_codec_dev_close(spk);
                open = false;
            }
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        if (!open)
        {
            if (esp_codec_dev_open(spk, &fs) != ESP_CODEC_DEV_OK)
            {
                ESP_LOGE(TAG, "codec open failed");
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            open = true;
            vol = -1;
        }
        if (vol != s_volume)
        {
            vol = s_volume;
            esp_codec_dev_set_out_vol(spk, vol);
        }
        for (i = 0; i < CHUNK; i++)
        {
            amp += hz ? 0.005f : -0.005f; /* 12 ms ramps: no clicks */
            amp = amp < 0.0f ? 0.0f : amp > 1.0f ? 1.0f : amp;
            phase += 6.2831853f * (hz ? hz : 1000) / RATE;
            if (phase > 6.2831853f)
                phase -= 6.2831853f;
            pcm[i] = (int16_t)(sinf(phase) * amp * 24000.0f);
        }
        esp_codec_dev_write(spk, pcm, sizeof pcm);
    }
}

void alarm_start(void)
{
    xTaskCreate(alarm_task, "alarm", 4096, NULL, 7, &s_task);
}

void alarm_set(uint16_t hz, uint8_t volume)
{
    const bool wake = hz && !s_hz;
    s_volume = volume;
    s_hz = hz;
    if (wake && s_task)
        xTaskNotifyGive(s_task);
}
