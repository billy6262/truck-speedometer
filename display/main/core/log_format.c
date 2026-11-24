#include "log_format.h"

#include <stdio.h>

void log_layout(app_t *a, log_layout_t *l)
{
    chan_ref_t r;
    l->n = 0;
    r.node = 0xFF;
    while (l->n < LOG_MAX_CHANNELS && app_next_channel(a, &r))
        l->ch[l->n++] = r;
}

bool log_layout_same(app_t *a, const log_layout_t *l)
{
    chan_ref_t r;
    uint16_t n = 0;
    r.node = 0xFF;
    while (n < LOG_MAX_CHANNELS && app_next_channel(a, &r))
    {
        if (n >= l->n || l->ch[n].node != r.node || l->ch[n].ch != r.ch || strcmp(l->ch[n].name, r.name) != 0)
            return false;
        n++;
    }
    return n == l->n;
}

void log_sample(app_t *a, const log_layout_t *l, uint64_t uptime_us, log_row_t *r)
{
    uint16_t i;
    int w;
    r->uptime_us = uptime_us;
    r->flags = (a->in.ign ? LF_IGN : 0u) | (a->in.acc ? LF_ACC : 0u) | (a->in.high_beam ? LF_HIGH_BEAM : 0u) |
               (a->out.night ? LF_NIGHT : 0u) | (a->out.headlights ? LF_HEADLIGHTS : 0u) |
               (a->engine.running ? LF_ENGINE : 0u) | ((uint32_t)a->speed.active << LF_SRC_SHIFT);
    for (w = 0; w < W_COUNT; w++)
    {
        if (a->warn.w[w].cond == COND_TRUE)
            r->flags |= 1u << (LF_WARN_SHIFT + (unsigned)w);
        if (a->warn.w[w].state == WS_LIT)
            r->flags |= 1u << (LF_LIT_SHIFT + (unsigned)w);
    }
    r->lat = a->gps.have_pvt && a->gps.fix_ok ? a->gps.lat : (double)NAN;
    r->lon = a->gps.have_pvt && a->gps.fix_ok ? a->gps.lon : (double)NAN;
    r->total_m = a->meters.s.total_m;
    for (i = 0; i < l->n; i++)
        if (app_read(a, &l->ch[i], &r->v[i]) != CH_OK)
            r->v[i] = NAN;
}

size_t log_bin_header(const log_layout_t *l, uint8_t *buf, size_t cap)
{
    const size_t need = 6u + 14u * l->n;
    uint16_t i;
    if (cap < need)
        return 0;
    memcpy(buf, "SPD2", 4);
    memcpy(buf + 4, &l->n, 2);
    for (i = 0; i < l->n; i++)
    {
        uint8_t *p = buf + 6u + 14u * i;
        p[0] = l->ch[i].node;
        p[1] = l->ch[i].ch;
        memset(p + 2, 0, 12);
        memcpy(p + 2, l->ch[i].name, strlen(l->ch[i].name));
    }
    return need;
}

size_t log_bin_row(const log_layout_t *l, const log_row_t *r, uint8_t *buf, size_t cap)
{
    const size_t need = 36u + 4u * l->n;
    if (cap < need)
        return 0;
    memcpy(buf, &r->uptime_us, 8);
    memcpy(buf + 8, &r->flags, 4);
    memcpy(buf + 12, &r->lat, 8);
    memcpy(buf + 20, &r->lon, 8);
    memcpy(buf + 28, &r->total_m, 8);
    memcpy(buf + 36, r->v, 4u * l->n);
    return need;
}

/* snprintf that can't run past the end. */
#define PUT(...)                                                   \
    do                                                             \
    {                                                              \
        const int k = snprintf(buf + n, cap - n, __VA_ARGS__);     \
        if (k < 0 || (size_t)k >= cap - n)                         \
            return 0;                                              \
        n += (size_t)k;                                            \
    } while (0)

size_t log_csv_header(const log_layout_t *l, char *buf, size_t cap)
{
    size_t n = 0;
    uint16_t i;
    PUT("uptime_s,flags,lat,lon,total_m");
    for (i = 0; i < l->n; i++)
    {
        if (l->ch[i].node)
            PUT(",%u:%s", l->ch[i].node, l->ch[i].name);
        else
            PUT(",%s", l->ch[i].name);
    }
    PUT("\n");
    return n;
}

size_t log_csv_row(const log_layout_t *l, const log_row_t *r, char *buf, size_t cap)
{
    size_t n = 0;
    uint16_t i;
    PUT("%.3f,0x%08X,", (double)r->uptime_us * 1e-6, (unsigned)r->flags);
    if (isnan(r->lat))
        PUT(",,");
    else
        PUT("%.7f,%.7f,", r->lat, r->lon);
    PUT("%.1f", r->total_m);
    for (i = 0; i < l->n; i++)
    {
        if (isnan(r->v[i]))
            PUT(",");
        else
            PUT(",%.7g", (double)r->v[i]);
    }
    PUT("\n");
    return n;
}

size_t log_gpx_point(const app_t *a, char *buf, size_t cap)
{
    const gps_t *g = &a->gps;
    size_t n = 0;
    if (!g->have_pvt || !g->fix_ok || g->fix_type < 2u || a->now - g->t_pvt > 2000u || !g->time_valid)
        return 0;
    PUT("<trkpt lat=\"%.7f\" lon=\"%.7f\"><ele>%.1f</ele><time>%04u-%02u-%02uT%02u:%02u:%02uZ</time>"
        "<extensions><speed>%.2f</speed></extensions></trkpt>\n",
        g->lat, g->lon, (double)g->alt_m, g->utc.year, g->utc.month, g->utc.day, g->utc.hour, g->utc.min, g->utc.sec,
        (double)g->mph * 0.44704);
    return n;
}
