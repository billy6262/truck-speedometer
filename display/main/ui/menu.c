/*
 * Menu: settings, devices, calibration, logs (§8.5).
 *
 * Numeric and on/off settings come from the table below. STUBS, marked TODO:
 * widget name/range/unit editing (needs a keyboard), engine sender curves,
 * network, the session list.
 */
#include "ui_int.h"

#include <stdio.h>

#include "logger.h"

typedef enum
{
    M_U8,
    M_U16,
    M_I16,
    M_U32,
    M_F32
} mtype_t;

typedef struct
{
    const char *label;
    mtype_t type;
    uint16_t off;
    float lo, hi, step;
    const char *const *names; /* for choices */
} item_t;

#define F(field) offsetof(settings_t, field)
static const char *const ON_OFF[] = {"off", "on"};
static const char *const SRC[] = {"GPS", "wheel"};
static const char *const NIGHT[] = {"auto", "day", "night"};
static const char *const SMOOTH[] = {"none", "light", "heavy"};
static const char *const SHIFT[] = {"off", "flash", "color"};
static const char *const STYLE[] = {"OEM Clean", "Motorsport", "Retro VFD", "Daylight", "Retro 60s"};
static const char *const PATTERN[] = {"single", "double", "triple", "continuous", "pulsing", "sweep"};

static const item_t DISPLAY[] = {
    {"Day style", M_U8, F(style_day), 0, 4, 1, STYLE},
    {"Night style", M_U8, F(style_night), 0, 4, 1, STYLE},
    {"Kilometers", M_U8, F(km), 0, 1, 1, ON_OFF},
    {"Fahrenheit", M_U8, F(fahrenheit), 0, 1, 1, ON_OFF},
    {"PSI", M_U8, F(psi), 0, 1, 1, ON_OFF},
    {"24 h clock", M_U8, F(clock24), 0, 1, 1, ON_OFF},
    {"Time zone (min)", M_I16, F(tz_min), -720, 840, 30, NULL},
    {"US daylight saving", M_U8, F(dst_us), 0, 1, 1, ON_OFF},
};
static const item_t LIGHTING[] = {
    {"Night mode", M_U8, F(night_mode), 0, 2, 1, NIGHT},
    {"Night below (lx)", M_F32, F(lux_night), 1, 5000, 5, NULL},
    {"Day above (lx)", M_F32, F(lux_day), 1, 20000, 10, NULL},
    {"To night (s)", M_U16, F(night_delay_s), 0, 60, 1, NULL},
    {"To day (s)", M_U16, F(day_delay_s), 0, 120, 5, NULL},
    {"Day brightness", M_U8, F(day_max), 10, 100, 5, NULL},
    {"Day minimum", M_U8, F(day_min), 5, 100, 5, NULL},
    {"Night brightness", M_U8, F(night_max), 2, 100, 1, NULL},
    {"Night minimum", M_U8, F(night_min), 1, 100, 1, NULL},
    {"Follow light level", M_U8, F(follow_light), 0, 1, 1, ON_OFF},
    {"Auto headlights", M_U8, F(auto_lights), 0, 1, 1, ON_OFF},
};
static const item_t SPEED[] = {
    {"Primary source", M_U8, F(primary), 0, 1, 1, SRC},
    {"Fallback", M_U8, F(fallback), 0, 1, 1, ON_OFF},
    {"Min satellites", M_U8, F(min_sats), 4, 20, 1, NULL},
    {"Max GPS error (mph)", M_F32, F(max_sacc_mph), 0.1f, 10, 0.1f, NULL},
};
static const item_t TACH[] = {
    {"Show", M_U8, F(tach.show), 0, 1, 1, ON_OFF},
    {"Max", M_F32, F(tach.max), 1000, 12000, 500, NULL},
    {"Caution from", M_F32, F(tach.caution), 0, 12000, 100, NULL},
    {"Redline from", M_F32, F(tach.redline), 0, 12000, 100, NULL},
    {"Shift light", M_U8, F(tach.shift_effect), 0, 2, 1, SHIFT},
    {"Shift at", M_F32, F(tach.shift), 0, 12000, 100, NULL},
    {"Start angle", M_U16, F(tach.start_deg), 0, 359, 5, NULL},
    {"Sweep", M_U16, F(tach.sweep_deg), 30, 360, 5, NULL},
    {"Major ticks", M_F32, F(tach.tick_major), 100, 5000, 100, NULL},
    {"Minor ticks", M_F32, F(tach.tick_minor), 50, 5000, 50, NULL},
    {"Thickness", M_U8, F(tach.thickness), 4, 80, 2, NULL},
    {"Smoothing", M_U8, F(tach.smoothing), 0, 2, 1, SMOOTH},
    {"Peak hold (s)", M_U8, F(tach.peak_hold_s), 0, 30, 1, NULL},
};
/* Thresholds are in base units (kPa, C). */
static const item_t WARNINGS[] = {
    {"Oil inhibit", M_U8, F(inhibit_on), 0, 1, 1, ON_OFF},
    {"Inhibit time (s)", M_U8, F(inhibit_s), 0, 30, 1, NULL},
    {"End early", M_U8, F(inhibit_early), 0, 1, 1, ON_OFF},
    {"Volume", M_U8, F(volume), 0, 100, 5, NULL},
    {"Oil press", M_U8, F(warn[W_OILP].enabled), 0, 1, 1, ON_OFF},
    {"  below (kPa)", M_F32, F(warn[W_OILP].threshold), 0, 700, 5, NULL},
    {"  alarm", M_U8, F(warn[W_OILP].alarm), 0, 1, 1, ON_OFF},
    {"  sound", M_U8, F(warn[W_OILP].pattern), 0, 5, 1, PATTERN},
    {"  repeat (min)", M_U16, F(warn[W_OILP].repeat_min), 0, 120, 1, NULL},
    {"Coolant", M_U8, F(warn[W_COOLANT].enabled), 0, 1, 1, ON_OFF},
    {"  above (C)", M_F32, F(warn[W_COOLANT].threshold), 0, 200, 1, NULL},
    {"  alarm", M_U8, F(warn[W_COOLANT].alarm), 0, 1, 1, ON_OFF},
    {"  sound", M_U8, F(warn[W_COOLANT].pattern), 0, 5, 1, PATTERN},
    {"  repeat (min)", M_U16, F(warn[W_COOLANT].repeat_min), 0, 120, 1, NULL},
    {"Oil temp", M_U8, F(warn[W_OILT].enabled), 0, 1, 1, ON_OFF},
    {"  above (C)", M_F32, F(warn[W_OILT].threshold), 0, 200, 1, NULL},
    {"  alarm", M_U8, F(warn[W_OILT].alarm), 0, 1, 1, ON_OFF},
    {"  sound", M_U8, F(warn[W_OILT].pattern), 0, 5, 1, PATTERN},
    {"  repeat (min)", M_U16, F(warn[W_OILT].repeat_min), 0, 120, 1, NULL},
    {"Battery", M_U8, F(warn[W_BATT].enabled), 0, 1, 1, ON_OFF},
    {"  below (V)", M_F32, F(warn[W_BATT].threshold), 8, 16, 0.1f, NULL},
    {"Fuel", M_U8, F(warn[W_FUEL].enabled), 0, 1, 1, ON_OFF},
    {"  below (%)", M_F32, F(warn[W_FUEL].threshold), 0, 100, 1, NULL},
    /* TODO(warnings): alarm duration, alarm test, rebinding the source channel */
};
static const item_t OIL[] = {
    {"By distance", M_U8, F(oil_by_distance), 0, 1, 1, ON_OFF},
    {"Miles", M_U32, F(oil_miles), 100, 100000, 500, NULL},
    {"By time", M_U8, F(oil_by_time), 0, 1, 1, ON_OFF},
    {"Hours", M_U32, F(oil_hours), 1, 5000, 10, NULL},
};
static const item_t LOGGING[] = {
    {"Raw CAN", M_U8, F(log_raw), 0, 1, 1, ON_OFF},
    {"Raw GPS", M_U8, F(log_ubx), 0, 1, 1, ON_OFF},
    {"Binary", M_U8, F(log_bin), 0, 1, 1, ON_OFF},
    {"  rate (Hz)", M_U16, F(bin_hz), 1, 100, 5, NULL},
    {"CSV", M_U8, F(log_csv), 0, 1, 1, ON_OFF},
    {"  rate (Hz)", M_U16, F(csv_hz), 1, 50, 1, NULL},
    {"GPX track", M_U8, F(log_gpx), 0, 1, 1, ON_OFF},
    {"New file at (MB)", M_U16, F(rotate_mb), 16, 2048, 16, NULL},
};
static const item_t SYSTEM[] = {
    {"Startup grace (s)", M_U8, F(grace_s), 2, 60, 1, NULL},
    {"ACC-off delay (s)", M_U8, F(acc_off_s), 2, 60, 1, NULL},
    {"Back to dash (s)", M_U16, F(idle_s), 5, 600, 5, NULL},
    /* TODO(system): match the odometer once (app_set_odometer) */
};

#define PAGE(name, arr) {name, arr, (int)(sizeof arr / sizeof arr[0])}
static const struct
{
    const char *name;
    const item_t *items;
    int n;
} SETTINGS[] = {
    PAGE("Display", DISPLAY), PAGE("Lighting", LIGHTING), PAGE("Speed", SPEED), PAGE("Tach arc", TACH),
    PAGE("Warnings", WARNINGS), PAGE("Oil change", OIL), PAGE("Logging", LOGGING), PAGE("System", SYSTEM)};
#define N_SETTINGS ((int)(sizeof SETTINGS / sizeof SETTINGS[0]))

/* ---------------------------- frame ------------------------------------- */

static lv_obj_t *s_menu, *s_body, *s_title;
static void (*s_refresh)(void);
static lv_obj_t *s_live; /* label refreshed by the open page */
static const item_t *s_items;
static lv_obj_t *s_val[32];
static uint8_t s_dev;    /* node shown on the device page */
static int s_slot;

static void root(void);

bool menu_is_open(void) { return s_menu != NULL; }

void menu_close(void)
{
    if (s_menu)
        lv_obj_delete_async(s_menu);
    s_menu = NULL;
    s_refresh = NULL;
}

void menu_refresh(void)
{
    if (s_refresh)
        s_refresh();
}

static void close_cb(lv_event_t *e) { menu_close(); }
static void back_cb(lv_event_t *e) { root(); }

/* Empty page with a title; Back returns to the first page. */
static lv_obj_t *page(const char *name)
{
    s_refresh = NULL;
    s_live = NULL;
    lv_label_set_text(s_title, name);
    lv_obj_clean(s_body);
    lv_obj_scroll_to_y(s_body, 0, LV_ANIM_OFF);
    return s_body;
}

static lv_obj_t *entry(lv_obj_t *body, const char *text, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = ui_button(body, text, cb, user);
    lv_obj_set_width(b, lv_pct(100));
    return b;
}

static lv_obj_t *text(lv_obj_t *body, const char *t)
{
    lv_obj_t *l = ui_label(body, &lv_font_montserrat_24, 0xD0D0D0);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, t);
    return l;
}

/* ---------------------------- settings tables --------------------------- */

static float get(const item_t *i)
{
    const uint8_t *p = (const uint8_t *)&g_app.set + i->off;
    switch (i->type)
    {
    case M_U8:
        return *p;
    case M_U16:
        return *(const uint16_t *)p;
    case M_I16:
        return *(const int16_t *)p;
    case M_U32:
        return (float)*(const uint32_t *)p;
    default:
        return *(const float *)p;
    }
}

static void set(const item_t *i, float v)
{
    uint8_t *p = (uint8_t *)&g_app.set + i->off;
    switch (i->type)
    {
    case M_U8:
        *p = (uint8_t)v;
        break;
    case M_U16:
        *(uint16_t *)p = (uint16_t)v;
        break;
    case M_I16:
        *(int16_t *)p = (int16_t)v;
        break;
    case M_U32:
        *(uint32_t *)p = (uint32_t)v;
        break;
    default:
        *(float *)p = v;
        break;
    }
}

static void show_value(int k)
{
    const item_t *i = &s_items[k];
    char t[24];
    float v;
    app_lock();
    v = get(i);
    app_unlock();
    if (i->names)
        snprintf(t, sizeof t, "%s", i->names[(int)v]);
    else
        snprintf(t, sizeof t, "%.*f", i->step < 1.0f ? 1 : 0, (double)v);
    ui_text(s_val[k], t);
}

static void change(int k, int dir)
{
    const item_t *i = &s_items[k];
    float v;
    app_lock();
    v = get(i) + (float)dir * i->step;
    if (i->names) /* choices wrap around */
        v = v > i->hi ? i->lo : v < i->lo ? i->hi : v;
    else
        v = v > i->hi ? i->hi : v < i->lo ? i->lo : v;
    set(i, v);
    app_settings_changed(&g_app);
    app_unlock();
    show_value(k);
}

static void minus_cb(lv_event_t *e) { change((int)(intptr_t)lv_event_get_user_data(e), -1); }
static void plus_cb(lv_event_t *e) { change((int)(intptr_t)lv_event_get_user_data(e), 1); }

static void live_lux(void)
{
    char t[48];
    float lux;
    bool ok;
    app_lock();
    lux = g_app.light.lux;
    ok = g_app.light.have_lux && !g_app.light.fault;
    app_unlock();
    if (ok)
        snprintf(t, sizeof t, "Light now: %.1f lx", (double)lux);
    else
        snprintf(t, sizeof t, "Light sensor: no signal");
    if (s_live)
        ui_text(s_live, t);
}

static void lux_here(lv_event_t *e)
{
    app_lock();
    if (g_app.light.have_lux && !g_app.light.fault)
    {
        g_app.set.lux_night = g_app.light.lux;
        if (g_app.set.lux_day < 2.0f * g_app.set.lux_night)
            g_app.set.lux_day = 2.0f * g_app.set.lux_night;
        app_settings_changed(&g_app);
    }
    app_unlock();
    show_value(1);
    show_value(2);
}

static void settings_cb(lv_event_t *e)
{
    const int p = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_t *body = page(SETTINGS[p].name);
    int k;
    s_items = SETTINGS[p].items;
    if (s_items == LIGHTING)
    {
        s_live = text(body, "");
        s_refresh = live_lux;
        entry(body, "Night threshold = light now", lux_here, NULL);
    }
    for (k = 0; k < SETTINGS[p].n; k++)
    {
        lv_obj_t *r = lv_obj_create(body), *l, *b;
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, lv_pct(100), 90);
        l = ui_label(r, &lv_font_montserrat_24, 0xE0E0E0);
        lv_label_set_text(l, s_items[k].label);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        b = ui_button(r, LV_SYMBOL_MINUS, minus_cb, (void *)(intptr_t)k);
        lv_obj_set_size(b, 80, 80);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, -210, 0);
        s_val[k] = ui_label(r, &lv_font_montserrat_24, 0xFFFFFF);
        lv_obj_set_width(s_val[k], 120);
        lv_obj_set_style_text_align(s_val[k], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(s_val[k], LV_ALIGN_RIGHT_MID, -85, 0);
        b = ui_button(r, LV_SYMBOL_PLUS, plus_cb, (void *)(intptr_t)k);
        lv_obj_set_size(b, 80, 80);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, 0, 0);
        show_value(k);
    }
}

/* ---------------------------- widgets ----------------------------------- */

static void widgets_cb(lv_event_t *e);

static void pick_channel(lv_event_t *e)
{
    chan_ref_t r;
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    r.node = 0xFF;
    app_lock();
    while (app_next_channel(&g_app, &r) && k-- > 0)
        ;
    {
        chan_info_t info;
        if (app_info(&g_app, &r, &info))
        {
            memcpy(r.name, info.name, sizeof r.name);
            memset(&g_app.set.widget[s_slot], 0, sizeof g_app.set.widget[s_slot]);
            g_app.set.widget[s_slot].src = r;
            app_settings_changed(&g_app);
        }
    }
    app_unlock();
    widgets_cb(NULL);
}

static void restore_cb(lv_event_t *e)
{
    app_lock();
    app_widget_restore(&g_app, s_slot);
    app_unlock();
    widgets_cb(NULL);
}

static void style_cb(lv_event_t *e)
{
    widget_cfg_t *w = &g_app.set.widget[s_slot];
    chan_info_t info;
    app_lock();
    if (!(w->overrides & WIDGET_OVR_STYLE) && app_info(&g_app, &w->src, &info))
        w->style = info.style;
    w->style = (uint8_t)((w->style + 1u) % 4u);
    w->overrides |= WIDGET_OVR_STYLE;
    app_settings_changed(&g_app);
    app_unlock();
}

static void slot_cb(lv_event_t *e)
{
    char t[48];
    chan_ref_t r;
    lv_obj_t *body;
    int k = 0;
    s_slot = (int)(intptr_t)lv_event_get_user_data(e);
    snprintf(t, sizeof t, "Widget %d", s_slot + 1);
    body = page(t);
    entry(body, "Next style", style_cb, NULL);
    entry(body, "Restore device defaults", restore_cb, NULL);
    /* TODO(widgets): name, min/max and unit editing (the overrides exist) */
    text(body, "Show:");
    r.node = 0xFF;
    for (;;)
    {
        chan_info_t info;
        bool more;
        app_lock();
        more = app_next_channel(&g_app, &r);
        if (more)
        {
            const device_t *d = r.node ? dev_find(&g_app.dev, r.node) : NULL;
            app_info(&g_app, &r, &info);
            snprintf(t, sizeof t, "%s%s%s", d ? d->name : "", d ? ": " : "", info.name);
        }
        app_unlock();
        if (!more)
            break;
        entry(body, t, pick_channel, (void *)(intptr_t)k++);
    }
}

static void widgets_cb(lv_event_t *e)
{
    lv_obj_t *body = page("Widgets");
    int i;
    for (i = 0; i < 3; i++)
    {
        char t[48];
        app_lock();
        snprintf(t, sizeof t, "%d: %s", i + 1, g_app.set.widget[i].src.name);
        app_unlock();
        entry(body, t, slot_cb, (void *)(intptr_t)i);
    }
}

/* ---------------------------- devices ----------------------------------- */

static void devices_cb(lv_event_t *e);

static void live_device(void)
{
    static const char *const ST[] = {"not judged", "online", "PARTIAL", "OFFLINE"};
    static const char *const CK[] = {"not checked", "checking...", "OKAY", "ERROR", "NO RESPONSE", "not supported"};
    char t[320];
    const device_t *d;
    app_lock();
    d = dev_find(&g_app.dev, s_dev);
    if (d)
        snprintf(t, sizeof t, "%s (%u)  %s\nSerial %08lX, firmware %u\nStatus: %s%s%04X\nLost frames: %lu\nTimeout: %s%s",
                 d->name, d->node, ST[d->state], (unsigned long)d->serial, d->fw_ver, CK[d->status],
                 d->status == DEV_ST_ERROR ? " 0x" : " / ", d->err_code, (unsigned long)dev_lost_frames(d),
                 d->timeout_override ? "custom" : "default", d->duplicate ? "\nDUPLICATE NODE ID" : "");
    else
        snprintf(t, sizeof t, "Forgotten.");
    app_unlock();
    if (s_live)
        ui_text(s_live, t);
}

static void dev_status_cb(lv_event_t *e)
{
    app_lock();
    dev_status_check(&g_app.dev, s_dev);
    app_unlock();
}
static void do_forget(void *u)
{
    app_lock();
    dev_forget(&g_app.dev, s_dev);
    app_unlock();
}
static void dev_forget_cb(lv_event_t *e) { ui_confirm("Forget this device? It comes back as new if it is still connected.", do_forget, NULL); }
static void do_restore(void *u)
{
    app_lock();
    dev_restore(&g_app.dev, s_dev);
    app_unlock();
}
static void dev_restore_cb(lv_event_t *e) { ui_confirm("Send the stored calibration to this device?", do_restore, NULL); }
static void dev_dup_cb(lv_event_t *e)
{
    app_lock();
    dev_ack_duplicate(&g_app.dev, s_dev);
    app_unlock();
}
static void dev_timeout_cb(lv_event_t *e)
{
    const device_t *d;
    app_lock();
    d = dev_find(&g_app.dev, s_dev);
    if (d) /* default, 1 s, 2 s, 5 s */
        dev_set_timeout(&g_app.dev, s_dev,
                        d->timeout_override == 0 ? 1000 : d->timeout_override == 1000 ? 2000 : d->timeout_override == 2000 ? 5000 : 0);
    app_unlock();
}

static void device_cb(lv_event_t *e)
{
    lv_obj_t *body = page("Device");
    s_dev = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    s_live = text(body, "");
    s_refresh = live_device;
    entry(body, "Status check", dev_status_cb, NULL);
    entry(body, "Restore calibration", dev_restore_cb, NULL);
    entry(body, "Change timeout", dev_timeout_cb, NULL);
    entry(body, "Acknowledge duplicate", dev_dup_cb, NULL);
    entry(body, "Forget", dev_forget_cb, NULL);
}

static void foreign_cb(lv_event_t *e)
{
    app_lock();
    dev_ack_foreign(&g_app.dev, (uint8_t)(uintptr_t)lv_event_get_user_data(e));
    app_unlock();
    devices_cb(NULL);
}

static void devices_cb(lv_event_t *e)
{
    lv_obj_t *body = page("Devices");
    uint8_t i, n, m;
    app_lock();
    n = g_app.dev.n_dev;
    m = g_app.dev.n_foreign;
    app_unlock();
    if (n == 0)
        text(body, "No devices found yet.");
    for (i = 0; i < n; i++)
    {
        char t[40];
        uint8_t node;
        app_lock();
        node = g_app.dev.dev[i].node;
        snprintf(t, sizeof t, "%s (%u)", g_app.dev.dev[i].name, node);
        app_unlock();
        entry(body, t, device_cb, (void *)(uintptr_t)node);
    }
    for (i = 0; i < m; i++)
    {
        char t[64];
        foreign_t f;
        app_lock();
        f = g_app.dev.foreign[i];
        app_unlock();
        snprintf(t, sizeof t, "%s 0x%lX%s", f.kind <= FOREIGN_VERSION ? "Node" : f.kind == FOREIGN_SELF ? "Dash ID" : "Unknown",
                 (unsigned long)f.key, f.ack ? " (ack)" : ": acknowledge");
        entry(body, t, foreign_cb, (void *)(uintptr_t)i);
    }
}

/* ---------------------------- calibration ------------------------------- */

static void live_cal(void)
{
    char t[200];
    cal_t c;
    float hz = 0.0f;
    bool gps;
    app_lock();
    c = g_app.cal;
    gps = g_app.speed.gps_ok;
    if (dev_read(&g_app.dev, BUS_NODE_A, 1, &hz) != CH_OK)
        hz = 0.0f;
    app_unlock();
    switch (c.state)
    {
    case CAL_IDLE:
        snprintf(t, sizeof t, "Drive at a steady speed above 20 mph for 10 s.\nGPS %s, sensor %.1f Hz", gps ? "ready" : "not ready", (double)hz);
        break;
    case CAL_WAITING:
        snprintf(t, sizeof t, "Waiting for a steady speed...\nGPS %s, sensor %.1f Hz", gps ? "ready" : "not ready", (double)hz);
        break;
    case CAL_MEASURING:
        snprintf(t, sizeof t, "Measuring at %.0f mph, %lu s", (double)c.ref_mph, (unsigned long)((now_ms() - c.t_start) / 1000u));
        break;
    default:
        snprintf(t, sizeof t, "K_sensor = %.3f Hz/mph. Press Apply to store it in NODE A.", (double)c.k_milli / 1000.0);
        break;
    }
    if (s_live)
        ui_text(s_live, t);
}

static void cal_start_cb(lv_event_t *e)
{
    app_lock();
    app_cal_start(&g_app);
    app_unlock();
}
static void cal_apply_cb(lv_event_t *e)
{
    app_lock();
    app_cal_apply(&g_app);
    app_unlock();
}

static void cal_cb(lv_event_t *e)
{
    lv_obj_t *body = page("Calibration");
    s_live = text(body, "");
    s_refresh = live_cal;
    entry(body, "Wheel sensor: start", cal_start_cb, NULL);
    entry(body, "Apply", cal_apply_cb, NULL);
    /* TODO(calibration): manual K_sensor, engine sender curves and trims, tach pulses
     * per revolution. The protocol side is ready: dev_cfg_set, dev_cfg_curve, dev_param_get. */
    text(body, "Engine senders: not on the dash yet. Use the engine node's console or the CAN analyzer.");
}

/* ---------------------------- logs -------------------------------------- */

static void live_logs(void)
{
    char t[96];
    inputs_t in;
    app_lock();
    in = g_app.in;
    app_unlock();
    snprintf(t, sizeof t, "%s\n%lu MB free", in.logging ? "Logging" : in.sd_ok ? "Not logging" : "No card: safe to remove",
             (unsigned long)(in.sd_free >> 20));
    if (s_live)
        ui_text(s_live, t);
}

static void eject_cb(lv_event_t *e) { logger_close(); }
static void resume_cb(lv_event_t *e) { logger_open(); }

static void logs_cb(lv_event_t *e)
{
    lv_obj_t *body = page("Logs");
    s_live = text(body, "");
    s_refresh = live_logs;
    entry(body, "Safe eject", eject_cb, NULL);
    entry(body, "Start logging", resume_cb, NULL);
    /* TODO(logs): session list, sizes, delete, WiFi offload */
}

/* ---------------------------- first page -------------------------------- */

static void root(void)
{
    lv_obj_t *body = page("Menu");
    intptr_t i;
    entry(body, "Devices", devices_cb, NULL);
    entry(body, "Calibration", cal_cb, NULL);
    entry(body, "Logs", logs_cb, NULL);
    entry(body, "Widgets", widgets_cb, NULL);
    for (i = 0; i < N_SETTINGS; i++)
        entry(body, SETTINGS[i].name, settings_cb, (void *)i);
    /* TODO(network): WiFi settings, with the offload */
}

void menu_open(void)
{
    lv_obj_t *b;
    if (s_menu)
        return;
    s_menu = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_menu);
    lv_obj_set_size(s_menu, SCR, SCR);
    lv_obj_set_style_bg_color(s_menu, lv_color_hex(0x05080A), 0);
    lv_obj_set_style_bg_opa(s_menu, LV_OPA_COVER, 0);
    s_title = ui_label(s_menu, &lv_font_montserrat_32, 0xFFFFFF);
    lv_obj_align(s_title, LV_ALIGN_TOP_MID, 0, 45);
    s_body = ui_column(s_menu);
    lv_obj_set_size(s_body, 600, 500);
    lv_obj_align(s_body, LV_ALIGN_CENTER, 0, -10);
    b = ui_button(s_menu, "Back", back_cb, NULL);
    lv_obj_set_size(b, 150, 80);
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, -85, -50);
    b = ui_button(s_menu, "Dash", close_cb, NULL);
    lv_obj_set_size(b, 150, 80);
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 85, -50);
    root();
}
