/*
 * gps.h  —  UBX protocol for the NEO-F10N: frame parser, NAV-PVT / NAV-SAT,
 * configuration messages, and UTC → local time. Portable C.
 */
#ifndef GPS_H
#define GPS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GPS_MAX_PAYLOAD 1024u

typedef struct
{
    uint16_t year;
    uint8_t month, day, hour, min, sec;
} gps_time_t;

typedef struct
{
    bool have_pvt;
    uint32_t t_pvt; /* ms, when the last PVT arrived */
    bool time_valid;
    gps_time_t utc;
    uint8_t fix_type; /* 3 = 3D */
    bool fix_ok;
    uint8_t sats;
    double lat, lon; /* degrees */
    float alt_m, mph, heading;
    float h_acc_m, v_acc_m, s_acc_mph, pdop;
    /* NAV-SAT */
    uint8_t sats_seen, sats_l5;
    uint32_t frames, bad; /* parser statistics */
    uint32_t acks, naks;

    /* parser */
    uint8_t state, cls, id, ck_a, ck_b;
    uint16_t len, pos;
    uint8_t buf[GPS_MAX_PAYLOAD];
} gps_t;

void gps_init(gps_t *g);
void gps_feed(gps_t *g, const uint8_t *data, size_t n, uint32_t now);

/* Wrap a payload as a UBX frame; returns the length, 0 if it doesn't fit. */
size_t gps_frame(uint8_t *out, size_t cap, uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t len);

/* Configuration messages (UBX-CFG-VALSET to RAM + BBR). Index 0, 1, ... until
 * 0 is returned. Message 0 sets the baud rate: switch the UART after it. Wait
 * 500 ms after message 2, which may restart the GNSS part. Keys checked against
 * u-blox F10 SPG 6.00 Interface description UBX-23002975. */
#define GPS_BAUD_DEFAULT 38400u
#define GPS_BAUD 115200u
size_t gps_config(int index, uint8_t *out, size_t cap);

/* Days since 1970-01-01. */
int32_t gps_days(int year, int month, int day);
int64_t gps_unix(const gps_time_t *t);
/* tz_min = standard offset; dst_us = apply the US rule. */
gps_time_t gps_local(const gps_time_t *utc, int tz_min, bool dst_us);

#endif /* GPS_H */
