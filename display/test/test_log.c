/*
 * Log file formats (core/log_format.c) and light-sensor conversion (veml7700.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include "log_format.h"
#include "veml7700.h"
#include "check.h"

static bool h_send(void *c, uint16_t id, const uint8_t *d, uint8_t n) { (void)c; (void)id; (void)d; (void)n; return true; }
static bool h_save(void *c, const char *k, const void *b, size_t n) { (void)c; (void)k; (void)b; (void)n; return true; }
static size_t h_load(void *c, const char *k, void *b, size_t n) { (void)c; (void)k; (void)b; (void)n; return 0; }
static void h_erase(void *c, const char *k) { (void)c; (void)k; }
static const app_hal_t hal = {{NULL, h_send, h_save, h_load, h_erase, NULL}, NULL};

static app_t a;
static log_layout_t l;
static log_row_t r;
static uint8_t buf[8192];

static int commas(const char *s)
{
    int n = 0;
    for (; *s; s++)
        n += *s == ',';
    return n;
}

int main(void)
{
    inputs_t in;
    size_t n;
    float v;
    int i;

    memset(&in, 0, sizeof in);
    in.ign = in.acc = in.high_beam = true;
    in.batt_v = 12.5f;
    app_init(&a, &hal, 0);
    for (i = 1; i < 20; i++)
        app_step(&a, &in, (uint32_t)i * 10u);

    log_layout(&a, &l);
    CHECK(l.n == LC_COUNT && log_layout_same(&a, &l));
    l.n--;
    CHECK(!log_layout_same(&a, &l));
    l.n++;
    l.ch[3].ch = 99;
    CHECK(!log_layout_same(&a, &l));
    log_layout(&a, &l);

    log_sample(&a, &l, 190000, &r);
    CHECK((r.flags & (LF_IGN | LF_ACC | LF_HIGH_BEAM)) == 7u && ((r.flags >> LF_SRC_SHIFT) & 3u) == SRC_NONE);
    CHECK(isnan(r.lat) && isnan(r.v[LC_SPEED]) && r.v[LC_BATT_IN] == 12.5f);

    n = log_bin_header(&l, buf, sizeof buf);
    CHECK(n == 6u + 14u * LC_COUNT && !memcmp(buf, "SPD2", 4) && buf[4] == LC_COUNT);
    CHECK(!strcmp((char *)buf + 6 + 14 * LC_TRIP_A + 2, "Trip A"));
    n = log_bin_row(&l, &r, buf, sizeof buf);
    CHECK(n == 36u + 4u * LC_COUNT);
    memcpy(&v, buf + 36 + 4 * LC_BATT_IN, 4);
    CHECK(v == 12.5f);
    CHECK(log_bin_row(&l, &r, buf, 40) == 0 && log_bin_header(&l, buf, 10) == 0);

    n = log_csv_header(&l, (char *)buf, sizeof buf);
    CHECK(n && buf[n - 1] == '\n' && commas((char *)buf) == 4 + LC_COUNT);
    n = log_csv_row(&l, &r, (char *)buf, sizeof buf);
    CHECK(n && buf[n - 1] == '\n' && commas((char *)buf) == 4 + LC_COUNT);
    CHECK(strstr((char *)buf, "0.190,0x") == (char *)buf && strstr((char *)buf, ",12.5,"));
    for (i = 0; i < 200; i++) /* any size: never past the end */
    {
        buf[i] = 0xAA;
        log_csv_row(&l, &r, (char *)buf, (size_t)i);
        CHECK(buf[i] == 0xAA);
    }
    CHECK(strlen(LOG_GPX_HEAD) > 50 && log_gpx_point(&a, (char *)buf, sizeof buf) == 0);

    a.gps.have_pvt = a.gps.fix_ok = a.gps.time_valid = true;
    a.gps.fix_type = 3;
    a.gps.t_pvt = a.now;
    a.gps.lat = 42.1234567;
    a.gps.lon = -83.3333333;
    a.gps.alt_m = 200.5f;
    a.gps.mph = 60;
    a.gps.utc.year = 2026;
    a.gps.utc.month = 7;
    a.gps.utc.day = 4;
    n = log_gpx_point(&a, (char *)buf, sizeof buf);
    CHECK(n && !strcmp((char *)buf, "<trkpt lat=\"42.1234567\" lon=\"-83.3333333\"><ele>200.5</ele><time>2026-07-04T00:00:00Z</time>"
                                    "<extensions><speed>26.82</speed></extensions></trkpt>\n"));

    /* Light sensor */
    CHECK(veml_conf(0) == 0x0800 && veml_conf(1) == 0 && veml_conf(2) == 0x1000 && veml_conf(3) == 0x1300);
    CHECK(fabsf(veml_lux(0, 1000) - 33.6f) < 0.01f);
    CHECK(fabsf(veml_lux(1, 1000) - 67.2f) < 0.01f);
    CHECK(veml_lux(2, 1000) < 560 && veml_lux(2, 1000) > 530);
    CHECK(veml_lux(3, 65000) > 100000);
    CHECK(veml_next_range(2, 100) == 1 && veml_next_range(0, 0) == 0 && veml_next_range(3, 65535) == 3 && veml_next_range(1, 40000) == 2);
    /* Ranges overlap: no hunting at any light level */
    for (i = 0; i < 2000; i++)
    {
        const float lux = 0.01f * powf(10.0f, (float)i / 2000.0f * 7.0f);
        int range = VEML_START_RANGE, k, changes = 0;
        for (k = 0; k < 12; k++)
        {
            const float c = lux / (0.0042f * (2.0f / VEML_RANGE[range].gain) * (800.0f / VEML_RANGE[range].it_ms));
            const int nx = veml_next_range(range, c > 65535 ? 65535 : (uint16_t)c);
            changes += nx != range;
            range = nx;
        }
        if (changes > 3)
            CHECK(changes <= 3);
    }
    CHECK(true);
    return check_done();
}
