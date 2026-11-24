/*
 * settings.h  —  every user setting, with defaults and range checks.
 * Stored as one blob; a different version or size falls back to defaults.
 */
#ifndef SETTINGS_H
#define SETTINGS_H

#include "bus.h"

#define SETTINGS_VERSION 1u

/* A channel: node 0 = local (local_ch_t in app.h), else (node, channel_id). */
typedef struct
{
    uint8_t node;
    uint8_t ch;
    char name[BUS_CH_NAME_LEN + 1]; /* as bound; a mismatch shows "?" */
} chan_ref_t;

typedef enum
{
    SRC_GPS = 0,
    SRC_WHEEL = 1,
    SRC_NONE = 2
} speed_src_id_t;

typedef enum
{
    NIGHT_AUTO = 0,
    NIGHT_DAY,
    NIGHT_NIGHT
} night_mode_t;

typedef enum
{
    W_OILP = 0,
    W_COOLANT,
    W_OILT,
    W_BATT,
    W_FUEL,
    W_OILCHG,
    W_CAN,
    W_COUNT
} warn_id_t;

typedef enum
{
    ALARM_SINGLE = 0,
    ALARM_DOUBLE,
    ALARM_TRIPLE,
    ALARM_CONTINUOUS,
    ALARM_PULSING,
    ALARM_SWEEP,
    ALARM_PATTERNS
} alarm_pattern_t;

#define ALARM_ONCE 0u
#define ALARM_UNTIL_DISMISSED 0xFFFFu

typedef struct
{
    uint8_t enabled;
    chan_ref_t src;  /* unused for OIL CHANGE and CAN */
    float threshold; /* base units */
    uint8_t alarm;
    uint8_t pattern;
    uint16_t duration_s; /* ALARM_ONCE, seconds, or ALARM_UNTIL_DISMISSED */
    uint16_t repeat_min; /* 0 = none */
} warn_cfg_t;

#define WIDGET_OVR_STYLE 0x01u
#define WIDGET_OVR_NAME 0x02u
#define WIDGET_OVR_RANGE 0x04u
#define WIDGET_OVR_UNIT 0x08u

typedef struct
{
    chan_ref_t src;
    uint8_t overrides; /* WIDGET_OVR_*: fields the user changed */
    uint8_t style;
    char name[BUS_CH_NAME_LEN + 1];
    float min, max;
    char unit[BUS_UNIT_LABEL_LEN + 1];
} widget_cfg_t;

typedef struct
{
    uint8_t show;
    chan_ref_t src;
    float min, max;
    uint16_t start_deg, sweep_deg;
    float caution, redline, shift;
    uint8_t shift_effect; /* 0 off, 1 flash, 2 color change */
    float tick_major, tick_minor, label_div;
    uint8_t thickness;
    uint8_t smoothing; /* 0 none, 1 light, 2 heavy */
    uint8_t peak_hold_s;
} tach_cfg_t;

typedef struct
{
    /* speed */
    uint8_t primary;  /* SRC_GPS / SRC_WHEEL */
    uint8_t fallback; /* 1 = the other source, 0 = none */
    uint8_t min_sats;
    float max_sacc_mph;
    /* units and clock */
    uint8_t km, fahrenheit, psi, clock24;
    int16_t tz_min; /* standard-time offset from UTC */
    uint8_t dst_us; /* US daylight saving rule */
    /* lighting (§8.6) */
    uint8_t style_day, style_night;
    uint8_t night_mode;
    float lux_night, lux_day;
    uint16_t night_delay_s, day_delay_s;
    uint8_t day_min, day_max, night_min, night_max; /* brightness % */
    uint8_t follow_light;
    uint8_t auto_lights;
    /* warnings */
    warn_cfg_t warn[W_COUNT];
    uint8_t inhibit_on, inhibit_s, inhibit_early;
    uint8_t volume; /* % */
    /* oil change */
    uint8_t oil_by_distance, oil_by_time;
    uint32_t oil_miles, oil_hours;
    /* dash */
    widget_cfg_t widget[3];
    tach_cfg_t tach;
    /* logging */
    uint8_t log_raw, log_ubx, log_bin, log_csv, log_gpx;
    uint16_t bin_hz, csv_hz, rotate_mb;
    /* system */
    uint8_t grace_s, acc_off_s;
    uint16_t idle_s;
} settings_t;

void settings_defaults(settings_t *s);
/* Put anything out of range back to its default. */
void settings_sanitize(settings_t *s);

/* Blob layout: version, size, data. */
size_t settings_pack(const settings_t *s, uint8_t *buf, size_t cap);
/* False = not usable; *s is then the defaults. */
bool settings_unpack(settings_t *s, const uint8_t *buf, size_t len);

#endif /* SETTINGS_H */
