/*
 * The dash page (component-05 §8.1, §8.2, §8.4).
 */
#include "ui_int.h"

#include <stdio.h>

typedef struct
{
    lv_obj_t *box, *name, *value, *arc, *bar;
} widget_ui_t;

static lv_obj_t *s_tach, *s_caution, *s_redline, *s_scale, *s_peak;
static lv_obj_t *s_speed, *s_unit, *s_clock, *s_gps, *s_rec, *s_bell, *s_beam;
static widget_ui_t s_w[3];
static lv_obj_t *s_warn_row, *s_warn[W_COUNT];
static tach_cfg_t s_tach_cfg; /* as drawn */
static float s_rpm, s_peak_v;
static uint32_t s_peak_t;

/* ---------------------------- touch ------------------------------------- */

static void warn_click(lv_event_t *e)
{
    const warn_id_t id = (warn_id_t)(uintptr_t)lv_event_get_user_data(e);
    app_lock();
    app_dismiss(&g_app, id);
    app_unlock();
}

static void do_ack(void *user)
{
    app_lock();
    app_acknowledge(&g_app, (warn_id_t)(uintptr_t)user);
    app_unlock();
}

static void warn_long(lv_event_t *e)
{
    const warn_id_t id = (warn_id_t)(uintptr_t)lv_event_get_user_data(e);
    char t[320], d[200];
    app_lock();
    app_warn_text(&g_app, id, d, sizeof d);
    app_unlock();
    snprintf(t, sizeof t, "%s\n\nAcknowledge? This light stays off until the condition clears and returns.", d);
    ui_confirm(t, do_ack, (void *)(uintptr_t)id);
}

static bool is_trip(const widget_cfg_t *w) { return w->src.node == 0 && w->src.ch >= LC_TRIP_A && w->src.ch <= LC_TOTAL; }

static void widget_click(lv_event_t *e)
{
    widget_cfg_t *w = &g_app.set.widget[(uintptr_t)lv_event_get_user_data(e)];
    chan_info_t info;
    app_lock();
    if (is_trip(w))
    {
        w->src.ch = w->src.ch == LC_TOTAL ? LC_TRIP_A : (uint8_t)(w->src.ch + 1u);
        w->src.name[0] = '\0';
        if (app_info(&g_app, &w->src, &info))
            memcpy(w->src.name, info.name, sizeof w->src.name);
        app_settings_changed(&g_app);
    }
    app_unlock();
}

static void do_reset(void *user)
{
    app_lock();
    app_reset_trip(&g_app, (local_ch_t)(uintptr_t)user);
    app_unlock();
}

static void widget_long(lv_event_t *e)
{
    const widget_cfg_t *w = &g_app.set.widget[(uintptr_t)lv_event_get_user_data(e)];
    char t[64];
    uint8_t ch;
    bool ok;
    app_lock();
    ok = is_trip(w) && w->src.ch <= LC_TRIP_OIL;
    ch = w->src.ch;
    app_unlock();
    if (!ok)
        return;
    snprintf(t, sizeof t, "Reset %s?", ch == LC_TRIP_A ? "Trip A" : ch == LC_TRIP_B ? "Trip B" : "the oil change meter");
    ui_confirm(t, do_reset, (void *)(uintptr_t)ch);
}

static void speed_long(lv_event_t *e) { menu_open(); }

/* ---------------------------- build ------------------------------------- */

static lv_obj_t *make_arc(lv_obj_t *parent, int32_t size)
{
    lv_obj_t *a = lv_arc_create(parent);
    lv_obj_set_size(a, size, size);
    lv_obj_center(a);
    lv_obj_remove_style(a, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
    return a;
}

static void build_widget(int i, lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
    widget_ui_t *u = &s_w[i];
    u->box = lv_obj_create(parent);
    lv_obj_remove_style_all(u->box);
    lv_obj_set_size(u->box, w, h);
    lv_obj_align(u->box, LV_ALIGN_CENTER, x, y);
    lv_obj_add_flag(u->box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(u->box, widget_click, LV_EVENT_SHORT_CLICKED, (void *)(uintptr_t)i);
    lv_obj_add_event_cb(u->box, widget_long, LV_EVENT_LONG_PRESSED, (void *)(uintptr_t)i);
    u->arc = make_arc(u->box, h - 4);
    lv_arc_set_bg_angles(u->arc, 135, 45);
    lv_obj_set_style_arc_width(u->arc, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_width(u->arc, 10, LV_PART_INDICATOR);
    lv_arc_set_range(u->arc, 0, 1000);
    u->bar = lv_bar_create(u->box);
    lv_obj_set_size(u->bar, w - 20, 14);
    lv_obj_align(u->bar, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_bar_set_range(u->bar, 0, 1000);
    u->value = ui_label(u->box, i == 2 ? &lv_font_montserrat_32 : &lv_font_montserrat_40, ui_pal->text);
    lv_obj_align(u->value, LV_ALIGN_CENTER, 0, -4);
    u->name = ui_label(u->box, &lv_font_montserrat_20, ui_pal->dim);
    lv_obj_align(u->name, LV_ALIGN_CENTER, 0, 34);
}

void dash_build(lv_obj_t *parent)
{
    lv_obj_t *hit;
    int i;

    s_tach = make_arc(parent, 790);
    s_caution = make_arc(parent, 790);
    s_redline = make_arc(parent, 790);
    s_scale = lv_scale_create(parent);
    lv_obj_set_size(s_scale, 730, 730);
    lv_obj_center(s_scale);
    lv_scale_set_mode(s_scale, LV_SCALE_MODE_ROUND_INNER);
    lv_obj_remove_flag(s_scale, LV_OBJ_FLAG_CLICKABLE);
    s_peak = make_arc(parent, 790);

    s_beam = ui_label(parent, &lv_font_montserrat_28, ui_pal->beam);
    lv_obj_align(s_beam, LV_ALIGN_TOP_MID, 0, 70);
    lv_obj_set_style_radius(s_beam, LV_RADIUS_CIRCLE, 0);

    s_clock = ui_label(parent, &lv_font_montserrat_24, ui_pal->dim);
    lv_obj_align(s_clock, LV_ALIGN_TOP_MID, -150, 120);
    s_gps = ui_label(parent, &lv_font_montserrat_24, ui_pal->dim);
    lv_obj_align(s_gps, LV_ALIGN_TOP_MID, -30, 120);
    s_rec = ui_label(parent, &lv_font_montserrat_24, ui_pal->dim);
    lv_obj_align(s_rec, LV_ALIGN_TOP_MID, 80, 120);
    s_bell = ui_label(parent, &lv_font_montserrat_24, ui_pal->caution);
    lv_obj_align(s_bell, LV_ALIGN_TOP_MID, 160, 120);

    s_speed = ui_digits_create(parent, 560, 220);
    lv_obj_align(s_speed, LV_ALIGN_CENTER, 0, -110);
    s_unit = ui_label(parent, &lv_font_montserrat_32, ui_pal->dim);
    lv_obj_align(s_unit, LV_ALIGN_CENTER, 0, 30);
    hit = lv_obj_create(parent); /* long press opens the menu */
    lv_obj_remove_style_all(hit);
    lv_obj_set_size(hit, 560, 260);
    lv_obj_align(hit, LV_ALIGN_CENTER, 0, -100);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(hit, speed_long, LV_EVENT_LONG_PRESSED, NULL);

    build_widget(0, parent, -185, 150, 190, 150);
    build_widget(1, parent, 185, 150, 190, 150);
    build_widget(2, parent, 0, 120, 150, 120);

    s_warn_row = lv_obj_create(parent);
    lv_obj_remove_style_all(s_warn_row);
    lv_obj_set_size(s_warn_row, 480, 120);
    lv_obj_align(s_warn_row, LV_ALIGN_BOTTOM_MID, 0, -40);
    lv_obj_set_flex_flow(s_warn_row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(s_warn_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(s_warn_row, 10, 0);
    for (i = 0; i < W_COUNT; i++)
    {
        s_warn[i] = ui_label(s_warn_row, &lv_font_montserrat_24, 0x000000);
        lv_label_set_text(s_warn[i], app_warn_label((warn_id_t)i));
        lv_obj_set_style_pad_all(s_warn[i], 14, 0);
        lv_obj_set_style_radius(s_warn[i], 10, 0);
        lv_obj_set_style_bg_opa(s_warn[i], LV_OPA_COVER, 0);
        lv_obj_set_ext_click_area(s_warn[i], 20);
        lv_obj_add_flag(s_warn[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_warn[i], warn_click, LV_EVENT_SHORT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(s_warn[i], warn_long, LV_EVENT_LONG_PRESSED, (void *)(uintptr_t)i);
        ui_show(s_warn[i], false);
    }
    dash_restyle();
}

/* ---------------------------- tach -------------------------------------- */

static int32_t tach_pos(const tach_cfg_t *t, float v)
{
    float k = (v - t->min) / (t->max - t->min);
    k = k < 0.0f ? 0.0f : k > 1.0f ? 1.0f : k;
    return (int32_t)(k * t->sweep_deg);
}

static void zone(lv_obj_t *a, const tach_cfg_t *t, float from, float to, uint32_t color, int32_t width)
{
    const int32_t p = tach_pos(t, from), q = tach_pos(t, to);
    lv_arc_set_rotation(a, t->start_deg);
    lv_arc_set_bg_angles(a, p, q);
    lv_arc_set_mode(a, LV_ARC_MODE_NORMAL);
    lv_arc_set_value(a, 0);
    lv_obj_set_style_arc_color(a, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, width, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
    ui_show(a, q > p);
}

static void layout_tach(const tach_cfg_t *t)
{
    const int total = (int)((t->max - t->min) / t->tick_minor + 1.5f);
    const int every = (int)(t->tick_major / t->tick_minor + 0.5f);
    s_tach_cfg = *t;
    ui_show(s_tach, t->show);
    ui_show(s_scale, t->show);
    ui_show(s_peak, false);
    lv_arc_set_rotation(s_tach, t->start_deg);
    lv_arc_set_bg_angles(s_tach, 0, t->sweep_deg);
    lv_arc_set_range(s_tach, 0, 1000);
    lv_obj_set_style_arc_width(s_tach, t->thickness, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_tach, t->thickness, LV_PART_INDICATOR);
    zone(s_caution, t, t->caution, t->redline, ui_pal->caution, 6);
    zone(s_redline, t, t->redline, t->max, ui_pal->critical, 6);
    if (!t->show)
    {
        ui_show(s_caution, false);
        ui_show(s_redline, false);
    }
    lv_scale_set_rotation(s_scale, t->start_deg);
    lv_scale_set_angle_range(s_scale, t->sweep_deg);
    lv_scale_set_range(s_scale, (int32_t)(t->min / t->label_div), (int32_t)(t->max / t->label_div));
    lv_scale_set_total_tick_count(s_scale, (uint32_t)(total < 2 ? 2 : total > 121 ? 121 : total));
    lv_scale_set_major_tick_every(s_scale, (uint32_t)(every < 1 ? 1 : every));
    lv_scale_set_label_show(s_scale, true);
}

static void refresh_tach(const tach_cfg_t *t, bool ok, float v, uint32_t now)
{
    static const float ALPHA[3] = {1.0f, 0.4f, 0.15f};
    uint32_t color;
    if (memcmp(t, &s_tach_cfg, sizeof *t) != 0)
        layout_tach(t);
    if (!t->show)
        return;
    if (!ok)
    {
        lv_arc_set_value(s_tach, 0);
        lv_obj_set_style_opa(s_tach, LV_OPA_40, 0); /* stale: greyed */
        ui_show(s_peak, false);
        return;
    }
    lv_obj_set_style_opa(s_tach, LV_OPA_COVER, 0);
    s_rpm += ALPHA[t->smoothing] * (v - s_rpm);
    color = s_rpm >= t->redline ? ui_pal->critical : s_rpm >= t->caution ? ui_pal->caution : ui_pal->accent;
    if (t->shift_effect && s_rpm >= t->shift)
        color = t->shift_effect == 1 && now % 200u < 100u ? ui_pal->bg : ui_pal->critical;
    lv_obj_set_style_arc_color(s_tach, lv_color_hex(color), LV_PART_INDICATOR);
    lv_arc_set_value(s_tach, (int32_t)(1000.0f * (s_rpm - t->min) / (t->max - t->min)));
    if (t->peak_hold_s)
    {
        if (s_rpm >= s_peak_v || now - s_peak_t > 1000u * t->peak_hold_s)
        {
            s_peak_v = s_rpm;
            s_peak_t = now;
        }
        zone(s_peak, t, s_peak_v - (t->max - t->min) / 120.0f, s_peak_v, ui_pal->text, t->thickness);
    }
}

/* ---------------------------- refresh ----------------------------------- */

void dash_restyle(void)
{
    const ui_palette_t *p = ui_pal;
    int i;
    lv_obj_set_style_arc_color(s_tach, lv_color_hex(p->track), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_unit, lv_color_hex(p->dim), 0);
    lv_obj_set_style_text_color(s_clock, lv_color_hex(p->dim), 0);
    lv_obj_set_style_text_color(s_scale, lv_color_hex(p->dim), 0);
    lv_obj_set_style_text_color(s_scale, lv_color_hex(p->dim), LV_PART_INDICATOR);
    lv_obj_set_style_line_color(s_scale, lv_color_hex(p->dim), LV_PART_INDICATOR);
    lv_obj_set_style_line_color(s_scale, lv_color_hex(p->dim), LV_PART_ITEMS);
    lv_obj_set_style_arc_opa(s_scale, LV_OPA_TRANSP, LV_PART_MAIN);
    /* TODO(styles): the classic high-beam symbol as an image */
    lv_label_set_text(s_beam, p->lamp ? "" : "HI");
    lv_obj_set_size(s_beam, p->lamp ? 34 : LV_SIZE_CONTENT, p->lamp ? 14 : LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_beam, lv_color_hex(p->beam), 0);
    lv_obj_set_style_bg_opa(s_beam, p->lamp ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_color(s_beam, lv_color_hex(p->beam), 0);
    for (i = 0; i < 3; i++)
    {
        lv_obj_set_style_text_color(s_w[i].value, lv_color_hex(p->text), 0);
        lv_obj_set_style_text_color(s_w[i].name, lv_color_hex(p->dim), 0);
        lv_obj_set_style_arc_color(s_w[i].arc, lv_color_hex(p->track), LV_PART_MAIN);
        lv_obj_set_style_arc_color(s_w[i].arc, lv_color_hex(p->accent), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(s_w[i].bar, lv_color_hex(p->track), LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_w[i].bar, lv_color_hex(p->accent), LV_PART_INDICATOR);
    }
    for (i = 0; i < W_COUNT; i++)
        lv_obj_set_style_bg_color(s_warn[i], lv_color_hex(i <= W_OILT ? p->critical : p->caution), 0);
    lv_obj_invalidate(s_speed);
    memset(&s_tach_cfg, 0, sizeof s_tach_cfg); /* lay the tach out again */
}

static void refresh_widget(int i)
{
    widget_ui_t *u = &s_w[i];
    chan_info_t info;
    char text[24], line[40];
    float v = 0.0f, k = 0.0f;
    bool ok;

    app_lock();
    ok = app_widget(&g_app, i, &info, &v, text, sizeof text);
    app_unlock();
    if (ok && info.max > info.min)
        k = (v - info.min) / (info.max - info.min);
    k = k < 0.0f ? 0.0f : k > 1.0f ? 1.0f : k;
    snprintf(line, sizeof line, "%s%s%s", info.name, info.unit[0] ? " " : "", info.unit);
    if (info.style == BUS_STYLE_SYMBOL)
    {
        ui_text(u->value, !ok ? text : v != 0.0f ? "ON" : "");
        snprintf(line, sizeof line, "%s", info.name);
    }
    else
        ui_text(u->value, text);
    ui_text(u->name, line);
    ui_show(u->arc, info.style == BUS_STYLE_ARC_GAUGE);
    ui_show(u->bar, info.style == BUS_STYLE_BAR);
    lv_arc_set_value(u->arc, (int32_t)(1000.0f * k));
    lv_bar_set_value(u->bar, (int32_t)(1000.0f * k), LV_ANIM_OFF);
}

void dash_refresh(void)
{
    char speed[8] = "--", unit[12], clock[12] = "", gps[16], t[12];
    bool beam, rec, sd, fix, lit[W_COUNT], rpm_ok;
    uint8_t unread, sats;
    tach_cfg_t tach;
    float rpm = 0.0f;
    int i;

    app_lock();
    if (g_app.speed.valid)
    {
        int v = (int)(app_convert(&g_app.set, BUS_UNIT_SPEED, g_app.speed.shown, NULL, 0) + 0.5f);
        snprintf(speed, sizeof speed, "%d", v > 999 ? 999 : v);
    }
    app_convert(&g_app.set, BUS_UNIT_SPEED, 0.0f, unit, sizeof unit);
    if (g_app.gps.time_valid)
    {
        const gps_time_t l = gps_local(&g_app.gps.utc, g_app.set.tz_min, g_app.set.dst_us);
        if (g_app.set.clock24)
            snprintf(clock, sizeof clock, "%02u:%02u", l.hour, l.min);
        else
            snprintf(clock, sizeof clock, "%u:%02u", l.hour % 12u ? l.hour % 12u : 12u, l.min);
    }
    fix = g_app.speed.gps_ok;
    sats = g_app.gps.sats;
    rec = g_app.in.logging;
    sd = g_app.in.sd_ok;
    unread = g_app.notes.unread;
    beam = g_app.in.high_beam;
    for (i = 0; i < W_COUNT; i++)
        lit[i] = g_app.warn.w[i].state == WS_LIT;
    tach = g_app.set.tach;
    rpm_ok = app_read(&g_app, &tach.src, &rpm) == CH_OK;
    app_unlock();

    ui_digits_set(s_speed, speed);
    ui_text(s_unit, unit);
    ui_text(s_clock, clock);
    snprintf(gps, sizeof gps, LV_SYMBOL_GPS " %u", sats);
    ui_text(s_gps, gps);
    lv_obj_set_style_text_color(s_gps, lv_color_hex(fix ? ui_pal->dim : ui_pal->caution), 0);
    ui_text(s_rec, rec ? "REC" : sd ? "SD" : "NO SD");
    snprintf(t, sizeof t, LV_SYMBOL_BELL " %u", unread);
    ui_text(s_bell, t);
    ui_show(s_bell, unread > 0);
    ui_show(s_beam, beam);
    for (i = 0; i < W_COUNT; i++)
        ui_show(s_warn[i], lit[i]);
    for (i = 0; i < 3; i++)
        refresh_widget(i);
    refresh_tach(&tach, rpm_ok, rpm, now_ms());
}
