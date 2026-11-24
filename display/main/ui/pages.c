/*
 * All Sensors, Notifications, System Status, GPS and Trips pages (§8.3).
 */
#include "ui_int.h"

#include <stdarg.h>
#include <stdio.h>

#include "esp_app_desc.h"
#include "logger.h"

static lv_obj_t *title(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = ui_label(parent, &lv_font_montserrat_32, 0xFFFFFF);
    lv_label_set_text(l, text);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 50);
    return l;
}

static lv_obj_t *make_table(lv_obj_t *parent, int cols, int32_t w0, int32_t w1)
{
    lv_obj_t *t = lv_table_create(parent);
    lv_obj_set_size(t, w0 + w1 + 4, 540);
    lv_obj_align(t, LV_ALIGN_CENTER, 0, 20);
    lv_table_set_column_count(t, (uint32_t)cols);
    lv_table_set_column_width(t, 0, w0);
    lv_table_set_column_width(t, 1, w1);
    lv_obj_set_style_bg_opa(t, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(t, 0, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_24, LV_PART_ITEMS);
    lv_obj_set_style_text_color(t, lv_color_hex(0xE0E0E0), LV_PART_ITEMS);
    lv_obj_set_style_pad_ver(t, 6, LV_PART_ITEMS);
    return t;
}

static void cell(lv_obj_t *t, uint32_t r, uint32_t c, const char *text)
{
    const char *old = r < lv_table_get_row_count(t) ? lv_table_get_cell_value(t, r, c) : NULL;
    if (!old || strcmp(old, text) != 0)
        lv_table_set_cell_value(t, r, c, text);
}

/* ---------------------------- all sensors ------------------------------- */

static lv_obj_t *s_sensors;

void sensors_build(lv_obj_t *parent)
{
    title(parent, "All Sensors");
    s_sensors = make_table(parent, 2, 320, 240);
}

void sensors_refresh(void)
{
    chan_ref_t r;
    uint32_t row = 0;
    r.node = 0xFF;
    for (;;)
    {
        chan_info_t info;
        char name[40], val[32], unit[BUS_UNIT_LABEL_LEN + 1];
        ch_result_t res;
        const device_t *d;
        float v = 0.0f;
        bool more;

        app_lock();
        more = app_next_channel(&g_app, &r);
        if (more)
        {
            app_info(&g_app, &r, &info);
            res = app_read(&g_app, &r, &v);
            d = r.node ? dev_find(&g_app.dev, r.node) : NULL;
            snprintf(name, sizeof name, "%s%s%s", d ? d->name : "", d ? " " : "", info.name);
            snprintf(unit, sizeof unit, "%s", info.unit);
            v = app_convert(&g_app.set, info.unit_type, v, unit, sizeof unit);
            if (res == CH_OK)
                snprintf(val, sizeof val, "%.*f %s", fabsf(v) < 100.0f ? 1 : 0, (double)v, unit);
            else
                snprintf(val, sizeof val, "%s", res == CH_FAULT ? "FAULT" : res == CH_INVALID ? "invalid" : "--");
        }
        app_unlock();
        if (!more)
            break;
        cell(s_sensors, row, 0, name);
        cell(s_sensors, row, 1, val);
        row++;
    }
    if (lv_table_get_row_count(s_sensors) != row)
        lv_table_set_row_count(s_sensors, row);
}

/* ---------------------------- notifications ----------------------------- */

static lv_obj_t *s_active, *s_history;

static void note_dismiss(lv_event_t *e)
{
    int i;
    app_lock();
    for (i = 0; i < W_COUNT; i++)
        app_dismiss(&g_app, (warn_id_t)i);
    app_unlock();
}

static void do_ack_all(void *user)
{
    int i;
    app_lock();
    for (i = 0; i < W_COUNT; i++)
        app_acknowledge(&g_app, (warn_id_t)i);
    app_unlock();
}

static void note_ack(lv_event_t *e)
{
    char t[600], d[200];
    size_t n = 0;
    int i;
    t[0] = '\0';
    app_lock();
    for (i = 0; i < W_COUNT; i++)
        if (g_app.warn.w[i].state == WS_LIT || g_app.warn.w[i].state == WS_DISMISSED)
        {
            app_warn_text(&g_app, (warn_id_t)i, d, sizeof d);
            if (n < sizeof t - 1)
                n += (size_t)snprintf(t + n, sizeof t - n, "%s\n", d);
            if (n > sizeof t - 1)
                n = sizeof t - 1;
        }
    app_unlock();
    if (n == 0)
        return;
    if (n < sizeof t - 60)
        snprintf(t + n, sizeof t - n, "\nAcknowledge until cleared?");
    ui_confirm(t, do_ack_all, NULL);
}

static void note_mute(lv_event_t *e)
{
    app_lock();
    app_mute(&g_app);
    app_unlock();
}

static void do_clear(void *user)
{
    app_lock();
    app_notes_clear(&g_app);
    app_unlock();
}

static void note_clear(lv_event_t *e) { ui_confirm("Clear the notification history?", do_clear, NULL); }

void notes_build(lv_obj_t *parent)
{
    static const struct
    {
        const char *t;
        lv_event_cb_t cb;
    } B[4] = {{"Mute", note_mute}, {"Dismiss", note_dismiss}, {"Ack", note_ack}, {"Clear", note_clear}};
    lv_obj_t *row;
    int i;
    title(parent, "Notifications");
    s_active = ui_label(parent, &lv_font_montserrat_24, 0xFFC848);
    lv_obj_set_width(s_active, 560);
    lv_obj_align(s_active, LV_ALIGN_TOP_MID, 0, 100);
    row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 580, 90);
    lv_obj_align(row, LV_ALIGN_BOTTOM_MID, 0, -90);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(row, 10, 0);
    for (i = 0; i < 4; i++)
        lv_obj_set_size(ui_button(row, B[i].t, B[i].cb, NULL), 137, 84);
    s_history = make_table(parent, 2, 110, 480);
    lv_obj_set_size(s_history, 596, 340);
    lv_obj_align(s_history, LV_ALIGN_CENTER, 0, 10);
}

void notes_refresh(void)
{
    char act[160] = "";
    size_t n = 0;
    uint32_t row;
    int i;
    app_lock();
    for (i = 0; i < W_COUNT; i++)
        if (g_app.warn.w[i].state != WS_OFF && n < sizeof act - 1)
            n += (size_t)snprintf(act + n, sizeof act - n, "%s%s%s", n ? ", " : "", app_warn_label((warn_id_t)i),
                                  g_app.warn.w[i].state == WS_DISMISSED ? " (dismissed)"
                                  : g_app.warn.w[i].state == WS_ACKED   ? " (ack)"
                                                                        : "");
    app_notes_read(&g_app);
    app_unlock();
    ui_text(s_active, n ? act : "No active warnings");
    for (row = 0;; row++)
    {
        char when[16], text[NOTE_TEXT];
        const note_t *e;
        app_lock();
        e = app_note_at(&g_app, (int)row);
        if (e)
        {
            snprintf(text, sizeof text, "%s", e->text);
            if (e->utc_valid)
            {
                const gps_time_t l = gps_local(&e->utc, g_app.set.tz_min, g_app.set.dst_us);
                snprintf(when, sizeof when, "%02u:%02u", l.hour, l.min);
            }
            else
                snprintf(when, sizeof when, "-%lus", (unsigned long)((g_app.now - e->t) / 1000u));
        }
        app_unlock();
        if (!e)
            break;
        cell(s_history, row, 0, when);
        cell(s_history, row, 1, text);
    }
    if (lv_table_get_row_count(s_history) != row)
        lv_table_set_row_count(s_history, row);
}

/* ---------------------------- system ------------------------------------ */

static lv_obj_t *s_system;

void system_build(lv_obj_t *parent)
{
    title(parent, "System");
    s_system = make_table(parent, 2, 230, 340);
}

static uint32_t s_row;
static void line(lv_obj_t *t, const char *name, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void line(lv_obj_t *t, const char *name, const char *fmt, ...)
{
    char b[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    cell(t, s_row, 0, name);
    cell(t, s_row, 1, b);
    s_row++;
}

static const char *const SRC_NAME[] = {"GPS", "wheel", "none"};

void system_refresh(void)
{
    can_stats_t c;
    uint8_t i, n, online = 0;
    inputs_t in;
    gps_t *g = &g_app.gps;
    uint8_t sats, l5, fix;
    float hacc;
    speed_src_id_t src;
    uint32_t up;

    can_stats(&c);
    app_lock();
    n = g_app.dev.n_dev;
    for (i = 0; i < n; i++)
        online += g_app.dev.dev[i].state == DEV_ONLINE;
    in = g_app.in;
    sats = g->sats;
    l5 = g->sats_l5;
    fix = g->fix_type;
    hacc = g->h_acc_m;
    src = g_app.speed.active;
    up = (g_app.now - g_app.t_boot) / 1000u;
    app_unlock();

    s_row = 0;
    line(s_system, "Devices", "%u of %u online", online, n);
    line(s_system, "CAN", "%s, %lu frames/s", c.running ? "running" : "DOWN", (unsigned long)c.rx_per_s);
    line(s_system, "CAN errors", "TX %lu RX %lu, bus-off %lu", (unsigned long)c.tx_err, (unsigned long)c.rx_err, (unsigned long)c.bus_off);
    line(s_system, "Speed source", "%s", SRC_NAME[src]);
    line(s_system, "GPS", "fix %u, %u sats, %u L5, %.1f m", fix, sats, l5, (double)hacc);
    line(s_system, "Power", "IGN %s, ACC %s", in.ign ? "on" : "off", in.acc ? "on" : "off");
    if (isnan(in.batt_v))
        line(s_system, "Battery", "--");
    else
        line(s_system, "Battery", "%.1f V", (double)in.batt_v);
    if (in.lux_ok)
        line(s_system, "Light", "%.1f lx", (double)in.lux);
    else
        line(s_system, "Light", "no sensor");
    line(s_system, "SD card", "%s, %lu MB free", in.logging ? "logging" : in.sd_ok ? "ready" : "none", (unsigned long)(in.sd_free >> 20));
    line(s_system, "Log drops", "%lu", (unsigned long)logger_dropped());
    line(s_system, "Uptime", "%lu:%02lu:%02lu", (unsigned long)(up / 3600u), (unsigned long)(up / 60u % 60u), (unsigned long)(up % 60u));
    line(s_system, "Firmware", "%s", esp_app_get_description()->version);
}

/* ---------------------------- GPS --------------------------------------- */

static lv_obj_t *s_gps;

void gps_page_build(lv_obj_t *parent)
{
    title(parent, "GPS");
    s_gps = make_table(parent, 2, 200, 370);
    /* TODO(gps): satellite list with signal levels */
}

void gps_page_refresh(void)
{
    static gps_t g; /* too big for the stack */
    speed_src_id_t src;
    bool ok;
    app_lock();
    g = g_app.gps;
    src = g_app.speed.active;
    ok = g_app.speed.gps_ok;
    app_unlock();
    s_row = 0;
    line(s_gps, "Used", "%s, source: %s", ok ? "yes" : "no", SRC_NAME[src]);
    line(s_gps, "Fix", "%u%s", g.fix_type, g.fix_ok ? "" : " (not valid)");
    line(s_gps, "Satellites", "%u used, %u seen, %u on L5", g.sats, g.sats_seen, g.sats_l5);
    line(s_gps, "Position", "%.6f, %.6f", g.lat, g.lon);
    line(s_gps, "Altitude", "%.1f m", (double)g.alt_m);
    line(s_gps, "Heading", "%.0f deg", (double)g.heading);
    line(s_gps, "Speed", "%.2f mph", (double)g.mph);
    line(s_gps, "Accuracy", "%.1f m, %.2f mph", (double)g.h_acc_m, (double)g.s_acc_mph);
    line(s_gps, "PDOP", "%.1f", (double)g.pdop);
    line(s_gps, "UTC", "%04u-%02u-%02u %02u:%02u:%02u", g.utc.year, g.utc.month, g.utc.day, g.utc.hour, g.utc.min, g.utc.sec);
    line(s_gps, "Messages", "%lu, %lu bad, %lu NAK", (unsigned long)g.frames, (unsigned long)g.bad, (unsigned long)g.naks);
}

/* ---------------------------- trips ------------------------------------- */

static const struct
{
    uint8_t ch;
    bool reset;
} TRIP[] = {{LC_TRIP_A, true}, {LC_TRIP_B, true}, {LC_TRIP_OIL, true}, {LC_TRIP_NOW, false}, {LC_TOTAL, false}, {LC_RUN_NOW, false}, {LC_RUN_TOTAL, false}, {LC_OIL_LEFT_DIST, false}, {LC_OIL_LEFT_TIME, false}};
#define N_TRIP ((int)(sizeof TRIP / sizeof TRIP[0]))
static lv_obj_t *s_trip[N_TRIP];

static void do_trip_reset(void *user)
{
    app_lock();
    app_reset_trip(&g_app, (local_ch_t)(uintptr_t)user);
    app_unlock();
}

static void trip_reset(lv_event_t *e)
{
    const uint8_t ch = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    ui_confirm(ch == LC_TRIP_A ? "Reset Trip A?" : ch == LC_TRIP_B ? "Reset Trip B?" : "Reset the oil change meter?",
               do_trip_reset, (void *)(uintptr_t)ch);
}

void trips_build(lv_obj_t *parent)
{
    lv_obj_t *col;
    int i;
    title(parent, "Trips");
    col = ui_column(parent);
    lv_obj_align(col, LV_ALIGN_CENTER, 0, 30);
    for (i = 0; i < N_TRIP; i++)
    {
        lv_obj_t *r = lv_obj_create(col);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, 540, TRIP[i].reset ? 90 : 46);
        s_trip[i] = ui_label(r, &lv_font_montserrat_28, 0xE0E0E0);
        lv_obj_align(s_trip[i], LV_ALIGN_LEFT_MID, 0, 0);
        if (TRIP[i].reset)
        {
            lv_obj_t *b = ui_button(r, "Reset", trip_reset, (void *)(uintptr_t)TRIP[i].ch);
            lv_obj_set_size(b, 140, 80);
            lv_obj_align(b, LV_ALIGN_RIGHT_MID, 0, 0);
        }
    }
}

void trips_refresh(void)
{
    int i;
    for (i = 0; i < N_TRIP; i++)
    {
        chan_ref_t r = {0, TRIP[i].ch, ""};
        chan_info_t info;
        char t[64], unit[BUS_UNIT_LABEL_LEN + 1];
        float v = 0.0f;
        bool ok;
        app_lock();
        app_info(&g_app, &r, &info);
        ok = app_read(&g_app, &r, &v) == CH_OK;
        snprintf(unit, sizeof unit, "%s", info.unit);
        v = app_convert(&g_app.set, info.unit_type, v, unit, sizeof unit);
        app_unlock();
        if (!ok)
            snprintf(t, sizeof t, "%s: --", info.name);
        else if (info.unit_type == BUS_UNIT_TIME)
            snprintf(t, sizeof t, "%s: %.1f h", info.name, (double)v / 3600.0);
        else
            snprintf(t, sizeof t, "%s: %.1f %s", info.name, (double)v, unit);
        ui_text(s_trip[i], t);
    }
}
