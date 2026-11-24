#include "app.h"

#include <stdarg.h>
#include <stdio.h>

#define MPH_TO_MS 0.44704
#define M_PER_MILE 1609.344
#define HB_DEBOUNCE_MS 50u
#define PWR_DEBOUNCE_MS 50u
#define ENGINE_RPM 400.0f
#define ENGINE_MS 2000u
#define COND_ON_MS 500u
#define COND_OFF_MS 2000u

static bool since(const app_t *a, uint32_t t, uint32_t ms) { return a->now - t >= ms; }

static void log_event(app_t *a, const char *text)
{
    if (a->hal->log)
        a->hal->log(a->hal->dev.ctx, text);
}

/* ---------------------------- notifications ----------------------------- */

void app_note(app_t *a, const char *fmt, ...)
{
    note_t *n = &a->notes.n[a->notes.head];
    va_list ap;
    memset(n, 0, sizeof *n);
    n->t = a->now;
    n->utc_valid = a->gps.time_valid;
    n->utc = a->gps.utc;
    va_start(ap, fmt);
    vsnprintf(n->text, sizeof n->text, fmt, ap);
    va_end(ap);
    a->notes.head = (uint8_t)((a->notes.head + 1u) % NOTE_MAX);
    if (a->notes.count < NOTE_MAX)
        a->notes.count++;
    if (a->notes.unread < NOTE_MAX)
        a->notes.unread++;
    a->notes.banner = true;
    a->notes.t_banner = a->now;
    log_event(a, n->text);
}

const note_t *app_note_at(const app_t *a, int i)
{
    if (i < 0 || i >= a->notes.count)
        return NULL;
    return &a->notes.n[(a->notes.head + 2u * NOTE_MAX - 1u - (unsigned)i) % NOTE_MAX];
}

void app_notes_read(app_t *a) { a->notes.unread = 0; }

void app_notes_clear(app_t *a) { memset(&a->notes, 0, sizeof a->notes); }

static const char *node_name(app_t *a, uint8_t node)
{
    const device_t *v = dev_find(&a->dev, node);
    return v && v->name[0] ? v->name : "Node";
}

static void on_dev_event(void *ctx, const dev_event_t *e)
{
    app_t *a = (app_t *)ctx;
    const char *name = node_name(a, e->node);
    switch (e->type)
    {
    case DEV_EV_NEW:
        app_note(a, "New device: %s (%u)", name, e->node);
        break;
    case DEV_EV_REPLACED:
        app_note(a, "%s (%u) replaced%s", name, e->node, e->value ? ": restore its calibration on Devices" : "");
        break;
    case DEV_EV_DUPLICATE:
        app_note(a, "Duplicate node ID %u: re-flash one device", e->node);
        break;
    case DEV_EV_CHANGED:
        app_note(a, "%s (%u) inputs updated", name, e->node);
        break;
    case DEV_EV_LOST:
        if (e->arg)
            app_note(a, "%s (%u) frame 0x%03X missing", name, e->node, (unsigned)e->arg);
        else
            app_note(a, "%s (%u) signal lost", name, e->node);
        break;
    case DEV_EV_BACK:
        app_note(a, "%s (%u) back", name, e->node);
        break;
    case DEV_EV_FOREIGN:
        if (e->param == FOREIGN_SELF)
            app_note(a, "Another device uses the dash's ID (5)");
        else if (e->param == FOREIGN_VERSION)
            app_note(a, "Node %u incompatible (v%d)", e->node, (int)e->value);
        else if (e->param == FOREIGN_NODE)
            app_note(a, "Node %u is not compliant", e->node);
        else
            app_note(a, "Unknown CAN source (0x%X)", (unsigned)e->arg);
        break;
    case DEV_EV_STATUS:
        switch (e->arg)
        {
        case DEV_ST_OKAY:
            app_note(a, "%s (%u) status: OKAY", name, e->node);
            break;
        case DEV_ST_ERROR:
            app_note(a, "%s (%u) status: ERROR 0x%04X", name, e->node, (unsigned)e->value);
            break;
        case DEV_ST_NO_RESPONSE:
            app_note(a, "%s (%u) status: NO RESPONSE", name, e->node);
            break;
        default:
            app_note(a, "%s (%u) status: not supported", name, e->node);
            break;
        }
        break;
    case DEV_EV_CFG:
    {
        static const char *const why[] = {"saved", "unknown setting", "value refused", "in use but NOT saved", "busy"};
        const char *t = e->arg <= BUS_CFG_BUSY      ? why[e->arg]
                        : e->arg == DEV_CFG_NO_ACK ? "no answer"
                                                   : "too many requests";
        app_note(a, "%s (%u) setting 0x%02X: %s", name, e->node, e->param, t);
        break;
    }
    case DEV_EV_PARAM:
        break; /* the Calibration page reads this through its own hook, when built */
    }
}

/* ---------------------------- inputs ------------------------------------ */

static bool debounce(app_t *a, int i, bool raw, uint32_t ms)
{
    if (!a->db[i].init)
    {
        a->db[i].init = true;
        a->db[i].raw = a->db[i].val = raw;
        a->db[i].t = a->now;
    }
    if (raw != a->db[i].raw)
    {
        a->db[i].raw = raw;
        a->db[i].t = a->now;
    }
    else if (raw != a->db[i].val && since(a, a->db[i].t, ms))
        a->db[i].val = raw;
    return a->db[i].val;
}

/* ---------------------------- speed ------------------------------------- */

static void step_speed(app_t *a)
{
    speed_t *s = &a->speed;
    const settings_t *c = &a->set;
    const gps_t *g = &a->gps;
    const speed_src_id_t primary = (speed_src_id_t)c->primary;
    const speed_src_id_t other = primary == SRC_GPS ? SRC_WHEEL : SRC_GPS;
    const speed_src_id_t was = s->active;
    bool p_ok, o_ok;
    float target;

    s->gps_ok = g->have_pvt && a->now - g->t_pvt < 300u && g->fix_type == 3u && g->fix_ok &&
                g->sats >= c->min_sats && g->s_acc_mph <= c->max_sacc_mph;
    s->gps_mph = s->gps_ok && g->mph >= 1.0f ? g->mph : 0.0f; /* below that it is noise */

    s->wheel_ok = dev_read(&a->dev, BUS_NODE_A, 0, &s->wheel_mph) == CH_OK;
    if (!s->wheel_ok)
        s->wheel_mph = 0.0f;
    else if ((dev_flags(&a->dev, BUS_NODE_A, 0) & BUS_FLAG_SIGNAL_LOST) && s->gps_ok && s->gps_mph > 5.0f)
        s->wheel_ok = false; /* moving, but no pulses */

    p_ok = primary == SRC_GPS ? s->gps_ok : s->wheel_ok;
    o_ok = c->fallback && (other == SRC_GPS ? s->gps_ok : s->wheel_ok);

    if (p_ok)
    {
        if (s->active == primary || s->active == SRC_NONE || !s->had_primary)
            s->active = primary;
        else if (!s->back_timing)
        {
            s->back_timing = true;
            s->t_back = a->now;
        }
        else if (since(a, s->t_back, 2000u) || !o_ok)
            s->active = primary;
        if (s->active == primary)
            s->back_timing = false;
        s->had_primary = true;
    }
    else
    {
        s->back_timing = false;
        s->active = o_ok ? other : SRC_NONE;
    }
    /* The wheel may be the one that dropped out while the primary is timing in. */
    if (s->active == other && !o_ok)
        s->active = p_ok ? primary : SRC_NONE;

    s->valid = s->active != SRC_NONE;
    s->mph = s->active == SRC_GPS ? s->gps_mph : s->active == SRC_WHEEL ? s->wheel_mph : 0.0f;

    target = s->mph;
    if (!s->valid)
        s->shown = 0.0f;
    else if (target == 0.0f)
        s->shown = 0.0f;
    else
        s->shown += 0.08f * (target - s->shown); /* ~120 ms at 10 ms steps */

    if (s->active != was && s->had_primary)
    {
        if (s->active == SRC_NONE)
            app_note(a, "No speed source");
        else if (s->active == primary)
            app_note(a, "Speed: back to %s", primary == SRC_GPS ? "GPS" : "wheel sensor");
        else
            app_note(a, "Speed: using %s", other == SRC_GPS ? "GPS" : "wheel sensor");
    }
}

/* ---------------------------- engine ------------------------------------ */

static void step_engine(app_t *a)
{
    engine_t *e = &a->engine;
    bool turning;
    e->rpm_ok = dev_read(&a->dev, BUS_NODE_ENGINE, 0, &e->rpm) == CH_OK;
    if (!e->rpm_ok)
        e->rpm = 0.0f;
    turning = e->rpm_ok && e->rpm > ENGINE_RPM;
    if (turning == e->running)
        e->edge_timing = false;
    else if (!e->edge_timing)
    {
        e->edge_timing = true;
        e->t_edge = a->now;
    }
    else if (since(a, e->t_edge, ENGINE_MS))
    {
        e->running = turning;
        e->edge_timing = false;
        log_event(a, turning ? "Engine running" : "Engine stopped");
    }
}

/* ---------------------------- meters ------------------------------------ */

static void save_meters(app_t *a)
{
    uint8_t b[2 + sizeof(meters_store_t)];
    b[0] = 1;
    b[1] = (uint8_t)sizeof(meters_store_t);
    memcpy(b + 2, &a->meters.s, sizeof a->meters.s);
    if (a->hal->dev.save(a->hal->dev.ctx, "meters", b, sizeof b))
        a->meters.dirty = false;
    a->meters.t_saved = a->now; /* after a failure, not again for a while */
    a->meters.saved_total_m = a->meters.s.total_m;
}

static void load_meters(app_t *a)
{
    uint8_t b[2 + sizeof(meters_store_t)];
    meters_store_t s;
    if (a->hal->dev.load(a->hal->dev.ctx, "meters", b, sizeof b) == sizeof b && b[0] == 1u &&
        b[1] == (uint8_t)sizeof s)
    {
        memcpy(&s, b + 2, sizeof s);
        if (s.total_m >= 0.0 && s.trip_a_m >= 0.0 && s.trip_b_m >= 0.0 && s.oil_m >= 0.0)
            a->meters.s = s;
    }
    a->meters.saved_total_m = a->meters.s.total_m;
    a->meters.t_saved = a->now;
}

static void step_meters(app_t *a, uint32_t dt)
{
    meters_t *m = &a->meters;
    if (dt > 1000u)
        dt = 1000u;
    if (a->speed.valid && a->speed.mph > 0.0f)
    {
        const double d = (double)a->speed.mph * MPH_TO_MS * (double)dt * 0.001;
        m->s.total_m += d;
        m->s.trip_a_m += d;
        m->s.trip_b_m += d;
        m->s.oil_m += d;
        m->trip_m += d;
        m->dirty = true;
    }
    if (a->engine.running && a->engine.rpm_ok)
    {
        m->s.run_ms += dt;
        m->s.oil_run_ms += dt;
        m->trip_run_ms += dt;
        m->dirty = true;
    }
    if (m->dirty && (m->s.total_m - m->saved_total_m >= 0.1 * M_PER_MILE || since(a, m->t_saved, 60000u)))
        save_meters(a);
}

void app_reset_trip(app_t *a, local_ch_t which)
{
    if (which == LC_TRIP_A)
        a->meters.s.trip_a_m = 0.0;
    else if (which == LC_TRIP_B)
        a->meters.s.trip_b_m = 0.0;
    else if (which == LC_TRIP_OIL)
    {
        a->meters.s.oil_m = 0.0;
        a->meters.s.oil_run_ms = 0;
        app_note(a, "Oil change reset");
    }
    else
        return;
    save_meters(a);
}

bool app_set_odometer(app_t *a, double miles)
{
    if (a->meters.s.total_set || !(miles >= 0.0 && miles < 1.0e6))
        return false;
    a->meters.s.total_m = miles * M_PER_MILE;
    a->meters.s.total_set = 1;
    save_meters(a);
    return true;
}

static double oil_left_miles(const app_t *a) { return (double)a->set.oil_miles - a->meters.s.oil_m / M_PER_MILE; }
static double oil_left_hours(const app_t *a) { return (double)a->set.oil_hours - (double)a->meters.s.oil_run_ms / 3600000.0; }

bool app_oil_due(const app_t *a)
{
    return (a->set.oil_by_distance && oil_left_miles(a) <= 0.0) || (a->set.oil_by_time && oil_left_hours(a) <= 0.0);
}

/* ---------------------------- warnings ---------------------------------- */

const char *app_warn_label(warn_id_t id)
{
    static const char *const t[W_COUNT] = {"OIL PRESS", "COOLANT", "OIL TEMP", "BATT", "FUEL", "OIL CHANGE", "CAN"};
    return id < W_COUNT ? t[id] : "";
}

void app_warn_text(app_t *a, warn_id_t id, char *out, size_t cap)
{
    const warn_cfg_t *c = &a->set.warn[id];
    chan_info_t info;
    char unit[BUS_UNIT_LABEL_LEN + 8];
    float v, thr;

    if (id == W_OILCHG)
    {
        snprintf(out, cap, "Oil change due.");
        return;
    }
    if (id == W_CAN)
    {
        snprintf(out, cap, "CAN problem. See Devices and Notifications for the details.");
        return;
    }
    if (!app_info(a, &c->src, &info))
    {
        snprintf(out, cap, "%s: source not found.", app_warn_label(id));
        return;
    }
    snprintf(unit, sizeof unit, "%s", info.unit);
    v = app_convert(&a->set, info.unit_type, a->warn.w[id].value, unit, sizeof unit);
    thr = app_convert(&a->set, info.unit_type, c->threshold, unit, sizeof unit);
    snprintf(out, cap, "%s: %s (%u) %s reads %.0f %s, threshold %.0f %s.", app_warn_label(id),
             c->src.node ? node_name(a, c->src.node) : "DASH", c->src.node, info.name, (double)v, unit, (double)thr, unit);
}

static void step_inhibit(app_t *a)
{
    warnings_t *w = &a->warn;
    const warn_cfg_t *c = &a->set.warn[W_OILP];
    float v;
    if (!a->engine.running)
    {
        w->inhibit = false;
        w->inhibit_done = false; /* runs again at the next start */
        return;
    }
    if (!w->inhibit && !w->inhibit_done)
    {
        if (!a->set.inhibit_on || a->set.inhibit_s == 0)
        {
            w->inhibit_done = true;
            return;
        }
        w->inhibit = true;
        w->t_inhibit = a->now;
        log_event(a, "Oil pressure inhibit started");
    }
    if (!w->inhibit)
        return;
    if (a->set.inhibit_early && app_read(a, &c->src, &v) == CH_OK && v > c->threshold)
    {
        w->inhibit = false;
        w->inhibit_done = true;
        w->w[W_OILP].cond = COND_FALSE; /* it is up: skip the usual clearing delay */
        log_event(a, "Oil pressure inhibit ended: pressure up");
    }
    else if (since(a, w->t_inhibit, 1000u * a->set.inhibit_s))
    {
        w->inhibit = false;
        w->inhibit_done = true;
        log_event(a, "Oil pressure inhibit ended: timed out");
    }
}

static cond_t raw_condition(app_t *a, warn_id_t id)
{
    const warn_cfg_t *c = &a->set.warn[id];
    float v;
    if (!c->enabled)
        return COND_UNKNOWN;
    if (id == W_CAN)
        return a->dev.armed ? (dev_can_light(&a->dev) ? COND_TRUE : COND_FALSE) : COND_UNKNOWN;
    if (id == W_OILCHG)
        return app_oil_due(a) ? COND_TRUE : COND_FALSE;
    if (app_read(a, &c->src, &v) != CH_OK)
        return COND_UNKNOWN;
    a->warn.w[id].value = v;
    if (id == W_OILP && !a->engine.running)
        return COND_UNKNOWN; /* no pressure is normal */
    switch (id)
    {
    case W_OILP:
    case W_BATT:
    case W_FUEL:
        return v < c->threshold ? COND_TRUE : COND_FALSE;
    default:
        return v > c->threshold ? COND_TRUE : COND_FALSE;
    }
}

static void store_acks(app_t *a)
{
    uint8_t mask = 0;
    int i;
    for (i = 0; i < W_COUNT; i++)
        if (a->warn.w[i].acked)
            mask |= (uint8_t)(1u << i);
    if (mask == a->warn.stored_acks)
        return;
    a->warn.stored_acks = mask;
    a->hal->dev.save(a->hal->dev.ctx, "acks", &mask, 1);
}

static void warn_event(app_t *a, warn_id_t id, const char *what)
{
    char t[48];
    snprintf(t, sizeof t, "Warning %s: %s", app_warn_label(id), what);
    log_event(a, t);
}

static void step_warning(app_t *a, warn_id_t id)
{
    warn_t *w = &a->warn.w[id];
    const cond_t raw = raw_condition(a, id);
    const warn_state_t was = w->state;
    /* CAN and OIL CHANGE have their own timing. */
    const bool instant = id == W_CAN || id == W_OILCHG;

    if (raw != w->raw)
    {
        w->raw = raw;
        w->t_raw = a->now;
    }
    if (raw == COND_UNKNOWN || instant)
        w->cond = raw; /* nothing known: the light goes out, CAN covers it */
    else if (raw == COND_TRUE ? since(a, w->t_raw, COND_ON_MS) : (w->cond != COND_TRUE || since(a, w->t_raw, COND_OFF_MS)))
        w->cond = raw;

    if (w->cond == COND_FALSE && w->acked)
    {
        w->acked = false; /* cleared: the next occurrence lights again */
        store_acks(a);
    }
    if (w->cond != COND_TRUE || (id == W_OILP && a->warn.inhibit))
        w->state = WS_OFF;
    else if (w->acked)
        w->state = WS_ACKED;
    else if (w->dismissed)
        w->state = WS_DISMISSED;
    else
        w->state = WS_LIT;

    if (w->state == WS_LIT && was != WS_LIT)
    {
        w->muted = false;
        w->alarm_on = true;
        w->t_alarm = a->now;
        warn_event(a, id, "lit");
    }
    else if (w->state == WS_OFF && was != WS_OFF)
        warn_event(a, id, "cleared");
}

void app_dismiss(app_t *a, warn_id_t id)
{
    if (a->warn.w[id].state != WS_LIT)
        return;
    a->warn.w[id].dismissed = true;
    a->warn.w[id].state = WS_DISMISSED;
    warn_event(a, id, "dismissed");
}

void app_acknowledge(app_t *a, warn_id_t id)
{
    if (a->warn.w[id].state == WS_OFF)
        return;
    a->warn.w[id].acked = true;
    a->warn.w[id].state = WS_ACKED;
    store_acks(a);
    warn_event(a, id, "acknowledged");
}

void app_mute(app_t *a)
{
    int i;
    for (i = 0; i < W_COUNT; i++)
        if (a->warn.w[i].state == WS_LIT && !a->warn.w[i].muted)
        {
            a->warn.w[i].muted = true;
            a->warn.w[i].alarm_on = false;
            a->warn.w[i].t_quiet = a->now;
            warn_event(a, (warn_id_t)i, "muted");
        }
}

/* Tone for a pattern, t ms into the alarm. Beeps repeat every 2 s. */
static uint16_t tone(uint8_t pattern, uint32_t t)
{
    const uint32_t p = t % 2000u;
    switch (pattern)
    {
    case ALARM_SINGLE:
        return p < 250u ? 2000u : 0u;
    case ALARM_DOUBLE:
        return p < 500u && p % 250u < 150u ? 2000u : 0u;
    case ALARM_TRIPLE:
        return p < 750u && p % 250u < 150u ? 2000u : 0u;
    case ALARM_CONTINUOUS:
        return 2000u;
    case ALARM_PULSING:
        return t % 400u < 200u ? 2000u : 0u;
    default: /* sweep 1 to 3 kHz each second */
        return (uint16_t)(1000u + 2u * (t % 1000u));
    }
}

static uint32_t pattern_length(uint8_t pattern)
{
    return pattern == ALARM_SINGLE ? 250u : pattern == ALARM_DOUBLE ? 400u : pattern == ALARM_TRIPLE ? 650u : 2000u;
}

static void step_alarm(app_t *a)
{
    int i;
    a->out.tone_hz = 0;
    a->out.volume = a->set.volume;
    for (i = 0; i < W_COUNT; i++) /* in order: critical ones come first */
    {
        warn_t *w = &a->warn.w[i];
        const warn_cfg_t *c = &a->set.warn[i];
        uint32_t t;
        if (w->state != WS_LIT || !c->alarm)
            continue;
        if (!w->alarm_on)
        {
            if (!c->repeat_min || !since(a, w->t_quiet, 60000u * c->repeat_min))
                continue;
            w->alarm_on = true;
            w->muted = false;
            w->t_alarm = a->now;
        }
        t = a->now - w->t_alarm;
        if ((c->duration_s == ALARM_ONCE && t >= pattern_length(c->pattern)) ||
            (c->duration_s != ALARM_ONCE && c->duration_s != ALARM_UNTIL_DISMISSED && t >= 1000u * c->duration_s))
        {
            w->alarm_on = false;
            w->t_quiet = a->now;
            continue;
        }
        if (a->out.tone_hz == 0)
            a->out.tone_hz = tone(c->pattern, t);
    }
}

static void step_warnings(app_t *a)
{
    int i;
    a->dev.warn_fault = false;
    for (i = 0; i < W_CAN; i++)
    {
        float v;
        const warn_cfg_t *c = &a->set.warn[i];
        if (c->enabled && i != W_OILCHG && c->src.node && dev_read(&a->dev, c->src.node, c->src.ch, &v) == CH_FAULT)
            a->dev.warn_fault = true;
    }
    step_inhibit(a);
    for (i = 0; i < W_COUNT; i++)
        step_warning(a, (warn_id_t)i);
    step_alarm(a);
}

/* ---------------------------- lighting ---------------------------------- */

static void step_lighting(app_t *a)
{
    lighting_t *l = &a->light;
    const settings_t *s = &a->set;
    bool night, dark;
    float lo, hi, target, step;

    if (a->in.lux_ok)
    {
        if (!l->have_lux || l->fault)
            l->lux = a->in.lux;
        else
            l->lux += 0.01f * (a->in.lux - l->lux); /* ~1 s at 10 ms steps */
        l->have_lux = true;
        l->fault = false;
        if (!l->known)
        {
            l->known = true; /* decide at once at power-up */
            l->night = l->lux < s->lux_night;
        }
        dark = l->night ? l->lux < s->lux_day : l->lux < s->lux_night;
        if (dark == l->night)
            l->timing = false;
        else if (!l->timing)
        {
            l->timing = true;
            l->t_cross = a->now;
        }
        else if (since(a, l->t_cross, 1000u * (dark ? s->night_delay_s : s->day_delay_s)))
        {
            l->night = dark;
            l->timing = false;
            log_event(a, dark ? "Lighting: night" : "Lighting: day");
        }
    }
    else if (!l->fault && since(a, a->t_boot, 2000u))
    {
        l->fault = true;
        l->timing = false;
        app_note(a, "Light sensor fault");
    }

    /* Headlights follow the sensor, whatever the display is forced to. */
    l->headlights = s->auto_lights && a->in.ign && (l->fault || (l->known && l->night));

    night = s->night_mode == NIGHT_NIGHT || (s->night_mode == NIGHT_AUTO && l->night);
    lo = night ? s->night_min : s->day_min;
    hi = night ? s->night_max : s->day_max;
    target = hi;
    if (s->follow_light && l->have_lux && !l->fault)
    {
        /* logarithmic: that is how brightness is seen */
        const float a0 = night ? 0.1f : s->lux_day, a1 = night ? s->lux_day : 10000.0f;
        float k = a1 > a0 ? (logf(l->lux < 0.01f ? 0.01f : l->lux) - logf(a0)) / (logf(a1) - logf(a0)) : 1.0f;
        k = k < 0.0f ? 0.0f : k > 1.0f ? 1.0f : k;
        target = lo + (hi - lo) * k;
    }
    step = 100.0f * APP_STEP_MS / 2000.0f; /* full range in 2 s */
    if (!l->have_level)
    {
        l->level = target;
        l->have_level = true;
    }
    else if (l->level < target)
        l->level = l->level + step < target ? l->level + step : target;
    else
        l->level = l->level - step > target ? l->level - step : target;

    a->out.night = night;
    a->out.brightness = (uint8_t)(l->level + 0.5f);
    a->out.headlights = l->headlights;
}

/* ---------------------------- calibration ------------------------------- */

void app_cal_start(app_t *a)
{
    memset(&a->cal, 0, sizeof a->cal);
    a->cal.state = CAL_WAITING;
}

void app_cal_stop(app_t *a) { a->cal.state = CAL_IDLE; }

bool app_cal_apply(app_t *a)
{
    if (a->cal.state != CAL_READY)
        return false;
    a->cal.state = CAL_IDLE;
    return dev_cfg_set(&a->dev, BUS_NODE_A, BUS_PARAM_K_SENSOR, a->cal.k_milli);
}

/* Steady cruise for 10 s: mean VR frequency over mean GPS speed. */
static void step_cal(app_t *a)
{
    cal_t *c = &a->cal;
    float hz;
    bool ok;
    if (c->state != CAL_WAITING && c->state != CAL_MEASURING)
        return;
    ok = a->speed.gps_ok && a->speed.gps_mph >= 20.0f && dev_read(&a->dev, BUS_NODE_A, 1, &hz) == CH_OK && hz > 1.0f;
    if (ok && c->state == CAL_MEASURING && fabsf(a->speed.gps_mph - c->ref_mph) > 1.5f)
        c->state = CAL_WAITING; /* not steady: start over */
    if (!ok)
    {
        c->state = CAL_WAITING;
        return;
    }
    if (c->state == CAL_WAITING)
    {
        c->state = CAL_MEASURING;
        c->t_start = a->now;
        c->ref_mph = a->speed.gps_mph;
        c->sum_hz = c->sum_mph = 0.0;
        c->n = 0;
    }
    c->sum_hz += hz;
    c->sum_mph += a->speed.gps_mph;
    c->n++;
    if (since(a, c->t_start, 10000u))
    {
        const double k = c->sum_hz / c->sum_mph * 1000.0;
        if (k >= 500.0 && k <= 50000.0)
        {
            c->k_milli = (int32_t)(k + 0.5);
            c->state = CAL_READY;
        }
        else
            c->state = CAL_WAITING;
    }
}

/* ---------------------------- channels ---------------------------------- */

static const struct
{
    const char *name;
    uint8_t unit_type;
    const char *unit;
    float min, max;
} LOCAL[LC_COUNT] = {
    {"GPS Speed", BUS_UNIT_SPEED, "mph", 0, 160},
    {"Wheel Speed", BUS_UNIT_SPEED, "mph", 0, 160},
    {"Speed", BUS_UNIT_SPEED, "mph", 0, 160},
    {"Speed Src", BUS_UNIT_NONE, "", 0, 2},
    {"Satellites", BUS_UNIT_NONE, "", 0, 40},
    {"GPS Fix", BUS_UNIT_NONE, "", 0, 5},
    {"Latitude", BUS_UNIT_NONE, "deg", -90, 90},
    {"Longitude", BUS_UNIT_NONE, "deg", -180, 180},
    {"Altitude", BUS_UNIT_NONE, "m", -100, 4000},
    {"Heading", BUS_UNIT_NONE, "deg", 0, 360},
    {"PDOP", BUS_UNIT_NONE, "", 0, 20},
    {"High Beam", BUS_UNIT_NONE, "", 0, 1},
    {"Light", BUS_UNIT_NONE, "lx", 0, 10000},
    {"Trip A", BUS_UNIT_DISTANCE, "mi", 0, 1000},
    {"Trip B", BUS_UNIT_DISTANCE, "mi", 0, 1000},
    {"Oil Trip", BUS_UNIT_DISTANCE, "mi", 0, 10000},
    {"This Trip", BUS_UNIT_DISTANCE, "mi", 0, 1000},
    {"Odometer", BUS_UNIT_DISTANCE, "mi", 0, 500000},
    {"Run Time", BUS_UNIT_TIME, "s", 0, 36000},
    {"Total Run", BUS_UNIT_TIME, "s", 0, 36000000},
    {"Oil Dist", BUS_UNIT_DISTANCE, "mi", 0, 10000},
    {"Oil Time", BUS_UNIT_TIME, "s", 0, 1000000},
    {"Battery In", BUS_UNIT_VOLTAGE, "V", 10, 16},
    {"ACC", BUS_UNIT_NONE, "", 0, 1},
    {"IGN", BUS_UNIT_NONE, "", 0, 1},
};

static ch_result_t read_local(app_t *a, uint8_t ch, float *out)
{
    const meters_t *m = &a->meters;
    const bool gps = a->gps.have_pvt && a->now - a->gps.t_pvt < 2000u;
    float v = 0.0f;
    bool ok = true;
    switch (ch)
    {
    case LC_GPS_SPEED:
        v = a->speed.gps_mph;
        ok = a->speed.gps_ok;
        break;
    case LC_WHEEL_SPEED:
        v = a->speed.wheel_mph;
        ok = a->speed.wheel_ok;
        break;
    case LC_SPEED:
        v = a->speed.shown;
        ok = a->speed.valid;
        break;
    case LC_SOURCE:
        v = (float)a->speed.active;
        break;
    case LC_SATS:
        v = a->gps.sats;
        ok = gps;
        break;
    case LC_FIX:
        v = a->gps.fix_type;
        ok = gps;
        break;
    case LC_LAT:
        v = (float)a->gps.lat;
        ok = gps && a->gps.fix_ok;
        break;
    case LC_LON:
        v = (float)a->gps.lon;
        ok = gps && a->gps.fix_ok;
        break;
    case LC_ALT:
        v = a->gps.alt_m;
        ok = gps && a->gps.fix_ok;
        break;
    case LC_HEADING:
        v = a->gps.heading;
        ok = gps && a->gps.fix_ok;
        break;
    case LC_PDOP:
        v = a->gps.pdop;
        ok = gps;
        break;
    case LC_HIGH_BEAM:
        v = a->in.high_beam;
        break;
    case LC_LUX:
        v = a->light.lux;
        ok = a->light.have_lux && !a->light.fault;
        break;
    case LC_TRIP_A:
        v = (float)(m->s.trip_a_m / M_PER_MILE);
        break;
    case LC_TRIP_B:
        v = (float)(m->s.trip_b_m / M_PER_MILE);
        break;
    case LC_TRIP_OIL:
        v = (float)(m->s.oil_m / M_PER_MILE);
        break;
    case LC_TRIP_NOW:
        v = (float)(m->trip_m / M_PER_MILE);
        break;
    case LC_TOTAL:
        v = (float)(m->s.total_m / M_PER_MILE);
        break;
    case LC_RUN_NOW:
        v = (float)((double)m->trip_run_ms * 0.001);
        break;
    case LC_RUN_TOTAL:
        v = (float)((double)m->s.run_ms * 0.001);
        break;
    case LC_OIL_LEFT_DIST:
        v = (float)oil_left_miles(a);
        ok = a->set.oil_by_distance;
        break;
    case LC_OIL_LEFT_TIME:
        v = (float)(oil_left_hours(a) * 3600.0);
        ok = a->set.oil_by_time;
        break;
    case LC_BATT_IN:
        v = a->in.batt_v;
        ok = !isnan(v);
        break;
    case LC_ACC:
        v = a->in.acc;
        break;
    case LC_IGN:
        v = a->in.ign;
        break;
    default:
        return CH_NONE;
    }
    if (!ok)
        return CH_STALE;
    *out = v;
    return CH_OK;
}

ch_result_t app_read(app_t *a, const chan_ref_t *r, float *out)
{
    chan_info_t info;
    if (!app_info(a, r, &info))
        return CH_NONE;
    return r->node == 0 ? read_local(a, r->ch, out) : dev_read(&a->dev, r->node, r->ch, out);
}

bool app_info(app_t *a, const chan_ref_t *r, chan_info_t *o)
{
    const device_t *v;
    const bus_desc_t *c;
    memset(o, 0, sizeof *o);
    if (r->node == 0)
    {
        if (r->ch >= LC_COUNT)
            return false;
        snprintf(o->name, sizeof o->name, "%s", LOCAL[r->ch].name);
        snprintf(o->unit, sizeof o->unit, "%s", LOCAL[r->ch].unit);
        o->unit_type = LOCAL[r->ch].unit_type;
        o->min = LOCAL[r->ch].min;
        o->max = LOCAL[r->ch].max;
        o->style = r->ch == LC_HIGH_BEAM || r->ch == LC_ACC || r->ch == LC_IGN ? BUS_STYLE_SYMBOL : BUS_STYLE_NUMBER;
        return true;
    }
    v = dev_find(&a->dev, r->node);
    c = v ? dev_channel(v, r->ch) : NULL;
    if (!c || (r->name[0] && strcmp(r->name, c->name) != 0))
        return false;
    memcpy(o->name, c->name, sizeof o->name);
    memcpy(o->unit, c->unit_label, sizeof o->unit);
    o->unit_type = c->unit_type;
    o->min = c->min;
    o->max = c->max;
    o->style = c->style;
    return true;
}

bool app_next_channel(app_t *a, chan_ref_t *r)
{
    unsigned i = 0, ch = 0;
    chan_info_t info;
    if (r->node == 0xFFu || (r->node == 0 && r->ch + 1u < LC_COUNT))
    {
        const uint8_t next = r->node == 0 ? (uint8_t)(r->ch + 1u) : 0u;
        memset(r, 0, sizeof *r);
        r->ch = next;
        snprintf(r->name, sizeof r->name, "%s", LOCAL[next].name);
        return true;
    }
    if (r->node == 0)
        ; /* on to the first device */
    else
    {
        while (i < a->dev.n_dev && a->dev.dev[i].node != r->node)
            i++;
        if (i >= a->dev.n_dev)
            return false;
        while (ch < a->dev.dev[i].n_ch && a->dev.dev[i].ch[ch].channel_id != r->ch)
            ch++;
        ch++;
    }
    for (; i < a->dev.n_dev; i++, ch = 0)
        for (; ch < a->dev.dev[i].n_ch; ch++)
            if (a->dev.dev[i].ch_ok[ch])
            {
                r->node = a->dev.dev[i].node;
                r->ch = a->dev.dev[i].ch[ch].channel_id;
                r->name[0] = '\0';
                if (app_info(a, r, &info))
                    memcpy(r->name, info.name, sizeof r->name);
                return true;
            }
    return false;
}

float app_convert(const settings_t *s, uint8_t unit_type, float v, char *label, size_t cap)
{
    const char *l = NULL;
    switch (unit_type)
    {
    case BUS_UNIT_SPEED:
        if (s->km)
            v *= 1.609344f;
        l = s->km ? "km/h" : "mph";
        break;
    case BUS_UNIT_DISTANCE:
        if (s->km)
            v *= 1.609344f;
        l = s->km ? "km" : "mi";
        break;
    case BUS_UNIT_TEMP:
        if (s->fahrenheit)
            v = v * 1.8f + 32.0f;
        l = s->fahrenheit ? "\xC2\xB0"
                            "F"
                          : "\xC2\xB0"
                            "C";
        break;
    case BUS_UNIT_PRESSURE:
        if (s->psi)
            v *= 0.1450377f;
        l = s->psi ? "psi" : "kPa";
        break;
    default:
        break;
    }
    if (l && label && cap)
        snprintf(label, cap, "%s", l);
    return v;
}

static void format_value(const chan_info_t *i, float v, char *out, size_t cap)
{
    if (i->unit_type == BUS_UNIT_TIME)
    {
        const bool neg = v < 0.0f;
        const uint32_t s = (uint32_t)(neg ? -v : v);
        snprintf(out, cap, "%s%u:%02u", neg ? "-" : "", (unsigned)(s / 3600u), (unsigned)(s / 60u % 60u));
    }
    else if (i->unit_type == BUS_UNIT_DISTANCE || i->unit_type == BUS_UNIT_VOLTAGE)
        snprintf(out, cap, "%.1f", (double)v);
    else if (fabsf(i->max - i->min) < 20.0f && i->style != BUS_STYLE_SYMBOL)
        snprintf(out, cap, "%.1f", (double)v);
    else
        snprintf(out, cap, "%.0f", (double)v);
}

bool app_widget(app_t *a, int slot, chan_info_t *info, float *value, char *text, size_t cap)
{
    const widget_cfg_t *w = &a->set.widget[slot];
    char unit[BUS_UNIT_LABEL_LEN + 1];
    float v, lo, hi;
    ch_result_t r;
    bool custom_unit;

    if (!app_info(a, &w->src, info))
    {
        snprintf(info->name, sizeof info->name, "%s", w->src.name);
        snprintf(text, cap, "?");
        return false;
    }
    custom_unit = (w->overrides & WIDGET_OVR_UNIT) != 0u;
    snprintf(unit, sizeof unit, "%s", info->unit);
    lo = app_convert(&a->set, info->unit_type, info->min, unit, sizeof unit);
    hi = app_convert(&a->set, info->unit_type, info->max, unit, sizeof unit);
    if (w->overrides & WIDGET_OVR_RANGE) /* entered in the user's units */
    {
        lo = w->min;
        hi = w->max;
    }
    if (w->overrides & WIDGET_OVR_STYLE)
        info->style = w->style;
    if (w->overrides & WIDGET_OVR_NAME)
        snprintf(info->name, sizeof info->name, "%s", w->name);
    r = app_read(a, &w->src, &v);
    if (r != CH_OK)
    {
        info->min = lo;
        info->max = hi;
        snprintf(info->unit, sizeof info->unit, "%s", custom_unit ? w->unit : unit);
        snprintf(text, cap, "--");
        return false;
    }
    v = app_convert(&a->set, info->unit_type, v, unit, sizeof unit);
    info->min = lo;
    info->max = hi;
    snprintf(info->unit, sizeof info->unit, "%s", custom_unit ? w->unit : unit);
    *value = v;
    format_value(info, v, text, cap);
    return true;
}

void app_widget_restore(app_t *a, int slot)
{
    a->set.widget[slot].overrides = 0;
    app_settings_changed(a);
}

/* ---------------------------- settings ---------------------------------- */

static void save_settings(app_t *a)
{
    static uint8_t buf[sizeof(settings_t) + 8];
    const size_t n = settings_pack(&a->set, buf, sizeof buf);
    if (n)
        a->hal->dev.save(a->hal->dev.ctx, "settings", buf, n);
    a->save_settings = false;
}

void app_settings_changed(app_t *a)
{
    settings_sanitize(&a->set);
    a->dev.grace_ms = 1000u * a->set.grace_s;
    a->save_settings = true;
    a->t_settings = a->now;
}

void app_save(app_t *a)
{
    if (a->meters.dirty)
        save_meters(a);
    if (a->save_settings)
        save_settings(a);
}

/* ---------------------------- power ------------------------------------- */

static void step_power(app_t *a)
{
    if (a->in.power_low && !a->saved_low)
    {
        a->saved_low = true;
        app_save(a); /* battery going away: save now */
        log_event(a, "Power low");
    }
    else if (!a->in.power_low)
        a->saved_low = false;

    /* IGN keeps it awake too; ACC alone drops out while cranking. */
    if (a->in.acc || a->in.ign)
    {
        a->acc_timing = false;
        a->out.shutdown = false;
    }
    else if (!a->acc_timing)
    {
        a->acc_timing = true;
        a->t_acc_off = a->now;
    }
    else if (since(a, a->t_acc_off, 1000u * a->set.acc_off_s) && !a->out.shutdown)
    {
        app_save(a);
        a->out.shutdown = true;
        log_event(a, "Shutdown");
    }
}

/* ---------------------------- top level --------------------------------- */

static bool fwd_send(void *c, uint16_t id, const uint8_t *d, uint8_t n)
{
    const dev_hal_t *h = &((app_t *)c)->hal->dev;
    return h->send(h->ctx, id, d, n);
}
static bool fwd_save(void *c, const char *key, const void *b, size_t n)
{
    const dev_hal_t *h = &((app_t *)c)->hal->dev;
    return h->save(h->ctx, key, b, n);
}
static size_t fwd_load(void *c, const char *key, void *b, size_t n)
{
    const dev_hal_t *h = &((app_t *)c)->hal->dev;
    return h->load(h->ctx, key, b, n);
}
static void fwd_erase(void *c, const char *key)
{
    const dev_hal_t *h = &((app_t *)c)->hal->dev;
    h->erase(h->ctx, key);
}

void app_init(app_t *a, const app_hal_t *hal, uint32_t now)
{
    static uint8_t buf[sizeof(settings_t) + 8];
    uint8_t mask = 0;
    size_t n;
    int i;

    memset(a, 0, sizeof *a);
    a->hal = hal;
    a->now = a->t_boot = now;
    a->speed.active = SRC_NONE;
    /* Events need the app_t, so it is the context; the rest is passed on. */
    a->dev_hal.ctx = a;
    a->dev_hal.send = fwd_send;
    a->dev_hal.save = fwd_save;
    a->dev_hal.load = fwd_load;
    a->dev_hal.erase = fwd_erase;
    a->dev_hal.event = on_dev_event;
    n = hal->dev.load(hal->dev.ctx, "settings", buf, sizeof buf);
    if (n)
        settings_unpack(&a->set, buf, n);
    else
        settings_defaults(&a->set);
    gps_init(&a->gps);
    dev_init(&a->dev, &a->dev_hal, now);
    a->dev.grace_ms = 1000u * a->set.grace_s;
    load_meters(a);
    if (hal->dev.load(hal->dev.ctx, "acks", &mask, 1) == 1u)
        for (i = 0; i < W_COUNT; i++)
            a->warn.w[i].acked = (mask >> i) & 1u;
    a->warn.stored_acks = mask;
}

void app_step(app_t *a, const inputs_t *in, uint32_t now)
{
    const uint32_t dt = now - a->now;
    a->now = now;
    a->in = *in;
    a->in.ign = debounce(a, 0, in->ign, PWR_DEBOUNCE_MS);
    a->in.acc = debounce(a, 1, in->acc, PWR_DEBOUNCE_MS);
    a->in.high_beam = debounce(a, 2, in->high_beam, HB_DEBOUNCE_MS);

    dev_poll(&a->dev, a->in.ign, a->in.acc, now);
    step_speed(a);
    step_engine(a);
    step_meters(a, dt);
    step_warnings(a);
    step_lighting(a);
    step_cal(a);
    step_power(a);

    if (a->notes.banner && since(a, a->notes.t_banner, 4000u))
        a->notes.banner = false;
    if (a->save_settings && since(a, a->t_settings, 1000u))
        save_settings(a);
}
