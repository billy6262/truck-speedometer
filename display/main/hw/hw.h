/*
 * hw.h  —  everything that touches hardware, except the display and audio.
 */
#pragma once
#include "app.h"

/* The one app_t and its lock (recursive). */
extern app_t g_app;
void app_lock(void);
void app_unlock(void);
uint32_t now_ms(void);

/* storage.c: NVS. Meters live in their own partition. */
void storage_init(void);
bool storage_save(void *ctx, const char *key, const void *buf, size_t len);
size_t storage_load(void *ctx, const char *key, void *buf, size_t cap);
void storage_erase(void *ctx, const char *key);

/* can_bus.c */
void can_start(void);
bool can_send(void *ctx, uint16_t id, const uint8_t *data, uint8_t len);
void can_poll(void); /* bus-off recovery; call every 10 ms, with the lock */

typedef struct
{
    uint32_t rx_per_s, bus_off, tx_err, rx_err, rx_missed;
    bool running;
} can_stats_t;
void can_stats(can_stats_t *out);

/* gps_port.c */
void gps_start(void);

/* inputs.c: power, high beam, battery, outputs */
void io_init(void);
void io_read(inputs_t *in);
void io_headlights(bool on);
void io_power_hold(bool on);

/* light_sensor.c */
void light_start(void);
bool light_read(float *lux); /* latest; false = not answering */
