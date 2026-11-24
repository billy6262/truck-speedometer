/*
 * The speedometer's logic (core/app.c, gps.c, settings.c) against the rules in
 * docs/component-05-speedometer.md. Build: see shared/test/run.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include "app.h"
#include "check.h"

static uint32_t now = 1000;
static app_t a;
static inputs_t in;

/* ---------------------------- storage, log ------------------------------ */
static struct
{
    char key[12];
    uint8_t d[2048];
    size_t len;
} nvs[32];
static int n_nvs, saves_meters, saves_settings, n_sent;
static char logbuf[200][96];
static int n_log;

static int slot(const char *k)
{
    int i;
    for (i = 0; i < n_nvs; i++)
        if (!strcmp(nvs[i].key, k))
            return i;
    return -1;
}
static uint8_t info_asked;
static bool h_send(void *c, uint16_t id, const uint8_t *d, uint8_t n)
{
    (void)c;
    (void)n;
    n_sent++;
    if (id == BUS_ID_SVC_REQ && d[1] == BUS_SVC_NODE_INFO)
        info_asked = d[0];
    return true;
}
static bool h_save(void *c, const char *k, const void *b, size_t n)
{
    int i = slot(k);
    (void)c;
    if (i < 0)
        i = n_nvs++;
    strcpy(nvs[i].key, k);
    memcpy(nvs[i].d, b, n);
    nvs[i].len = n;
    saves_meters += !strcmp(k, "meters");
    saves_settings += !strcmp(k, "settings");
    return true;
}
static size_t h_load(void *c, const char *k, void *b, size_t n)
{
    const int i = slot(k);
    (void)c;
    if (i < 0 || nvs[i].len > n)
        return 0;
    memcpy(b, nvs[i].d, nvs[i].len);
    return nvs[i].len;
}
static void h_erase(void *c, const char *k)
{
    const int i = slot(k);
    (void)c;
    if (i >= 0)
        nvs[i] = nvs[--n_nvs];
}
static void h_log(void *c, const char *t)
{
    (void)c;
    if (n_log < 200)
        snprintf(logbuf[n_log++], sizeof logbuf[0], "%s", t);
}
static bool logged(const char *t)
{
    int i;
    for (i = 0; i < n_log; i++)
        if (strstr(logbuf[i], t))
            return true;
    return false;
}
static int log_count(const char *t)
{
    int i, n = 0;
    for (i = 0; i < n_log; i++)
        n += strstr(logbuf[i], t) != NULL;
    return n;
}
static const app_hal_t hal = {{NULL, h_send, h_save, h_load, h_erase, NULL}, h_log};

/* ---------------------------- simulated world --------------------------- */
static const bus_channel_t ch_a[] = {
    {"Wheel Speed", BUS_ID_WHEEL, 0, BUS_TYPE_U16, 0.1f, 0, BUS_UNIT_SPEED, "mph", 0, 160, BUS_STYLE_NUMBER, 20, 0},
    {"VR Freq", BUS_ID_WHEEL, 2, BUS_TYPE_U16, 0.1f, 0, BUS_UNIT_FREQ, "Hz", 0, 2000, BUS_STYLE_NUMBER, 20, 1},
};
static const bus_channel_t ch_e[] = {
    {"RPM", BUS_ID_ENGINE1, 0, BUS_TYPE_U16, 1, 0, BUS_UNIT_RPM, "rpm", 0, 6000, BUS_STYLE_ARC_GAUGE, 50, 0},
    {"Coolant", BUS_ID_ENGINE1, 2, BUS_TYPE_I16, 0.1f, 0, BUS_UNIT_TEMP, "\xC2\xB0"
                                                                         "C",
     40, 130, BUS_STYLE_ARC_GAUGE, 50, 1},
    {"Oil Press", BUS_ID_ENGINE2, 0, BUS_TYPE_U16, 1, 0, BUS_UNIT_PRESSURE, "kPa", 0, 700, BUS_STYLE_ARC_GAUGE, 100, 2},
    {"Oil Temp", BUS_ID_ENGINE2, 2, BUS_TYPE_I16, 0.1f, 0, BUS_UNIT_TEMP, "\xC2\xB0"
                                                                          "C",
     40, 150, BUS_STYLE_ARC_GAUGE, 100, 3},
};

static void add_device(uint8_t node, const char *name, const bus_channel_t *ch, uint8_t n)
{
    /* Through storage, as a device known from before */
    uint8_t buf[19 + 1 + 4 * 48] = {0};
    const uint16_t crc = bus_desc_crc(ch, n);
    const uint32_t serial = 0x1000u + node;
    char key[8];
    uint8_t i;
    size_t h = 1 + 1 + 1 + 1 + 2 + 2 + 4 + 8 + 1;
    buf[0] = 1;
    buf[1] = node;
    buf[2] = 1;
    buf[3] = n;
    memcpy(buf + 4, &crc, 2);
    memcpy(buf + 8, &serial, 4);
    memcpy(buf + 12, name, strlen(name));
    for (i = 0; i < n; i++)
        bus_desc_encode(&ch[i], buf + h + 48u * i);
    snprintf(key, sizeof key, "d%02u", node);
    h_save(NULL, key, buf, h + 48u * n);
}

static float w_mph, w_hz, rpm, coolant, oilp, oilt, g_mph;
static bool wheel_on = true, engine_on = true, wheel_lost, gps_on, oil_na;
static uint8_t g_fix = 3, g_sats = 14;
static float g_sacc = 0.2f;
static uint8_t seq;

static void put32(uint8_t *p, int32_t v) { memcpy(p, &v, 4); }
static void send_pvt(void)
{
    uint8_t p[92] = {0}, f[110];
    size_t n;
    p[4] = 0xEA; /* 2026 */
    p[5] = 0x07;
    p[6] = 7;
    p[7] = 4;
    p[8] = 16;
    p[9] = 41;
    p[10] = 30;
    p[11] = 3;
    p[20] = g_fix;
    p[21] = 1;
    p[23] = g_sats;
    put32(p + 24, -833333333);
    put32(p + 28, 421234567);
    put32(p + 36, 200500);
    put32(p + 60, (int32_t)(g_mph * 447.04f));
    put32(p + 64, 9000000);
    put32(p + 68, (int32_t)(g_sacc * 447.04f));
    n = gps_frame(f, sizeof f, 0x01, 0x07, p, 92);
    gps_feed(&a.gps, f, n, now);
}
/* Both nodes identify themselves when asked. */
static void answer_info(uint8_t node, const char *name, const bus_channel_t *ch, uint8_t n)
{
    uint8_t d[20] = {0}, p, b[8];
    const uint16_t crc = bus_desc_crc(ch, n);
    const uint32_t serial = 0x1000u + node;
    if (info_asked != node && info_asked != BUS_NODE_BROADCAST)
        return;
    d[0] = BUS_PROTO_VERSION;
    d[1] = 1;
    d[2] = n;
    memcpy(d + 4, &crc, 2);
    memcpy(d + 8, &serial, 4);
    memcpy(d + 12, name, strlen(name));
    for (p = 0; p < 5; p++)
    {
        b[0] = node;
        b[1] = BUS_SVC_NODE_INFO;
        b[2] = 0;
        b[3] = p;
        memcpy(b + 4, d + 4u * p, 4);
        dev_rx(&a.dev, BUS_ID_SVC_RESP(node), false, false, b, 8, now);
    }
}
static void run(uint32_t ms)
{
    const uint32_t end = now + ms;
    while (now != end)
    {
        now++;
        if (now % 20 == 0)
            seq++;
        if (wheel_on && now % 20 == 0)
        {
            bus_wheel_t w = {bus_sat_u16(w_mph * 10), bus_sat_u16(w_hz * 10), 0, seq};
            w.flags = (uint8_t)(BUS_FLAG_VALID | (wheel_lost ? BUS_FLAG_SIGNAL_LOST : 0));
            dev_rx(&a.dev, BUS_ID_WHEEL, false, false, (uint8_t *)&w, sizeof w, now);
        }
        if (engine_on && now % 100 == 0)
        {
            bus_engine1_t e1 = {bus_sat_u16(rpm), bus_sat_i16(coolant * 10), BUS_FLAG_VALID, seq};
            bus_engine2_t e2 = {bus_sat_u16(oil_na ? NAN : oilp), bus_sat_i16(oilt * 10), BUS_FLAG_VALID, seq};
            dev_rx(&a.dev, BUS_ID_ENGINE1, false, false, (uint8_t *)&e1, sizeof e1, now);
            dev_rx(&a.dev, BUS_ID_ENGINE2, false, false, (uint8_t *)&e2, sizeof e2, now);
        }
        if (gps_on && now % 100 == 50)
            send_pvt();
        if (info_asked)
        {
            if (wheel_on)
                answer_info(1, "NODE A", ch_a, 2);
            if (engine_on)
                answer_info(3, "ENGINE", ch_e, 4);
            info_asked = 0;
        }
        if (now % 10 == 0)
            app_step(&a, &in, now);
    }
}
static void boot(void)
{
    n_log = 0;
    app_init(&a, &hal, now);
    a.dev.probe[1].state = a.dev.probe[3].state = 2; /* identified: this test isn't about that */
}
static float rd(uint8_t node, uint8_t ch)
{
    chan_ref_t r = {node, ch, ""};
    float v = NAN;
    return app_read(&a, &r, &v) == CH_OK ? v : NAN;
}
#define NEAR(x, y, e) (fabs((double)(x) - (double)(y)) <= (e))

static void test_gps(void)
{
    static const uint8_t l5ram[] = {0xB5, 0x62, 0x06, 0x8A, 0x09, 0x00, 0x01, 0x01, 0x00,
                                    0x00, 0x01, 0x00, 0x32, 0x10, 0x01, 0xDF, 0xF6};
    gps_t g;
    uint8_t f[200], junk[50];
    size_t n;
    int i;
    gps_time_t t = {2026, 7, 4, 16, 41, 30}, l;

    /* The string printed in u-blox's integration manual */
    n = gps_config(3, f, sizeof f);
    CHECK(n == sizeof l5ram && !memcmp(f, l5ram, n));
    for (i = 0; gps_config(i, f, sizeof f); i++)
        ;
    CHECK(i == 4);
    CHECK(gps_config(1, f, 10) == 0);

    gps_init(&g);
    for (i = 0; i < 50; i++)
        junk[i] = (uint8_t)(i % 3 ? 0xB5 : 0x62);
    gps_feed(&g, junk, 50, 1);
    {
        uint8_t p[92] = {0}, frame[100];
        p[4] = 0xEA;
        p[5] = 0x07;
        p[11] = 3;
        p[20] = 3;
        p[21] = 1;
        put32(p + 28, 421234567);
        n = gps_frame(frame, sizeof frame, 1, 7, p, 92);
        for (i = 0; i < (int)n; i++) /* byte by byte */
            gps_feed(&g, frame + i, 1, 77);
        CHECK(g.have_pvt && g.t_pvt == 77 && NEAR(g.lat, 42.1234567, 1e-9) && g.time_valid);
        frame[20] ^= 1; /* corrupt */
        g.have_pvt = false;
        gps_feed(&g, frame, n, 78);
        CHECK(!g.have_pvt && g.bad >= 1);
        frame[20] ^= 1;
        gps_feed(&g, frame, n, 79);
        CHECK(g.have_pvt);
        p[11] = 1; /* time not confirmed */
        n = gps_frame(frame, sizeof frame, 1, 7, p, 92);
        gps_feed(&g, frame, n, 80);
        CHECK(!g.time_valid);
    }
    /* Oversized length field doesn't overflow */
    {
        const uint8_t big[] = {0xB5, 0x62, 1, 7, 0xFF, 0xFF, 1, 2, 3};
        gps_feed(&g, big, sizeof big, 81);
        CHECK(g.state == 0);
    }
    /* Satellites: 3 blocks, one without signal; L5 by signal ID */
    {
        uint8_t p[8 + 36] = {0}, frame[100];
        p[5] = 3;
        p[8 + 2] = 40;
        p[8 + 12 + 2] = 0;
        p[8 + 24 + 2] = 30;
        n = gps_frame(frame, sizeof frame, 1, 0x35, p, sizeof p);
        gps_feed(&g, frame, n, 1);
        CHECK(g.sats_seen == 2);
    }
    {
        uint8_t p[8 + 48] = {0}, frame[100];
        p[5] = 3;
        p[8] = 0;
        p[8 + 2] = 6;
        p[8 + 6] = 40; /* GPS L5 */
        p[24] = 0;
        p[24 + 2] = 0;
        p[24 + 6] = 40; /* GPS L1 */
        p[40] = 2;
        p[40 + 2] = 4;
        p[40 + 6] = 35; /* E5a */
        n = gps_frame(frame, sizeof frame, 1, 0x43, p, sizeof p);
        gps_feed(&g, frame, n, 1);
        CHECK(g.sats_l5 == 2);
    }

    CHECK(gps_days(1970, 1, 1) == 0 && gps_days(2026, 7, 4) == 20638 && gps_days(2000, 3, 1) == 11017);
    CHECK(gps_unix(&t) == 20638LL * 86400 + 16 * 3600 + 41 * 60 + 30);
    l = gps_local(&t, -300, true); /* EDT */
    CHECK(l.hour == 12 && l.min == 41 && l.day == 4);
    l = gps_local(&t, -300, false);
    CHECK(l.hour == 11);
    t.month = 1;
    t.day = 1;
    t.hour = 2;
    l = gps_local(&t, -300, true); /* previous day, month and year */
    CHECK(l.year == 2025 && l.month == 12 && l.day == 31 && l.hour == 21);
    {
        /* US changes in 2026: 8 March and 1 November, 02:00 local */
        gps_time_t a1 = {2026, 3, 8, 6, 59, 59}, a2 = {2026, 3, 8, 7, 0, 0};
        gps_time_t b1 = {2026, 11, 1, 5, 59, 59}, b2 = {2026, 11, 1, 6, 0, 0};
        CHECK(gps_local(&a1, -300, true).hour == 1 && gps_local(&a2, -300, true).hour == 3);
        CHECK(gps_local(&b1, -300, true).hour == 1 && gps_local(&b2, -300, true).hour == 1);
        CHECK(gps_local(&b2, -300, true).min == 0);
    }
    l = gps_local(&t, 570, false); /* half-hour zone */
    CHECK(l.hour == 12 && l.min == 11);
}

static void test_settings(void)
{
    settings_t s, d;
    static uint8_t b[sizeof(settings_t) + 16];
    size_t n;
    settings_defaults(&d);
    s = d;
    settings_sanitize(&s);
    CHECK(!memcmp(&s, &d, sizeof s)); /* defaults are in range */
    n = settings_pack(&d, b, sizeof b);
    CHECK(n && settings_unpack(&s, b, n) && !memcmp(&s, &d, sizeof s));
    CHECK(!settings_unpack(&s, b, n - 1) && s.min_sats == 6);
    b[0] = 9;
    CHECK(!settings_unpack(&s, b, n));
    CHECK(settings_pack(&d, b, 10) == 0);
    s.lux_day = 10;
    s.max_sacc_mph = NAN;
    s.day_max = 0;
    s.csv_hz = 0;
    s.inhibit_s = 200;
    s.tach.max = -5;
    memset(s.widget[0].name, 'x', sizeof s.widget[0].name);
    settings_sanitize(&s);
    CHECK(s.lux_day == 150 && s.lux_night == 40 && s.max_sacc_mph == 1.0f && s.day_max == 100 && s.csv_hz == 10);
    CHECK(s.inhibit_s == 10 && s.tach.max == 6000 && strlen(s.widget[0].name) == 12);
}

static void test_speed(void)
{
    n_nvs = 0;
    add_device(1, "NODE A", ch_a, 2);
    add_device(3, "ENGINE", ch_e, 4);
    in.ign = in.acc = true;
    boot();
    rpm = 0;
    coolant = 80;
    oilp = 300;
    oilt = 90;
    w_mph = 50;
    /* No GPS yet: wheel at once, and no failover notice for a primary that never was */
    run(1000);
    CHECK(a.speed.active == SRC_WHEEL && NEAR(a.speed.shown, 50, 0.1) && !logged("Speed:"));
    /* GPS appears: primary taken at once the first time */
    gps_on = true;
    g_mph = 52;
    run(1000);
    CHECK(a.speed.active == SRC_GPS && NEAR(a.speed.shown, 52, 0.1));
    /* Lost: fails over; back only after 2 s steady */
    gps_on = false;
    run(400);
    CHECK(a.speed.active == SRC_WHEEL && logged("Speed: using wheel"));
    gps_on = true;
    run(1500);
    CHECK(a.speed.active == SRC_WHEEL);
    gps_on = false;
    run(500);
    gps_on = true;
    run(1900); /* timer started over */
    CHECK(a.speed.active == SRC_WHEEL);
    run(400);
    CHECK(a.speed.active == SRC_GPS && logged("Speed: back to GPS"));
    /* Quality limits */
    g_sats = 5;
    run(300);
    CHECK(a.speed.active == SRC_WHEEL);
    g_sats = 14;
    run(3000);
    g_sacc = 2.0f;
    run(300);
    CHECK(a.speed.active == SRC_WHEEL);
    g_sacc = 0.2f;
    run(3000);
    g_fix = 2;
    run(300);
    CHECK(a.speed.active == SRC_WHEEL);
    /* Wheel also gone: nothing, then back to the wheel */
    wheel_on = false;
    run(600);
    CHECK(a.speed.active == SRC_NONE && !a.speed.valid && logged("No speed source"));
    g_fix = 3; /* primary returns while nothing else works: no 2 s wait */
    run(300);
    CHECK(a.speed.active == SRC_GPS);
    wheel_on = true;
    run(500);
    /* Wheel primary; no pulses while GPS says moving = not valid; at a standstill it is fine */
    a.set.primary = SRC_WHEEL;
    run(3000);
    CHECK(a.speed.active == SRC_WHEEL);
    wheel_lost = true;
    w_mph = 0;
    run(300);
    CHECK(a.speed.active == SRC_GPS);
    g_mph = 0;
    run(3000);
    CHECK(a.speed.active == SRC_WHEEL && a.speed.mph == 0);
    /* No fallback wanted */
    a.set.fallback = 0;
    g_mph = 40;
    run(300);
    CHECK(a.speed.active == SRC_NONE);
    a.set.fallback = 1;
    a.set.primary = SRC_GPS;
    wheel_lost = false;
    /* GPS noise at a standstill reads zero */
    g_mph = 0.7f;
    run(3000);
    CHECK(a.speed.active == SRC_GPS && a.speed.mph == 0 && a.speed.shown == 0);
}

static void test_meters(void)
{
    double t0;
    n_nvs = 0;
    add_device(1, "NODE A", ch_a, 2);
    add_device(3, "ENGINE", ch_e, 4);
    boot();
    gps_on = true;
    g_mph = 60;
    rpm = 2000;
    run(5000);
    t0 = a.meters.s.total_m;
    saves_meters = 0;
    run(600000); /* 10 min at 60 mph = 10 miles */
    CHECK(NEAR((a.meters.s.total_m - t0) / 1609.344, 10.0, 0.01));
    CHECK(saves_meters >= 95 && saves_meters <= 105); /* every 0.1 mile */
    CHECK(NEAR(a.meters.s.run_ms / 1000.0, 602, 3));
    CHECK(NEAR(rd(0, LC_TRIP_A), rd(0, LC_TOTAL), 0.001) && NEAR(rd(0, LC_TRIP_NOW), rd(0, LC_TOTAL), 0.001));
    /* Trips reset alone */
    app_reset_trip(&a, LC_TRIP_A);
    CHECK(rd(0, LC_TRIP_A) == 0 && rd(0, LC_TRIP_B) > 9 && rd(0, LC_TOTAL) > 9);
    app_reset_trip(&a, LC_TOTAL);
    CHECK(rd(0, LC_TOTAL) > 9);
    /* Engine off / RPM unknown: no run time. Idling: run time without distance, saved each minute */
    rpm = 0;
    run(3000);
    {
        const uint64_t r = a.meters.s.run_ms;
        run(10000);
        CHECK(a.meters.s.run_ms == r);
        rpm = 700;
        g_mph = 0;
        run(3000);
        saves_meters = 0;
        run(125000);
        CHECK(saves_meters >= 2 && saves_meters <= 3);
        CHECK(a.meters.s.run_ms > r + 120000);
        engine_on = false;
        run(1000);
        {
            const uint64_t q = a.meters.s.run_ms;
            run(5000);
            CHECK(a.meters.s.run_ms == q);
        }
        engine_on = true;
    }
    /* Survives a reboot; the current trip starts over */
    app_save(&a);
    t0 = a.meters.s.total_m;
    boot();
    CHECK(a.meters.s.total_m == t0 && rd(0, LC_TRIP_NOW) == 0);
    /* Odometer can be matched once */
    CHECK(!app_set_odometer(&a, -1) && app_set_odometer(&a, 123456.7) && !app_set_odometer(&a, 5));
    CHECK(NEAR(rd(0, LC_TOTAL), 123456.7, 0.02));
    boot();
    CHECK(!app_set_odometer(&a, 5) && NEAR(rd(0, LC_TOTAL), 123456.7, 0.02));
    /* A paused task (sleep, debugger) can't add miles */
    run(1000);
    t0 = a.meters.s.total_m;
    g_mph = 60;
    run(2000);
    now += 3600000;
    app_step(&a, &in, now);
    CHECK((a.meters.s.total_m - t0) < 100);
    /* Oil change: distance, time, both */
    run(200);
    a.meters.s.oil_m = 4999.9 * 1609.344;
    CHECK(!app_oil_due(&a) && NEAR(rd(0, LC_OIL_LEFT_DIST), 0.1, 0.01));
    a.meters.s.oil_m = 5000.1 * 1609.344;
    CHECK(app_oil_due(&a));
    a.set.oil_by_distance = 0;
    CHECK(!app_oil_due(&a) && isnan(rd(0, LC_OIL_LEFT_DIST)));
    a.set.oil_by_time = 1;
    a.meters.s.oil_run_ms = 150ull * 3600000ull;
    CHECK(app_oil_due(&a));
    run(100);
    CHECK(a.warn.w[W_OILCHG].state == WS_LIT);
    app_reset_trip(&a, LC_TRIP_OIL);
    run(100);
    CHECK(!app_oil_due(&a) && a.warn.w[W_OILCHG].state == WS_OFF);
}

static void test_warnings(void)
{
    char t[160];
    n_nvs = 0;
    add_device(1, "NODE A", ch_a, 2);
    add_device(3, "ENGINE", ch_e, 4);
    coolant = 90;
    oilt = 90;
    oilp = 0;
    rpm = 0;
    g_mph = 0;
    boot();
    /* Key on, engine off: no oil warning, nothing lit */
    run(15000);
    CHECK(a.warn.w[W_OILP].state == WS_OFF && a.warn.w[W_COOLANT].state == WS_OFF && a.warn.w[W_CAN].state == WS_OFF);

    /* Start, pressure builds: inhibited, ends early, nothing lit */
    rpm = 900;
    run(2500);
    CHECK(a.warn.inhibit && logged("inhibit started"));
    run(2000);
    oilp = 300;
    run(300);
    CHECK(!a.warn.inhibit && logged("pressure up") && !logged("Warning OIL PRESS"));
    /* From then on it works normally */
    oilp = 20;
    run(400);
    CHECK(a.warn.w[W_OILP].state == WS_OFF); /* half a second to settle */
    run(400);
    CHECK(a.warn.w[W_OILP].state == WS_LIT && a.warn.w[W_OILP].alarm_on);
    {
        int on = 0, i;
        for (i = 0; i < 40; i++) /* pulsing: half of each 400 ms */
        {
            run(10);
            on += a.out.tone_hz == 2000;
        }
        CHECK(on == 20);
    }
    app_warn_text(&a, W_OILP, t, sizeof t);
    CHECK(!strcmp(t, "OIL PRESS: ENGINE (3) Oil Press reads 3 psi, threshold 10 psi."));

    /* Stall and restart: inhibited again; never builds: fires at the end */
    rpm = 0;
    run(2500);
    CHECK(a.warn.w[W_OILP].state == WS_OFF);
    rpm = 900;
    run(2200);
    CHECK(a.warn.inhibit);
    run(9700);
    CHECK(a.warn.w[W_OILP].state == WS_OFF && a.warn.inhibit);
    run(400);
    CHECK(a.warn.w[W_OILP].state == WS_LIT && logged("timed out"));
    /* Not inhibiting anything else */
    rpm = 0;
    run(3000);
    rpm = 900;
    coolant = 120;
    run(3500);
    CHECK(a.warn.inhibit && a.warn.w[W_COOLANT].state == WS_LIT);
    /* Switched off in settings */
    rpm = 0;
    run(3000);
    a.set.inhibit_on = 0;
    rpm = 900;
    run(3000);
    CHECK(!a.warn.inhibit && a.warn.w[W_OILP].state == WS_LIT);
    a.set.inhibit_on = 1;
    oilp = 300;
    coolant = 90;
    run(4000);
    CHECK(a.warn.w[W_OILP].state == WS_OFF && a.warn.w[W_COOLANT].state == WS_OFF);

    /* Brief dip below the clear time doesn't flicker */
    coolant = 120;
    run(1000);
    coolant = 90;
    run(1000);
    CHECK(a.warn.w[W_COOLANT].state == WS_LIT);
    coolant = 120;
    run(1000);

    /* Dismiss: off and silent for this power-up, back at the next */
    app_dismiss(&a, W_COOLANT);
    run(1000);
    CHECK(a.warn.w[W_COOLANT].state == WS_DISMISSED && a.out.tone_hz == 0);
    boot();
    run(2000);
    CHECK(a.warn.w[W_COOLANT].state == WS_LIT);

    /* Acknowledge: stays off across power-ups until it clears and returns */
    app_acknowledge(&a, W_COOLANT);
    run(100);
    CHECK(a.warn.w[W_COOLANT].state == WS_ACKED);
    boot();
    run(3000);
    CHECK(a.warn.w[W_COOLANT].state == WS_ACKED);
    engine_on = false; /* no data is not "cleared" */
    run(3000);
    CHECK(a.warn.w[W_COOLANT].acked);
    engine_on = true;
    run(1000);
    CHECK(a.warn.w[W_COOLANT].state == WS_ACKED);
    coolant = 90;
    run(3000);
    CHECK(!a.warn.w[W_COOLANT].acked);
    coolant = 120;
    run(1000);
    CHECK(a.warn.w[W_COOLANT].state == WS_LIT);
    /* Acknowledged oil pressure survives engine-off */
    rpm = 900;
    oilp = 20;
    run(14000);
    CHECK(a.warn.w[W_OILP].state == WS_LIT);
    app_acknowledge(&a, W_OILP);
    rpm = 0;
    run(5000);
    CHECK(a.warn.w[W_OILP].acked);
    boot();
    rpm = 900;
    run(16000);
    CHECK(a.warn.w[W_OILP].state == WS_ACKED);
    oilp = 300;
    run(3000);
    CHECK(!a.warn.w[W_OILP].acked);

    /* Mute: silent, still lit; repeats if configured */
    coolant = 90;
    run(4000);
    a.set.warn[W_COOLANT].repeat_min = 1;
    coolant = 120;
    run(1000);
    app_mute(&a);
    {
        int i;
        for (i = 0; i < 200; i++)
        {
            run(10);
            CHECK(a.out.tone_hz == 0);
        }
    }
    CHECK(a.warn.w[W_COOLANT].state == WS_LIT);
    run(59000);
    {
        int on = 0, i;
        for (i = 0; i < 100; i++)
        {
            run(10);
            on += a.out.tone_hz != 0;
        }
        CHECK(on > 30 && on < 70); /* pulsing */
    }
    /* Once, and for N seconds */
    a.set.warn[W_COOLANT].repeat_min = 0;
    a.set.warn[W_COOLANT].pattern = ALARM_DOUBLE;
    a.set.warn[W_COOLANT].duration_s = ALARM_ONCE;
    coolant = 90;
    run(4000);
    coolant = 120;
    {
        int on = 0, i;
        for (i = 0; i < 500; i++)
        {
            run(10);
            on += a.out.tone_hz != 0;
        }
        CHECK(on >= 26 && on <= 34); /* 2 × 150 ms */
    }
    a.set.warn[W_COOLANT].pattern = ALARM_CONTINUOUS;
    a.set.warn[W_COOLANT].duration_s = 3;
    coolant = 90;
    run(4000);
    coolant = 120;
    {
        int on = 0, i;
        for (i = 0; i < 800; i++)
        {
            run(10);
            on += a.out.tone_hz != 0;
        }
        CHECK(on >= 298 && on <= 302);
    }
    a.set.warn[W_COOLANT].alarm = 0;
    coolant = 90;
    run(4000);
    coolant = 120;
    run(2000);
    CHECK(a.warn.w[W_COOLANT].state == WS_LIT && a.out.tone_hz == 0);
    coolant = 90;
    run(4000);

    /* Failed sensor behind an enabled warning lights CAN, not the warning */
    run(10000);
    CHECK(a.warn.w[W_CAN].state == WS_OFF);
    oil_na = true;
    run(1000);
    CHECK(a.warn.w[W_CAN].state == WS_LIT && a.warn.w[W_OILP].state == WS_OFF);
    a.set.warn[W_OILP].enabled = 0;
    run(1000);
    CHECK(a.warn.w[W_CAN].state == WS_OFF);
    a.set.warn[W_OILP].enabled = 1;
    oil_na = false;
    run(1000);
    /* Missing device lights CAN */
    wheel_on = false;
    run(1000);
    CHECK(a.warn.w[W_CAN].state == WS_LIT && logged("NODE A (1) signal lost"));
    wheel_on = true;
    run(3000);
    CHECK(a.warn.w[W_CAN].state == WS_OFF && logged("NODE A (1) back"));
    /* Never-seen device: its warnings stay dark */
    CHECK(a.warn.w[W_FUEL].state == WS_OFF && a.warn.w[W_BATT].cond == COND_UNKNOWN);
}

static void test_lighting(void)
{
    int i, last, steps = 0;
    n_nvs = 0;
    /* Dark at power-up: night at once */
    in.lux_ok = true;
    in.lux = 3;
    boot();
    run(50);
    CHECK(a.out.night && a.out.brightness == 25 && !a.out.headlights);
    /* Auto headlights follow, only with IGN */
    a.set.auto_lights = 1;
    run(50);
    CHECK(a.out.headlights);
    in.ign = false;
    run(200);
    CHECK(!a.out.headlights);
    in.ign = true;
    run(200);
    CHECK(a.out.headlights);
    /* Forced Day doesn't turn the headlights off */
    a.set.night_mode = NIGHT_DAY;
    run(3000);
    CHECK(!a.out.night && a.out.brightness == 100 && a.out.headlights);
    a.set.night_mode = NIGHT_AUTO;
    run(3000);
    /* A short street light changes nothing; daylight does after its delay */
    in.lux = 5000;
    run(20000);
    in.lux = 3;
    run(10000);
    CHECK(a.out.night && a.out.headlights);
    in.lux = 5000;
    run(29000);
    CHECK(a.out.night);
    last = a.out.brightness;
    run(2500);
    CHECK(!a.out.night && !a.out.headlights);
    /* Fades instead of jumping */
    for (i = 0; i < 200; i++)
    {
        run(10);
        steps += a.out.brightness != last;
        CHECK(abs(a.out.brightness - last) <= 100);
        last = a.out.brightness;
    }
    CHECK(a.out.brightness == 100);
    /* Between the thresholds: stays where it is */
    in.lux = 90;
    run(60000);
    CHECK(!a.out.night);
    /* A bridge shorter than the delay */
    in.lux = 1;
    run(4000);
    in.lux = 5000;
    run(10000);
    CHECK(!a.out.night);
    /* Dusk */
    in.lux = 10;
    run(15000);
    CHECK(a.out.night && a.out.headlights);
    /* Sensor fault: lights on, display stays as it is, one notice */
    in.lux = 5000;
    run(60000);
    CHECK(!a.out.headlights);
    in.lux_ok = false;
    run(500);
    CHECK(a.out.headlights && !a.out.night && log_count("Light sensor fault") == 1 && isnan(rd(0, LC_LUX)));
    a.set.auto_lights = 0;
    run(50);
    CHECK(!a.out.headlights);
    a.set.auto_lights = 1;
    in.lux_ok = true;
    run(1000);
    CHECK(!a.out.headlights);
    /* Sensor missing from the start */
    in.lux_ok = false;
    boot();
    a.set.auto_lights = 1;
    run(1500);
    CHECK(log_count("Light sensor fault") == 0);
    run(1000);
    CHECK(log_count("Light sensor fault") == 1 && a.out.headlights);
    /* Power-up between the thresholds is day */
    in.lux_ok = true;
    in.lux = 90;
    boot();
    run(100);
    CHECK(!a.out.night);
    /* Brightness follows the light */
    a.set.follow_light = 1;
    in.lux = 150;
    run(10000);
    last = a.out.brightness;
    in.lux = 20000;
    run(20000);
    CHECK(last <= 66 && a.out.brightness == 100);
}

static void test_power(void)
{
    n_nvs = 0;
    in.lux_ok = true;
    in.lux = 5000;
    in.ign = in.acc = true;
    add_device(1, "NODE A", ch_a, 2);
    add_device(3, "ENGINE", ch_e, 4);
    boot();
    g_mph = 30;
    run(20000);
    /* Cranking: ACC drops, IGN stays; no shutdown, no CAN light */
    in.acc = false;
    wheel_on = engine_on = false;
    run(8000);
    CHECK(!a.out.shutdown && a.warn.w[W_CAN].state == WS_OFF);
    in.acc = true;
    wheel_on = engine_on = true;
    run(1000);
    /* ACC blip with the key off */
    in.ign = in.acc = false;
    run(4000);
    CHECK(!a.out.shutdown);
    in.acc = true;
    run(1000);
    in.acc = false;
    run(4500);
    CHECK(!a.out.shutdown);
    saves_meters = 0;
    run(1000);
    CHECK(a.out.shutdown && saves_meters == 1 && logged("Shutdown"));
    /* ACC back: aborted */
    in.acc = true;
    run(200);
    CHECK(!a.out.shutdown);
    in.ign = true;
    run(1000);
    /* Battery going: saved once, at once */
    saves_meters = 0;
    in.power_low = true;
    run(30);
    CHECK(saves_meters == 1);
    run(500);
    CHECK(saves_meters <= 2);
    in.power_low = false;
    run(100);
    /* Settings are saved once, a second after the last change */
    saves_settings = 0;
    a.set.km = 1;
    app_settings_changed(&a);
    run(500);
    a.set.min_sats = 99; /* refused */
    app_settings_changed(&a);
    run(900);
    CHECK(saves_settings == 0);
    run(300);
    CHECK(saves_settings == 1);
    boot();
    CHECK(a.set.km == 1 && a.set.min_sats == 6);
    a.set.km = 0;
    /* High beam is debounced */
    in.high_beam = true;
    run(30);
    in.high_beam = false;
    run(100);
    CHECK(rd(0, LC_HIGH_BEAM) == 0);
    in.high_beam = true;
    run(100);
    CHECK(rd(0, LC_HIGH_BEAM) == 1);
    in.high_beam = false;
}

static void test_channels(void)
{
    chan_ref_t r;
    chan_info_t inf;
    float v = 0;
    char t[24];
    int n = 0;
    n_nvs = 0;
    add_device(1, "NODE A", ch_a, 2);
    add_device(3, "ENGINE", ch_e, 4);
    boot();
    coolant = 91.5f;
    oilp = 345;
    run(500);
    CHECK(app_widget(&a, 0, &inf, &v, t, sizeof t) && !strcmp(t, "197") && !strcmp(inf.name, "Coolant"));
    CHECK(!strcmp(inf.unit, "\xC2\xB0"
                            "F") &&
          NEAR(inf.max, 266, 0.1) && inf.style == BUS_STYLE_ARC_GAUGE);
    CHECK(app_widget(&a, 1, &inf, &v, t, sizeof t) && !strcmp(t, "50") && !strcmp(inf.unit, "psi"));
    CHECK(app_widget(&a, 2, &inf, &v, t, sizeof t) && !strcmp(inf.name, "Trip A") && !strcmp(inf.unit, "mi"));
    /* Overrides, then restore */
    a.set.widget[0].overrides = WIDGET_OVR_NAME | WIDGET_OVR_RANGE | WIDGET_OVR_STYLE | WIDGET_OVR_UNIT;
    strcpy(a.set.widget[0].name, "Water");
    strcpy(a.set.widget[0].unit, "deg");
    a.set.widget[0].min = 100;
    a.set.widget[0].max = 250;
    a.set.widget[0].style = BUS_STYLE_BAR;
    CHECK(app_widget(&a, 0, &inf, &v, t, sizeof t) && !strcmp(inf.name, "Water") && inf.max == 250 &&
          inf.style == BUS_STYLE_BAR && !strcmp(inf.unit, "deg"));
    app_widget_restore(&a, 0);
    CHECK(app_widget(&a, 0, &inf, &v, t, sizeof t) && !strcmp(inf.name, "Coolant"));
    /* Stale: "--"; renamed or missing: "?" */
    engine_on = false;
    run(1000);
    CHECK(!app_widget(&a, 0, &inf, &v, t, sizeof t) && !strcmp(t, "--"));
    engine_on = true;
    strcpy(a.set.widget[0].src.name, "Other");
    CHECK(!app_widget(&a, 0, &inf, &v, t, sizeof t) && !strcmp(t, "?"));
    a.set.widget[0].src.node = 20;
    CHECK(!app_widget(&a, 0, &inf, &v, t, sizeof t) && !strcmp(t, "?"));
    /* Every channel once */
    r.node = 0xFF;
    while (app_next_channel(&a, &r) && n < 200)
    {
        CHECK(app_info(&a, &r, &inf) && inf.name[0]);
        n++;
    }
    CHECK(n == LC_COUNT + 6);
    /* Time format */
    a.set.widget[0].src.node = 0;
    a.set.widget[0].src.ch = LC_RUN_NOW;
    a.meters.trip_run_ms = 3725000;
    CHECK(app_widget(&a, 0, &inf, &v, t, sizeof t) && !strcmp(t, "1:02"));
    CHECK(!strcmp(inf.name, "Run Time"));

    /* The default Trip A widget really is Trip A */
    CHECK(a.set.widget[2].src.ch == LC_TRIP_A);
}

static void test_cal(void)
{
    n_nvs = 0;
    add_device(1, "NODE A", ch_a, 2);
    boot();
    gps_on = true;
    g_mph = 45;
    w_hz = 461.25f;
    app_cal_start(&a);
    run(9000);
    CHECK(a.cal.state == CAL_MEASURING);
    g_mph = 50; /* not steady */
    run(1500);
    CHECK(a.cal.state == CAL_MEASURING && a.cal.ref_mph > 49);
    g_mph = 45;
    run(12000);
    CHECK(a.cal.state == CAL_READY && NEAR(a.cal.k_milli, 10250, 5));
    n_sent = 0;
    CHECK(app_cal_apply(&a) && !app_cal_apply(&a));
    run(20);
    CHECK(n_sent >= 1);
    app_cal_start(&a);
    g_mph = 15; /* too slow */
    run(15000);
    CHECK(a.cal.state == CAL_WAITING);
    app_cal_stop(&a);
}

static void test_notes(void)
{
    int i;
    n_nvs = 0;
    boot();
    for (i = 0; i < 40; i++)
        app_note(&a, "note %d %s", i, "with a rather long text that goes on and on until it no longer fits in the buffer at all");
    CHECK(a.notes.count == NOTE_MAX && a.notes.unread == NOTE_MAX);
    CHECK(!strncmp(app_note_at(&a, 0)->text, "note 39", 7) && !strncmp(app_note_at(&a, 31)->text, "note 8 ", 7));
    CHECK(!app_note_at(&a, 32) && !app_note_at(&a, -1) && strlen(app_note_at(&a, 0)->text) == NOTE_TEXT - 1);
    CHECK(a.notes.banner);
    run(4100);
    CHECK(!a.notes.banner);
    app_notes_read(&a);
    CHECK(a.notes.unread == 0);
    app_notes_clear(&a);
    CHECK(!app_note_at(&a, 0));
}

int main(void)
{
    in.batt_v = NAN;
    in.lux_ok = true;
    in.lux = 5000;
    test_gps();
    test_settings();
    test_speed();
    test_meters();
    test_warnings();
    test_lighting();
    test_power();
    test_channels();
    test_cal();
    test_notes();
    return check_done();
}
