#include "settings.h"

static void ref(chan_ref_t *r, uint8_t node, uint8_t ch, const char *name)
{
    memset(r, 0, sizeof *r);
    r->node = node;
    r->ch = ch;
    strncpy(r->name, name, sizeof r->name - 1u);
}

static void warn(settings_t *s, warn_id_t id, uint8_t node, uint8_t ch, const char *name, float thr, uint8_t alarm)
{
    warn_cfg_t *w = &s->warn[id];
    w->enabled = 1;
    ref(&w->src, node, ch, name);
    w->threshold = thr;
    w->alarm = alarm;
    w->pattern = alarm ? ALARM_PULSING : ALARM_SINGLE;
    w->duration_s = alarm ? ALARM_UNTIL_DISMISSED : ALARM_ONCE;
}

void settings_defaults(settings_t *s)
{
    memset(s, 0, sizeof *s);
    s->primary = SRC_GPS;
    s->fallback = 1;
    s->min_sats = 6;
    s->max_sacc_mph = 1.0f;
    s->fahrenheit = 1;
    s->psi = 1;
    s->tz_min = -300;
    s->dst_us = 1;

    s->night_mode = NIGHT_AUTO;
    s->lux_night = 40.0f;
    s->lux_day = 150.0f;
    s->night_delay_s = 5;
    s->day_delay_s = 30;
    s->day_min = 60;
    s->day_max = 100;
    s->night_min = 8;
    s->night_max = 25;

    warn(s, W_OILP, BUS_NODE_ENGINE, 2, "Oil Press", 70.0f, 1); /* kPa, ~10 psi */
    warn(s, W_COOLANT, BUS_NODE_ENGINE, 1, "Coolant", 110.0f, 1);
    warn(s, W_OILT, BUS_NODE_ENGINE, 3, "Oil Temp", 135.0f, 1);
    warn(s, W_BATT, BUS_NODE_FUEL, 1, "Battery", 12.0f, 0);
    warn(s, W_FUEL, BUS_NODE_FUEL, 0, "Fuel", 10.0f, 0);
    warn(s, W_OILCHG, 0, 0, "", 0.0f, 0);
    warn(s, W_CAN, 0, 0, "", 0.0f, 0);
    s->inhibit_on = 1;
    s->inhibit_s = 10;
    s->inhibit_early = 1;
    s->volume = 70;

    s->oil_by_distance = 1;
    s->oil_miles = 5000;
    s->oil_hours = 150;

    ref(&s->widget[0].src, BUS_NODE_ENGINE, 1, "Coolant");
    ref(&s->widget[1].src, BUS_NODE_ENGINE, 2, "Oil Press");
    ref(&s->widget[2].src, 0, 13, "Trip A"); /* LC_TRIP_A */

    s->tach.show = 1;
    ref(&s->tach.src, BUS_NODE_ENGINE, 0, "RPM");
    s->tach.max = 6000.0f;
    s->tach.start_deg = 150;
    s->tach.sweep_deg = 240;
    s->tach.caution = 5000.0f;
    s->tach.redline = 5500.0f;
    s->tach.shift = 5500.0f;
    s->tach.tick_major = 1000.0f;
    s->tach.tick_minor = 500.0f;
    s->tach.label_div = 1000.0f;
    s->tach.thickness = 24;
    s->tach.smoothing = 1;

    s->log_raw = s->log_ubx = s->log_bin = s->log_csv = s->log_gpx = 1;
    s->bin_hz = 100;
    s->csv_hz = 10;
    s->rotate_mb = 256;

    s->grace_s = 8;
    s->acc_off_s = 5;
    s->idle_s = 30;
}

/* Out of range (or NaN) → default. */
#define RANGE(field, lo, hi)                         \
    do                                               \
    {                                                \
        if (!(s->field >= (lo) && s->field <= (hi))) \
            s->field = d.field;                      \
    } while (0)

void settings_sanitize(settings_t *s)
{
    settings_t d;
    int i;
    settings_defaults(&d);
    RANGE(primary, 0, 1);
    RANGE(fallback, 0, 1);
    RANGE(min_sats, 4, 20);
    RANGE(max_sacc_mph, 0.1f, 10.0f);
    RANGE(tz_min, -720, 840);
    RANGE(night_mode, 0, 2);
    RANGE(lux_night, 0.1f, 5000.0f);
    RANGE(lux_day, 0.1f, 20000.0f);
    if (s->lux_day <= s->lux_night) /* the gap is what stops flicker */
    {
        s->lux_night = d.lux_night;
        s->lux_day = d.lux_day;
    }
    RANGE(night_delay_s, 0, 60);
    RANGE(day_delay_s, 0, 120);
    RANGE(day_max, 10, 100);
    RANGE(day_min, 5, s->day_max);
    RANGE(night_max, 2, 100);
    RANGE(night_min, 1, s->night_max);
    if (s->day_min > s->day_max)
        s->day_min = s->day_max;
    if (s->night_min > s->night_max)
        s->night_min = s->night_max;
    for (i = 0; i < W_COUNT; i++)
    {
        RANGE(warn[i].threshold, -1.0e6f, 1.0e6f);
        RANGE(warn[i].pattern, 0, ALARM_PATTERNS - 1);
        RANGE(warn[i].repeat_min, 0, 120);
        s->warn[i].src.name[BUS_CH_NAME_LEN] = '\0';
    }
    RANGE(inhibit_s, 0, 30);
    RANGE(volume, 0, 100);
    RANGE(oil_miles, 100, 100000);
    RANGE(oil_hours, 1, 5000);
    for (i = 0; i < 3; i++)
    {
        s->widget[i].src.name[BUS_CH_NAME_LEN] = '\0';
        s->widget[i].name[BUS_CH_NAME_LEN] = '\0';
        s->widget[i].unit[BUS_UNIT_LABEL_LEN] = '\0';
        RANGE(widget[i].style, 0, BUS_STYLE_SYMBOL);
    }
    s->tach.src.name[BUS_CH_NAME_LEN] = '\0';
    if (!(s->tach.max > s->tach.min))
    {
        s->tach.min = d.tach.min;
        s->tach.max = d.tach.max;
    }
    RANGE(tach.start_deg, 0, 359);
    RANGE(tach.sweep_deg, 30, 360);
    RANGE(tach.tick_major, 1.0f, 1.0e6f);
    RANGE(tach.tick_minor, 1.0f, 1.0e6f);
    RANGE(tach.label_div, 0.001f, 1.0e6f);
    RANGE(tach.thickness, 4, 80);
    RANGE(tach.smoothing, 0, 2);
    RANGE(bin_hz, 1, 100);
    RANGE(csv_hz, 1, 50);
    RANGE(rotate_mb, 16, 2048);
    RANGE(grace_s, 2, 60);
    RANGE(acc_off_s, 2, 60);
    RANGE(idle_s, 5, 600);
}

size_t settings_pack(const settings_t *s, uint8_t *buf, size_t cap)
{
    const uint16_t size = (uint16_t)sizeof *s;
    if (cap < 4u + sizeof *s)
        return 0;
    buf[0] = SETTINGS_VERSION;
    buf[1] = 0;
    memcpy(buf + 2, &size, 2);
    memcpy(buf + 4, s, sizeof *s);
    return 4u + sizeof *s;
}

bool settings_unpack(settings_t *s, const uint8_t *buf, size_t len)
{
    uint16_t size = 0;
    if (len >= 4u)
        memcpy(&size, buf + 2, 2);
    if (len != 4u + sizeof *s || buf[0] != SETTINGS_VERSION || size != sizeof *s)
    {
        settings_defaults(s);
        return false;
    }
    memcpy(s, buf + 4, sizeof *s);
    settings_sanitize(s);
    return true;
}
