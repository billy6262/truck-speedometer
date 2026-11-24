#include "gps.h"

#include <string.h>

#define MM_S_TO_MPH 0.00223693629f

void gps_init(gps_t *g) { memset(g, 0, sizeof *g); }

static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int32_t i32(const uint8_t *p)
{
    const uint32_t u = u32(p);
    int32_t v;
    memcpy(&v, &u, 4);
    return v;
}

static void on_pvt(gps_t *g, const uint8_t *p, uint32_t now)
{
    g->have_pvt = true;
    g->t_pvt = now;
    g->utc.year = u16(p + 4);
    g->utc.month = p[6];
    g->utc.day = p[7];
    g->utc.hour = p[8];
    g->utc.min = p[9];
    g->utc.sec = p[10];
    g->time_valid = (p[11] & 0x03u) == 0x03u && g->utc.year >= 2024u; /* date and time */
    g->fix_type = p[20];
    g->fix_ok = (p[21] & 0x01u) != 0u;
    g->sats = p[23];
    g->lon = i32(p + 24) * 1e-7;
    g->lat = i32(p + 28) * 1e-7;
    g->alt_m = (float)i32(p + 36) * 0.001f;
    g->h_acc_m = (float)u32(p + 40) * 0.001f;
    g->v_acc_m = (float)u32(p + 44) * 0.001f;
    g->mph = (float)i32(p + 60) * MM_S_TO_MPH;
    g->heading = (float)i32(p + 64) * 1e-5f;
    g->s_acc_mph = (float)u32(p + 68) * MM_S_TO_MPH;
    g->pdop = (float)u16(p + 76) * 0.01f;
}

/* Satellites tracked. Per-signal (L5) detail needs NAV-SIG. */
static void on_sat(gps_t *g, const uint8_t *p, uint16_t len)
{
    uint16_t i;
    const uint8_t n = p[5];
    uint8_t seen = 0;
    for (i = 0; i < n && 8u + 12u * (i + 1u) <= len; i++)
        if (p[8u + 12u * i + 2u] > 0u) /* C/N0 */
            seen++;
    g->sats_seen = seen;
}

static void on_sig(gps_t *g, const uint8_t *p, uint16_t len)
{
    uint16_t i;
    const uint8_t n = p[5];
    uint8_t l5 = 0;
    for (i = 0; i < n && 8u + 16u * (i + 1u) <= len; i++)
    {
        const uint8_t *s = p + 8u + 16u * i;
        const uint8_t gnss = s[0], sig = s[2];
        const bool is_l5 = (gnss == 0u && (sig == 6u || sig == 7u)) || /* GPS L5 I/Q      */
                           (gnss == 2u && (sig == 3u || sig == 4u)) || /* Galileo E5a I/Q */
                           (gnss == 3u && (sig == 7u || sig == 8u));   /* BeiDou B2a      */
        if (is_l5 && s[6] > 0u)
            l5++;
    }
    g->sats_l5 = l5;
}

static void on_frame(gps_t *g, uint32_t now)
{
    g->frames++;
    if (g->cls == 0x01u && g->id == 0x07u && g->len >= 92u)
        on_pvt(g, g->buf, now);
    else if (g->cls == 0x01u && g->id == 0x35u && g->len >= 8u)
        on_sat(g, g->buf, g->len);
    else if (g->cls == 0x01u && g->id == 0x43u && g->len >= 8u)
        on_sig(g, g->buf, g->len);
    else if (g->cls == 0x05u && g->id == 0x01u)
        g->acks++;
    else if (g->cls == 0x05u && g->id == 0x00u)
        g->naks++;
}

static void ck(gps_t *g, uint8_t b)
{
    g->ck_a = (uint8_t)(g->ck_a + b);
    g->ck_b = (uint8_t)(g->ck_b + g->ck_a);
}

void gps_feed(gps_t *g, const uint8_t *data, size_t n, uint32_t now)
{
    while (n--)
    {
        const uint8_t b = *data++;
        switch (g->state)
        {
        case 0:
            g->state = b == 0xB5u ? 1u : 0u;
            break;
        case 1:
            g->state = b == 0x62u ? 2u : (b == 0xB5u ? 1u : 0u);
            g->ck_a = g->ck_b = 0;
            break;
        case 2:
            g->cls = b;
            ck(g, b);
            g->state = 3;
            break;
        case 3:
            g->id = b;
            ck(g, b);
            g->state = 4;
            break;
        case 4:
            g->len = b;
            ck(g, b);
            g->state = 5;
            break;
        case 5:
            g->len = (uint16_t)(g->len | b << 8);
            ck(g, b);
            g->pos = 0;
            if (g->len > GPS_MAX_PAYLOAD)
            {
                g->bad++;
                g->state = 0;
            }
            else
                g->state = g->len ? 6u : 7u;
            break;
        case 6:
            g->buf[g->pos++] = b;
            ck(g, b);
            if (g->pos >= g->len)
                g->state = 7;
            break;
        case 7:
            if (b == g->ck_a)
                g->state = 8;
            else
            {
                g->bad++;
                g->state = b == 0xB5u ? 1u : 0u;
            }
            break;
        default:
            g->state = 0;
            if (b == g->ck_b)
                on_frame(g, now);
            else
                g->bad++;
            break;
        }
    }
}

size_t gps_frame(uint8_t *out, size_t cap, uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t len)
{
    uint8_t a = 0, b = 0;
    size_t i;
    if (cap < (size_t)len + 8u)
        return 0;
    out[0] = 0xB5;
    out[1] = 0x62;
    out[2] = cls;
    out[3] = id;
    out[4] = (uint8_t)len;
    out[5] = (uint8_t)(len >> 8);
    memcpy(out + 6, payload, len);
    for (i = 2; i < 6u + len; i++)
    {
        a = (uint8_t)(a + out[i]);
        b = (uint8_t)(b + a);
    }
    out[6u + len] = a;
    out[7u + len] = b;
    return (size_t)len + 8u;
}

typedef struct
{
    uint32_t key;
    uint32_t value;
} kv_t;

#define LAYERS 0x03u /* RAM + BBR */

/* Value size is in the key: bits 30..28 (1 = bit, 2 = byte, 3 = 2 bytes, 4 = 4 bytes). */
static size_t valset(uint8_t *out, size_t cap, uint8_t layers, const kv_t *kv, int n)
{
    static const uint8_t size[] = {0, 1, 1, 2, 4};
    uint8_t p[128] = {1, 0, 0, 0}; /* version 1, no transaction */
    size_t len = 4;
    int i;
    p[1] = layers;
    for (i = 0; i < n; i++)
    {
        const uint8_t s = size[(kv[i].key >> 28) & 7u];
        uint8_t k;
        for (k = 0; k < 4u; k++)
            p[len++] = (uint8_t)(kv[i].key >> (8u * k));
        for (k = 0; k < s; k++)
            p[len++] = (uint8_t)(kv[i].value >> (8u * k));
    }
    return gps_frame(out, cap, 0x06, 0x8A, p, (uint16_t)len);
}

size_t gps_config(int index, uint8_t *out, size_t cap)
{
    static const kv_t baud[] = {{0x40520001u, GPS_BAUD}};
    static const kv_t msgs[] = {
        {0x10740001u, 1}, /* UART1 out: UBX     */
        {0x10740002u, 0}, /* UART1 out: no NMEA */
        {0x20910007u, 1}, /* NAV-PVT every epoch */
        {0x20910016u, 5}, /* NAV-SAT, 2 Hz       */
        {0x20910346u, 5}, /* NAV-SIG, 2 Hz (L5 status) */
        {0x30210001u, 100}, /* 100 ms = 10 Hz   */
        {0x20110021u, 4},   /* automotive       */
    };
    static const kv_t l5[] = {
        {0x10310004u, 1}, /* GPS L5     */
        {0x1031000Au, 1}, /* Galileo E5a */
        {0x10310028u, 1}, /* BeiDou B2a */
    };
    /* Use L5 although flagged unhealthy (integration manual 2.1.4). RAM only: it
     * applies at once there, without a reset. */
    static const kv_t health[] = {{0x10320001u, 1}};
    switch (index)
    {
    case 0:
        return valset(out, cap, LAYERS, baud, 1);
    case 1:
        return valset(out, cap, LAYERS, msgs, 7);
    case 2:
        return valset(out, cap, LAYERS, l5, 3);
    case 3:
        return valset(out, cap, 0x01, health, 1);
    default:
        return 0;
    }
}

/* ---------------------------- time -------------------------------------- */

int32_t gps_days(int y, int m, int d)
{
    /* Howard Hinnant's days_from_civil */
    int era, doy, doe;
    unsigned yoe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = (int)(yoe * 365u + yoe / 4u - yoe / 100u) + doy;
    return era * 146097 + doe - 719468;
}

int64_t gps_unix(const gps_time_t *t)
{
    return (int64_t)gps_days(t->year, t->month, t->day) * 86400 + t->hour * 3600 + t->min * 60 + t->sec;
}

static gps_time_t from_unix(int64_t s)
{
    gps_time_t t;
    int32_t z = (int32_t)(s / 86400);
    int32_t r = (int32_t)(s % 86400);
    int era, y, m, d;
    unsigned doe, yoe, doy, mp;
    if (r < 0)
    {
        r += 86400;
        z--;
    }
    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = (unsigned)(z - era * 146097);
    yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    mp = (5u * doy + 2u) / 153u;
    d = (int)(doy - (153u * mp + 2u) / 5u + 1u);
    m = (int)(mp < 10u ? mp + 3u : mp - 9u);
    y = (int)yoe + era * 400 + (m <= 2);
    t.year = (uint16_t)y;
    t.month = (uint8_t)m;
    t.day = (uint8_t)d;
    t.hour = (uint8_t)(r / 3600);
    t.min = (uint8_t)(r / 60 % 60);
    t.sec = (uint8_t)(r % 60);
    return t;
}

/* Day of the month of the n-th Sunday (n from 1). */
static int nth_sunday(int year, int month, int n)
{
    const int wd = (int)((gps_days(year, month, 1) + 4) % 7); /* 0 = Sunday */
    return 1 + (7 - wd) % 7 + 7 * (n - 1);
}

gps_time_t gps_local(const gps_time_t *utc, int tz_min, bool dst_us)
{
    const int64_t std = gps_unix(utc) + (int64_t)tz_min * 60;
    if (dst_us)
    {
        /* Second Sunday of March 02:00 to first Sunday of November 01:00, standard time */
        const int y = from_unix(std).year;
        const int64_t a = (int64_t)gps_days(y, 3, nth_sunday(y, 3, 2)) * 86400 + 2 * 3600;
        const int64_t b = (int64_t)gps_days(y, 11, nth_sunday(y, 11, 1)) * 86400 + 1 * 3600;
        if (std >= a && std < b)
            return from_unix(std + 3600);
    }
    return from_unix(std);
}
