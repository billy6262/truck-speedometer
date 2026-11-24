/*
 * app.h  —  the speedometer's logic: speed source, engine state, meters,
 * warnings, alarm, lighting, notifications, calibration, channels and widgets.
 * ----------------------------------------------------------------------------
 * Portable C. One app_t, stepped every 10 ms under the app lock; the UI and the
 * logger read it under the same lock. Hardware goes in through inputs_t and out
 * through outputs_t and app_hal_t.
 * ----------------------------------------------------------------------------
 */
#ifndef APP_H
#define APP_H

#include "devices.h"
#include "gps.h"
#include "settings.h"

#define APP_STEP_MS 10u
#define NOTE_MAX 32u
#define NOTE_TEXT 80u

/* ---------------------------- hardware ---------------------------------- */
typedef struct
{
    bool ign, acc, high_beam; /* debounced by the app */
    bool lux_ok;
    float lux;
    float batt_v; /* NAN if not measured */
    bool power_low;
    bool sd_ok;
    bool logging;
    uint64_t sd_free;
} inputs_t;

typedef struct
{
    uint8_t brightness; /* % */
    bool night;
    bool headlights;
    uint16_t tone_hz; /* 0 = silent */
    uint8_t volume;
    bool shutdown; /* save, close, then drop PWR_HOLD */
} outputs_t;

/* Same storage calls as dev_hal_t; keys don't overlap. */
typedef struct
{
    dev_hal_t dev; /* ctx, send, save, load, erase (event is filled in) */
    void (*log)(void *ctx, const char *text); /* event log; may be NULL */
} app_hal_t;

/* ---------------------------- local channels ---------------------------- */
typedef enum
{
    LC_GPS_SPEED = 0,
    LC_WHEEL_SPEED,
    LC_SPEED,
    LC_SOURCE,
    LC_SATS,
    LC_FIX,
    LC_LAT,
    LC_LON,
    LC_ALT,
    LC_HEADING,
    LC_PDOP,
    LC_HIGH_BEAM,
    LC_LUX,
    LC_TRIP_A,
    LC_TRIP_B,
    LC_TRIP_OIL,
    LC_TRIP_NOW,
    LC_TOTAL,
    LC_RUN_NOW,
    LC_RUN_TOTAL,
    LC_OIL_LEFT_DIST,
    LC_OIL_LEFT_TIME,
    LC_BATT_IN,
    LC_ACC,
    LC_IGN,
    LC_COUNT
} local_ch_t;

typedef struct
{
    char name[BUS_CH_NAME_LEN + 1];
    uint8_t unit_type, style;
    char unit[BUS_UNIT_LABEL_LEN + 1];
    float min, max;
} chan_info_t;

/* ---------------------------- state ------------------------------------- */
typedef struct
{
    speed_src_id_t active;
    bool valid;
    float mph; /* active source, unsmoothed; GPS below 1 mph reads 0 */
    float shown;
    bool gps_ok, wheel_ok;
    float gps_mph, wheel_mph;
    bool had_primary;
    bool back_timing;
    uint32_t t_back;
} speed_t;

typedef struct
{
    bool running;
    bool rpm_ok;
    float rpm;
    bool edge_timing;
    uint32_t t_edge;
} engine_t;

/* Stored. Meters and milliseconds, so nothing rounds away. */
typedef struct
{
    double total_m, trip_a_m, trip_b_m, oil_m;
    uint64_t run_ms, oil_run_ms;
    uint8_t total_set; /* odometer has been matched once */
} meters_store_t;

typedef struct
{
    meters_store_t s;
    double trip_m; /* this power-up */
    uint64_t trip_run_ms;
    double saved_total_m;
    uint32_t t_saved;
    bool dirty;
} meters_t;

typedef enum
{
    WS_OFF = 0,
    WS_LIT,
    WS_DISMISSED,
    WS_ACKED
} warn_state_t;

typedef enum
{
    COND_UNKNOWN = 0,
    COND_FALSE,
    COND_TRUE
} cond_t;

typedef struct
{
    cond_t cond;     /* debounced */
    cond_t raw;
    uint32_t t_raw;
    bool dismissed;  /* this power-up */
    bool acked;      /* stored, until the condition clears */
    warn_state_t state;
    float value;
    bool muted;
    uint32_t t_alarm; /* alarm started */
    bool alarm_on;
    uint32_t t_quiet;
} warn_t;

typedef struct
{
    warn_t w[W_COUNT];
    uint8_t stored_acks;
    bool inhibit;
    bool inhibit_done; /* for this engine run */
    uint32_t t_inhibit;
} warnings_t;

typedef struct
{
    bool known, night;
    bool timing;
    uint32_t t_cross;
    bool fault;
    float lux; /* smoothed */
    bool have_lux;
    float level; /* faded brightness */
    bool have_level;
    bool headlights;
} lighting_t;

typedef struct
{
    uint32_t t;
    bool utc_valid;
    gps_time_t utc;
    char text[NOTE_TEXT];
} note_t;

typedef struct
{
    note_t n[NOTE_MAX]; /* newest at (head - 1) */
    uint8_t head, count;
    uint8_t unread;
    uint32_t t_banner;
    bool banner;
} notes_t;

/* GPS auto-calibration of NODE A */
typedef enum
{
    CAL_IDLE = 0,
    CAL_WAITING, /* not steady, or no GPS */
    CAL_MEASURING,
    CAL_READY
} cal_state_t;

typedef struct
{
    cal_state_t state;
    uint32_t t_start;
    float ref_mph;
    double sum_hz, sum_mph;
    uint32_t n;
    int32_t k_milli; /* result */
} cal_t;

typedef struct
{
    const app_hal_t *hal;
    dev_hal_t dev_hal;
    uint32_t now, t_boot;
    settings_t set;
    devices_t dev;
    gps_t gps;
    inputs_t in; /* debounced */
    outputs_t out;
    struct
    {
        bool raw, val, init;
        uint32_t t;
    } db[3]; /* IGN, ACC, high beam */
    speed_t speed;
    engine_t engine;
    meters_t meters;
    warnings_t warn;
    lighting_t light;
    notes_t notes;
    cal_t cal;
    bool acc_timing;
    uint32_t t_acc_off;
    bool saved_low;
    bool save_settings;
    uint32_t t_settings;
} app_t;

void app_init(app_t *a, const app_hal_t *hal, uint32_t now);
void app_step(app_t *a, const inputs_t *in, uint32_t now);
/* Save meters and settings now (shutdown, power loss). */
void app_save(app_t *a);
/* Call after changing a->set: checks it and saves within a second. */
void app_settings_changed(app_t *a);

/* Channels. Values are in base units; app_convert gives the user's. */
ch_result_t app_read(app_t *a, const chan_ref_t *r, float *out);
/* False = no such channel, or it was renamed: show "?". */
bool app_info(app_t *a, const chan_ref_t *r, chan_info_t *out);
/* Convert for display; label may be changed to match. */
float app_convert(const settings_t *s, uint8_t unit_type, float v, char *label, size_t cap);
/* Widget text and effective settings (defaults + overrides). */
bool app_widget(app_t *a, int slot, chan_info_t *info, float *value, char *text, size_t cap);
void app_widget_restore(app_t *a, int slot); /* device defaults */
/* Every channel of every device plus the local ones; NULL-terminated walk. */
bool app_next_channel(app_t *a, chan_ref_t *r); /* start with node = 0xFF */

/* Meters */
void app_reset_trip(app_t *a, local_ch_t which); /* LC_TRIP_A / _B / _OIL */
bool app_set_odometer(app_t *a, double miles);   /* once */
bool app_oil_due(const app_t *a);

/* Warnings */
void app_dismiss(app_t *a, warn_id_t id);
void app_acknowledge(app_t *a, warn_id_t id);
void app_mute(app_t *a);
const char *app_warn_label(warn_id_t id);
void app_warn_text(app_t *a, warn_id_t id, char *out, size_t cap);

/* Notifications */
void app_note(app_t *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
const note_t *app_note_at(const app_t *a, int newest_first);
void app_notes_read(app_t *a);
void app_notes_clear(app_t *a);

/* Calibration */
void app_cal_start(app_t *a);
void app_cal_stop(app_t *a);
bool app_cal_apply(app_t *a); /* CAL_READY → CFG_SET */

#endif /* APP_H */
