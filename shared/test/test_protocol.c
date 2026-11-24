/*
 * Host tests for bus.h and node_svc.h: the worked examples in
 * docs/protocol-can-v2.md §12 plus the service, config and timing rules.
 * Compiles as C11 and as C++11. From the repository root:
 *
 *   gcc -std=c11 -Wall -Wextra -Ishared shared/test/test_protocol.c -o test_protocol -lm
 */
#include <stdio.h>
#include <stdlib.h>
#include "node_svc.h"

static int g_checks, g_fails;
#define CHECK(c)                                              \
    do                                                        \
    {                                                         \
        g_checks++;                                           \
        if (!(c))                                             \
        {                                                     \
            g_fails++;                                        \
            printf("FAIL line %d: %s\n", __LINE__, #c);       \
        }                                                     \
    } while (0)

/* Compare bytes with a hex string such as "71 02 6A". */
static bool hex_eq(const void *p, size_t len, const char *hex)
{
    const uint8_t *b = (const uint8_t *)p;
    size_t i;
    if (strlen(hex) != len * 3 - 1)
        return false;
    for (i = 0; i < len; i++)
        if (strtoul(hex + 3 * i, NULL, 16) != b[i])
            return false;
    return true;
}

/* ---------------------------- fake hardware ----------------------------- */
typedef struct
{
    uint16_t id;
    uint8_t len, d[8];
} frame_t;

typedef struct
{
    char key[4];
    uint8_t d[64];
    size_t len;
} slot_t;

static uint32_t t_now, t_rand;
static frame_t tx[64];
static int n_tx, tx_room = 64, n_saves;
static bool save_ok = true, load_fail, can_err;
static slot_t store[16];
static int n_store;

static uint32_t h_millis(void *c) { (void)c; return t_now; }
static uint32_t h_random(void *c) { (void)c; return t_rand; }
static bool h_err(void *c) { (void)c; return can_err; }

static bool h_send(void *c, uint16_t id, const uint8_t *d, uint8_t len, bool is_data)
{
    (void)c;
    (void)is_data;
    if (n_tx >= 64 || tx_room <= 0)
        return false;
    tx_room--;
    tx[n_tx].id = id;
    tx[n_tx].len = len;
    memcpy(tx[n_tx].d, d, len);
    n_tx++;
    return true;
}

static slot_t *find_slot(const char *key)
{
    int i;
    for (i = 0; i < n_store; i++)
        if (!strcmp(store[i].key, key))
            return &store[i];
    return NULL;
}

static node_load_t h_load(void *c, const char *key, void *buf, size_t len)
{
    slot_t *s = find_slot(key);
    (void)c;
    if (load_fail)
        return NODE_LOAD_ERROR;
    if (!s)
        return NODE_LOAD_MISSING;
    if (s->len != len)
        return NODE_LOAD_ERROR;
    memcpy(buf, s->d, len);
    return NODE_LOAD_OK;
}

static bool h_save(void *c, const char *key, const void *buf, size_t len)
{
    slot_t *s = find_slot(key);
    (void)c;
    if (!save_ok)
        return false;
    n_saves++;
    if (!s)
    {
        s = &store[n_store++];
        strcpy(s->key, key);
    }
    memcpy(s->d, buf, len);
    s->len = len;
    return true;
}

static node_hal_t hal = {NULL, 0xCCDDEEFFu, h_millis, h_random, h_send, h_err, h_load, h_save};

/* ---------------------------- the nodes of §7 --------------------------- */
static const bus_channel_t ch_a[] = {
    {"Wheel Speed", BUS_ID_WHEEL, 0, BUS_TYPE_U16, 0.1f, 0, BUS_UNIT_SPEED, "mph", 0, 160, BUS_STYLE_NUMBER, 20, 0},
    {"VR Freq", BUS_ID_WHEEL, 2, BUS_TYPE_U16, 0.1f, 0, BUS_UNIT_FREQ, "Hz", 0, 2000, BUS_STYLE_NUMBER, 20, 1},
    {"Wheel Signal", BUS_ID_WHEEL, 4, BUS_TYPE_BIT(1), -1, 1, BUS_UNIT_NONE, "", 0, 1, BUS_STYLE_SYMBOL, 20, 2},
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

static int32_t ppr, trim;
static bus_curve_t curve;
static const bus_curve_t curve_def = {{500, 2500}, {1200, -100}, 2, 0};
static const node_param_t par_e[] = {
    NODE_PARAM(BUS_PARAM_COOLANT_TRIM, -500, 500, 0, &trim),
    NODE_PARAM(BUS_PARAM_TACH_PPR, 1, 60, 2, &ppr),
    NODE_PARAM_CURVE(BUS_PARAM_COOLANT_CURVE, &curve, &curve_def),
};
static uint16_t node_bits;
static int n_changes;
static uint16_t get_bits(void) { return node_bits; }
static void changed(uint8_t p) { (void)p; n_changes++; }
static const node_cfg_t cfg_e = {BUS_NODE_ENGINE, 7, "ENGINE", ch_e, 4, par_e, 3, get_bits, changed};

static node_svc_t svc;

static void reset_tx(void)
{
    n_tx = 0;
    tx_room = 64;
}

static void boot(void)
{
    reset_tx();
    CHECK(node_svc_begin(&svc, &cfg_e, &hal));
}

static void cfg_set(uint8_t node, uint8_t param, int32_t value, uint8_t seq)
{
    bus_cfg_set_t m;
    m.node_id = node;
    m.param_id = param;
    m.value = value;
    m.seq = seq;
    node_svc_rx(&svc, BUS_ID_CFG_SET, (const uint8_t *)&m, sizeof m);
}

/* Send one CFG_SET and return the ack's status (0xFF = no ack). */
static uint8_t cfg_status;
static int32_t cfg_echo;
static uint8_t cfg(uint8_t param, int32_t value, uint8_t seq)
{
    bus_cfg_ack_t a;
    reset_tx();
    cfg_set(BUS_NODE_ENGINE, param, value, seq);
    cfg_status = 0xFF;
    if (n_tx == 1 && tx[0].id == 0x583 && tx[0].len == 8)
    {
        memcpy(&a, tx[0].d, sizeof a);
        CHECK(a.src_id == 3 && a.param_id == param && a.seq == seq);
        cfg_status = a.status;
        cfg_echo = a.echo;
    }
    return cfg_status;
}

static void request(uint8_t node, uint8_t service, uint8_t a0, uint8_t a1, uint8_t seq)
{
    bus_svc_req_t q;
    memset(&q, 0, sizeof q);
    q.node_id = node;
    q.service = service;
    q.arg0 = a0;
    q.arg1 = a1;
    q.seq = seq;
    reset_tx();
    node_svc_rx(&svc, BUS_ID_SVC_REQ, (const uint8_t *)&q, sizeof q);
    node_svc_poll(&svc);
}

/* ---------------------------- tests -------------------------------------- */
static void test_vectors(void)
{
    static const char *const parts[12] = {
        "30 01 02 03", "CD CC CC 3D", "00 00 00 00", "00 00 20 42", "00 00 02 43", "32 00 01 03",
        "43 6F 6F 6C", "61 6E 74 00", "00 00 00 00", "C2 B0 43 00", "00 00 00 00", "01 00 00 00"};
    bus_wheel_t w = {bus_sat_u16(625), bus_sat_u16(6250), 1, 7};
    bus_engine1_t e1 = {bus_sat_u16(1850), bus_sat_i16(915), 1, 0x2A};
    bus_engine2_t e2 = {bus_sat_u16(310), bus_sat_i16(-52), 1, 0};
    bus_cfg_set_t k = {1, BUS_PARAM_K_SENSOR, 10250, 0x11};
    bus_cfg_ack_t ka = {1, BUS_PARAM_K_SENSOR, 10250, BUS_CFG_OK, 0x11};
    bus_cfg_set_t pt = {3, BUS_PARAM_COOLANT_CURVE, 0, 0x12};
    bus_svc_req_t q = {3, BUS_SVC_STATUS, 0, 0, {0, 0, 0}, 0x21};
    int32_t v;
    uint8_t d[BUS_DESC_LEN];
    int i;

    CHECK(bus_crc16(0xFFFF, (const uint8_t *)"123456789", 9) == 0x29B1);
    CHECK(hex_eq(&w, sizeof w, "71 02 6A 18 01 07"));
    w.wheel_mph_x10 = 0;
    w.vr_hz_x10 = 0;
    w.flags = BUS_FLAG_VALID | BUS_FLAG_SIGNAL_LOST;
    w.seq = 8;
    CHECK(hex_eq(&w, sizeof w, "00 00 00 00 03 08"));
    CHECK(hex_eq(&e1, sizeof e1, "3A 07 93 03 01 2A"));
    e1.coolant_c_x10 = bus_sat_i16(NAN);
    e1.flags = BUS_FLAG_VALID | BUS_FLAG_FAULT;
    e1.seq = 0x2B;
    CHECK(hex_eq(&e1, sizeof e1, "3A 07 00 80 05 2B"));
    CHECK(hex_eq(&e2, sizeof e2, "36 01 CC FF 01 00"));
    CHECK(hex_eq(&k, sizeof k, "01 10 0A 28 00 00 11"));
    CHECK(hex_eq(&ka, sizeof ka, "01 10 0A 28 00 00 00 11"));
    pt.value = bus_curve_pack(2, 1450, 875);
    CHECK(hex_eq(&pt, sizeof pt, "03 34 6B 03 AA 25 12"));
    v = bus_curve_pack(3, 2500, -100);
    CHECK(hex_eq(&v, 4, "9C FF C4 39"));
    pt.value = bus_curve_pack(BUS_CURVE_COMMIT, 0, 5);
    pt.seq = 0x13;
    CHECK(hex_eq(&pt, sizeof pt, "03 34 05 00 00 F0 13"));
    CHECK(hex_eq(&q, sizeof q, "03 01 00 00 00 00 00 21"));

    bus_desc_encode(&ch_e[1], d);
    for (i = 0; i < 12; i++)
        CHECK(hex_eq(d + 4 * i, 4, parts[i]));
    CHECK(bus_desc_crc(ch_a, 3) == 0xFBF9);
    CHECK(bus_desc_crc(ch_e, 4) == 0xF903);
}

static void test_ids(void)
{
    uint8_t n;
    CHECK(bus_classify(0x110, &n) == BUS_CLASS_DATA && n == 1);
    CHECK(bus_classify(0x3FF, &n) == BUS_CLASS_DATA && n == 47);
    CHECK(bus_classify(0x10F, &n) == BUS_CLASS_UNKNOWN && n == 0);
    CHECK(bus_classify(0x400, &n) == BUS_CLASS_UNKNOWN);
    CHECK(bus_classify(0x500, &n) == BUS_CLASS_CFG_SET);
    CHECK(bus_classify(0x501, &n) == BUS_CLASS_UNKNOWN);
    CHECK(bus_classify(0x580, &n) == BUS_CLASS_UNKNOWN);
    CHECK(bus_classify(0x583, &n) == BUS_CLASS_CFG_ACK && n == 3);
    CHECK(bus_classify(0x5B0, &n) == BUS_CLASS_UNKNOWN);
    CHECK(bus_classify(0x600, &n) == BUS_CLASS_SVC_REQ);
    CHECK(bus_classify(0x6AF, &n) == BUS_CLASS_SVC_RESP && n == 47);
    CHECK(bus_classify(0x6B0, &n) == BUS_CLASS_UNKNOWN);
    CHECK(BUS_ID_DATA(BUS_NODE_A, 0) == BUS_ID_WHEEL && BUS_ID_DATA(BUS_NODE_ENGINE, 1) == BUS_ID_ENGINE2);
    CHECK(bus_frame_timeout_ms(20) == 250 && bus_frame_timeout_ms(100) == 300 && bus_frame_timeout_ms(60000) == 5000);
}

static void test_values(void)
{
    bus_desc_t d;
    uint8_t b[BUS_DESC_LEN], f[8] = {0x3A, 0x07, 0x93, 0x03, 0x01, 0x2A, 0, 0};
    float v = 0;
    uint8_t t;

    CHECK(bus_sat_u16(-5) == 0 && bus_sat_u16(1e9f) == 65534 && bus_sat_u16(NAN) == 65535);
    CHECK(bus_sat_i16(-1e9f) == -32767 && bus_sat_i16(1e9f) == 32767 && bus_sat_i16(NAN) == -32768);
    CHECK(bus_sat_u8(300) == 254 && bus_sat_u8(NAN) == 255 && bus_sat_u8(-1) == 0);
    CHECK(bus_sat_i16(-5.5f) == -6 && bus_sat_u16(0.5f) == 1);

    bus_desc_encode(&ch_e[1], b);
    bus_desc_decode(b, &d);
    CHECK(!strcmp(d.name, "Coolant") && d.can_id == 0x130 && d.period_ms == 50 && d.channel_id == 1);
    CHECK(!strcmp(d.unit_label, "\xC2\xB0"
                                "C"));
    CHECK(bus_channel_read(&d, f, 6, &v) && fabsf(v - 91.5f) < 0.001f);
    CHECK(!bus_channel_read(&d, f, 5, &v)); /* too short */
    f[4] = 0;
    CHECK(!bus_channel_read(&d, f, 6, &v)); /* FLAG_VALID clear */
    f[4] = 5;
    f[2] = 0x00;
    f[3] = 0x80;
    CHECK(!bus_channel_read(&d, f, 6, &v)); /* not available ... */
    bus_desc_encode(&ch_e[0], b);
    bus_desc_decode(b, &d);
    CHECK(bus_channel_read(&d, f, 6, &v) && v == 1850); /* ... RPM still valid */

    /* Wheel Signal: 1 = present */
    bus_desc_encode(&ch_a[2], b);
    bus_desc_decode(b, &d);
    CHECK(!strcmp(d.name, "Wheel Signal"));
    f[4] = 0x01;
    CHECK(bus_channel_read(&d, f, 6, &v) && v == 1);
    f[4] = 0x03;
    CHECK(bus_channel_read(&d, f, 6, &v) && v == 0);

    /* Every type: -2 / max raw decodes, the reserved value does not */
    for (t = 0; t <= 5; t++)
    {
        uint8_t g[8] = {0xFE, 0xFE, 0xFE, 0xFE, 0, 0, 1, 0}, sz = bus_type_size(t);
        memset(&d, 0, sizeof d);
        d.type = t;
        d.scale = 1;
        memset(g, 0xFF, sz);
        g[0] = 0xFE;
        CHECK(bus_channel_read(&d, g, 8, &v));
        if (t & 1)
            CHECK(v == -2);
        else
            CHECK(v == (float)(sz == 1 ? 254.0 : sz == 2 ? 65534.0 : 4294967294.0));
        memset(g, t & 1 ? 0 : 0xFF, sz);
        if (t & 1)
            g[sz - 1] = 0x80;
        CHECK(!bus_channel_read(&d, g, 8, &v));
    }
    CHECK(bus_type_size(0) == 1 && bus_type_size(2) == 2 && bus_type_size(5) == 4);
    CHECK(bus_type_size(BUS_TYPE_BIT(7)) == 1 && bus_type_size(7) == 0 && bus_type_size(0x12) == 0);

    /* Descriptor rules */
    bus_desc_encode(&ch_e[0], b);
    bus_desc_decode(b, &d);
    CHECK(bus_desc_check(3, &d) == BUS_DESC_OK);
    CHECK(bus_desc_check(4, &d) == BUS_DESC_BAD); /* not its own ID */
    d.type = 9;
    CHECK(bus_desc_check(3, &d) == BUS_DESC_SKIP);
    d.type = BUS_TYPE_U16;
    d.byte_offset = 5;
    CHECK(bus_desc_check(3, &d) == BUS_DESC_BAD);
    d.byte_offset = 0;
    d.period_ms = 5;
    CHECK(bus_desc_check(3, &d) == BUS_DESC_BAD);
    b[22] = 99;
    b[23] = 99;
    bus_desc_decode(b, &d);
    CHECK(d.style == BUS_STYLE_NUMBER && d.unit_type == BUS_UNIT_NONE);

    bus_put_text(b, 4, "abc\xC2\xB0");
    CHECK(hex_eq(b, 4, "61 62 63 00")); /* character not split */
}

static void test_curve(void)
{
    bus_curve_t c = {{500, 1000, 2500}, {1200, 900, -100}, 3, 0};
    uint8_t i;
    uint16_t mv;
    int16_t y;
    CHECK(bus_curve_ok(&c));
    CHECK(bus_curve_eval(&c, 0) == 1200 && bus_curve_eval(&c, 9999) == -100);
    CHECK(bus_curve_eval(&c, 750) == 1050 && bus_curve_eval(&c, 1000) == 900 && bus_curve_eval(&c, 1750) == 400);
    CHECK(isnan(bus_curve_eval(&c, NAN)));
    c.mv[1] = 500;
    CHECK(!bus_curve_ok(&c));
    c.mv[1] = 1000;
    c.n = 1;
    CHECK(!bus_curve_ok(&c));
    c.n = 11;
    CHECK(!bus_curve_ok(&c));
    bus_curve_unpack(bus_curve_pack(9, 4095, -32767), &i, &mv, &y);
    CHECK(i == 9 && mv == 4095 && y == -32767);
    bus_curve_unpack(bus_curve_pack(15, 0, 10), &i, &mv, &y);
    CHECK(i == 15 && mv == 0 && y == 10);
}

static void test_services(void)
{
    uint16_t crc;
    int i;
    n_store = 0;
    boot();

    /* STATUS, the §12 example */
    request(3, BUS_SVC_STATUS, 0, 0, 0x21);
    CHECK(n_tx == 1 && tx[0].id == 0x683 && hex_eq(tx[0].d, 8, "03 01 00 00 00 00 00 21"));
    node_bits = BUS_ERR_ENGINE_COOLANT;
    request(3, BUS_SVC_STATUS, 0, 0, 0x21);
    CHECK(n_tx == 1 && hex_eq(tx[0].d, 8, "03 01 00 00 01 10 00 21"));
    node_bits = 0x000F; /* a node can't fake the common bits */
    request(3, BUS_SVC_STATUS, 0, 0, 1);
    CHECK(tx[0].d[4] == BUS_STATUS_OKAY);
    node_bits = 0;
    can_err = true;
    request(3, BUS_SVC_STATUS, 0, 0, 1);
    CHECK(tx[0].d[4] == BUS_STATUS_ERROR && tx[0].d[5] == BUS_ERR_CAN);
    can_err = false;

    /* NODE_INFO, addressed and broadcast, after the jitter */
    t_rand = 30;
    for (i = 0; i < 2; i++)
    {
        request(i ? 0xFF : 3, BUS_SVC_NODE_INFO, 0, 0, 5);
        CHECK(n_tx == 0);
        t_now += 29;
        node_svc_poll(&svc);
        CHECK(n_tx == 0);
        t_now += 1;
        node_svc_poll(&svc);
        CHECK(n_tx == 5);
        CHECK(hex_eq(tx[0].d, 8, "03 02 00 00 02 07 04 00"));
        CHECK(hex_eq(tx[1].d, 8, "03 02 00 01 03 F9 00 00"));
        CHECK(hex_eq(tx[2].d, 8, "03 02 00 02 FF EE DD CC"));
        CHECK(hex_eq(tx[3].d, 8, "03 02 00 03 45 4E 47 49"));
        CHECK(hex_eq(tx[4].d, 8, "03 02 00 04 4E 45 00 00"));
    }
    for (i = 0; i < 500; i++) /* never more than 50 ms */
    {
        t_rand = (uint32_t)i;
        request(3, BUS_SVC_NODE_INFO, 0, 0, 5);
        t_now += 50;
        node_svc_poll(&svc);
        CHECK(n_tx == 5);
    }
    t_rand = 0;

    /* All descriptors: reassemble, CRC must match NODE_INFO */
    crc = 0xFFFF;
    for (i = 0; i < 4; i++)
    {
        uint8_t d[BUS_DESC_LEN];
        int p;
        request(3, BUS_SVC_CHANNEL_DESC, (uint8_t)i, 0, 6);
        CHECK(n_tx == 12);
        for (p = 0; p < 12; p++)
        {
            CHECK(tx[p].id == 0x683 && tx[p].d[1] == 3 && tx[p].d[2] == i && tx[p].d[3] == p);
            memcpy(d + 4 * p, tx[p].d + 4, 4);
        }
        crc = bus_crc16(crc, d, sizeof d);
    }
    CHECK(crc == 0xF903);

    /* Queue fills part way: the rest follows, in order, nothing twice */
    request(3, 0x7F, 0, 0, 0);
    reset_tx();
    {
        bus_svc_req_t q = {3, BUS_SVC_CHANNEL_DESC, 1, 0, {0, 0, 0}, 0};
        tx_room = 4;
        node_svc_rx(&svc, BUS_ID_SVC_REQ, (const uint8_t *)&q, sizeof q);
        node_svc_poll(&svc);
        CHECK(n_tx == 4);
        node_svc_poll(&svc);
        CHECK(n_tx == 4);
        tx_room = 60;
        node_svc_poll(&svc);
        CHECK(n_tx == 12);
        for (i = 0; i < 12; i++)
            CHECK(tx[i].d[3] == i);
        node_svc_poll(&svc);
        CHECK(n_tx == 12);
    }

    /* NAKs */
    request(3, 0x7E, 9, 0, 0x44);
    CHECK(n_tx == 1 && hex_eq(tx[0].d, 8, "03 FE 09 00 01 44 00 00"));
    request(3, BUS_SVC_CHANNEL_DESC, 4, 0, 0x45);
    CHECK(n_tx == 1 && hex_eq(tx[0].d, 8, "03 83 04 00 02 45 00 00"));
    request(3, BUS_SVC_PARAM_GET, 0x99, 0, 0x46);
    CHECK(n_tx == 1 && hex_eq(tx[0].d, 8, "03 84 99 00 02 46 00 00"));

    /* Silence: other nodes, broadcast of anything else, wrong length */
    request(1, BUS_SVC_STATUS, 0, 0, 0);
    CHECK(n_tx == 0);
    request(0xFF, BUS_SVC_STATUS, 0, 0, 0);
    CHECK(n_tx == 0);
    request(0xFF, 0x7E, 0, 0, 0);
    CHECK(n_tx == 0);
    {
        bus_svc_req_t q = {3, BUS_SVC_STATUS, 0, 0, {0, 0, 0}, 0};
        node_svc_rx(&svc, BUS_ID_SVC_REQ, (const uint8_t *)&q, 7);
        node_svc_poll(&svc);
        CHECK(n_tx == 0);
    }
}

static void test_config(void)
{
    n_store = n_saves = n_changes = 0;
    boot();
    CHECK(ppr == 2 && trim == 0 && curve.n == 2);
    CHECK(node_svc_err_code(&svc) == 0); /* first boot is not an error */

    CHECK(cfg(BUS_PARAM_TACH_PPR, 4, 1) == BUS_CFG_OK && cfg_echo == 4 && ppr == 4);
    CHECK(n_saves == 1 && n_changes == 1);
    CHECK(cfg(BUS_PARAM_TACH_PPR, 4, 1) == BUS_CFG_OK && n_saves == 1); /* resend: ack again */
    CHECK(cfg(BUS_PARAM_TACH_PPR, 4, 2) == BUS_CFG_OK && n_saves == 1); /* already stored */
    CHECK(cfg(BUS_PARAM_TACH_PPR, 0, 3) == BUS_CFG_BAD_VALUE && cfg_echo == 4 && ppr == 4);
    CHECK(cfg(BUS_PARAM_TACH_PPR, 61, 4) == BUS_CFG_BAD_VALUE && ppr == 4);
    CHECK(cfg(BUS_PARAM_K_SENSOR, 5000, 5) == BUS_CFG_BAD_PARAM && cfg_echo == 0);
    CHECK(cfg(BUS_PARAM_COOLANT_TRIM, -500, 6) == BUS_CFG_OK && trim == -500);
    CHECK(n_saves == 2);
    CHECK(cfg(BUS_PARAM_TACH_PPR, 2, 7) == BUS_CFG_OK && n_saves == 3);

    /* Writing a default that was never stored does store it */
    n_store = n_saves = 0;
    boot();
    CHECK(cfg(BUS_PARAM_TACH_PPR, 2, 1) == BUS_CFG_OK && n_saves == 1);

    /* Broadcast, other node, v1-length frames */
    reset_tx();
    cfg_set(0xFF, BUS_PARAM_TACH_PPR, 6, 1);
    cfg_set(1, BUS_PARAM_TACH_PPR, 6, 1);
    {
        uint8_t v1[8] = {3, BUS_PARAM_TACH_PPR, 6, 0, 0, 0, 0, 1};
        node_svc_rx(&svc, BUS_ID_CFG_SET, v1, 8);
    }
    CHECK(n_tx == 0 && ppr == 2);

    /* Save failure: in use, reported, and a resend retries the save */
    save_ok = false;
    CHECK(cfg(BUS_PARAM_TACH_PPR, 8, 9) == BUS_CFG_SAVE_FAILED && ppr == 8);
    save_ok = true;
    n_saves = 0;
    CHECK(cfg(BUS_PARAM_TACH_PPR, 8, 9) == BUS_CFG_OK && n_saves == 1);

    /* Ack waits for queue room */
    reset_tx();
    tx_room = 0;
    cfg_set(3, BUS_PARAM_TACH_PPR, 10, 10);
    CHECK(n_tx == 0);
    tx_room = 8;
    node_svc_poll(&svc);
    node_svc_poll(&svc);
    CHECK(n_tx == 1 && tx[0].id == 0x583 && hex_eq(tx[0].d, 8, "03 33 0A 00 00 00 00 0A"));

    /* Local set: same rules, and an identical CFG_SET afterwards takes effect */
    CHECK(node_svc_set_local(&svc, BUS_PARAM_TACH_PPR, 12) == BUS_CFG_OK && ppr == 12);
    CHECK(node_svc_set_local(&svc, BUS_PARAM_TACH_PPR, 99) == BUS_CFG_BAD_VALUE);
    CHECK(node_svc_set_local(&svc, BUS_PARAM_COOLANT_CURVE, 1) == BUS_CFG_BAD_PARAM);
    CHECK(cfg(BUS_PARAM_TACH_PPR, 10, 10) == BUS_CFG_OK && ppr == 10);

    /* Survives a reboot; PARAM_GET reads it back */
    ppr = 0;
    boot();
    CHECK(ppr == 10);
    request(3, BUS_SVC_PARAM_GET, BUS_PARAM_TACH_PPR, 0, 0);
    CHECK(n_tx == 1 && hex_eq(tx[0].d, 8, "03 04 33 00 0A 00 00 00"));
    request(3, BUS_SVC_PARAM_GET, BUS_PARAM_TACH_PPR, 1, 0);
    CHECK(tx[0].d[1] == 0x84);

    /* Stored value out of range → default + status bit, cleared by a good write */
    {
        int32_t bad = 1000;
        memcpy(find_slot("p33")->d, &bad, 4);
    }
    boot();
    CHECK(ppr == 2 && node_svc_err_code(&svc) == BUS_ERR_PARAM);
    CHECK(cfg(BUS_PARAM_TACH_PPR, 3, 1) == BUS_CFG_OK && node_svc_err_code(&svc) == 0);

    /* NVS unreadable → defaults + status bit */
    load_fail = true;
    boot();
    CHECK(ppr == 2 && node_svc_err_code(&svc) == BUS_ERR_NVS);
    load_fail = false;
}

static uint8_t point(uint8_t i, uint16_t mv, int16_t y, uint8_t seq)
{
    return cfg(BUS_PARAM_COOLANT_CURVE, bus_curve_pack(i, mv, y), seq);
}
static uint8_t commit(int16_t n, uint8_t seq) { return point(BUS_CURVE_COMMIT, 0, n, seq); }

static void test_curve_upload(void)
{
    n_store = n_saves = 0;
    boot();

    CHECK(commit(2, 1) == BUS_CFG_BAD_VALUE); /* nothing staged */
    CHECK(cfg_echo == bus_curve_pack(BUS_CURVE_COMMIT, 0, 2));

    /* Out of order, staged only */
    CHECK(point(2, 3000, -50, 2) == BUS_CFG_OK);
    CHECK(point(0, 400, 1300, 3) == BUS_CFG_OK);
    CHECK(point(1, 1450, 875, 4) == BUS_CFG_OK);
    CHECK(curve.n == 2 && n_saves == 0);
    CHECK(commit(3, 5) == BUS_CFG_OK && curve.n == 3 && curve.mv[1] == 1450 && n_saves == 1);
    CHECK(commit(3, 5) == BUS_CFG_OK && n_saves == 1); /* lost ack: resend */
    CHECK(commit(3, 6) == BUS_CFG_BAD_VALUE);          /* staging gone */

    /* Missing point, non-increasing mV, bad counts: old curve stays */
    point(0, 400, 1300, 7);
    point(2, 3000, -50, 8);
    CHECK(commit(3, 9) == BUS_CFG_BAD_VALUE && curve.n == 3);
    point(0, 400, 1300, 10);
    point(1, 400, 1000, 11);
    CHECK(commit(2, 12) == BUS_CFG_BAD_VALUE && curve.n == 3);
    point(0, 400, 1300, 13);
    CHECK(commit(1, 14) == BUS_CFG_BAD_VALUE);
    CHECK(commit(11, 15) == BUS_CFG_BAD_VALUE && commit(-1, 16) == BUS_CFG_BAD_VALUE);
    CHECK(point(10, 1, 1, 17) == BUS_CFG_BAD_VALUE && point(0, 1, BUS_NA_I16, 18) == BUS_CFG_BAD_VALUE);

    /* Staging expires after 30 s */
    point(0, 400, 1300, 19);
    point(1, 900, 1000, 20);
    t_now += 30001;
    CHECK(commit(2, 21) == BUS_CFG_BAD_VALUE && curve.n == 3);
    /* ... and an expired first half can't complete a new upload */
    point(0, 400, 1300, 22);
    t_now += 30001;
    point(1, 900, 1000, 23);
    CHECK(commit(2, 24) == BUS_CFG_BAD_VALUE && curve.n == 3);

    /* Power cut mid-upload: old curve after reboot */
    point(0, 100, 1, 25);
    memset(&curve, 0, sizeof curve);
    boot();
    CHECK(curve.n == 3 && curve.y[2] == -50);

    /* Full ten points, read back */
    {
        uint8_t i;
        for (i = 0; i < 10; i++)
            CHECK(point(i, (uint16_t)(100 + 400 * i), (int16_t)(1300 - 150 * i), (uint8_t)(30 + i)) == BUS_CFG_OK);
        CHECK(commit(10, 40) == BUS_CFG_OK && curve.n == 10);
        request(3, BUS_SVC_PARAM_GET, BUS_PARAM_COOLANT_CURVE, BUS_CURVE_COMMIT, 0);
        CHECK(n_tx == 1 && hex_eq(tx[0].d, 8, "03 04 34 0F 0A 00 00 F0"));
        for (i = 0; i < 10; i++)
        {
            int32_t v, want = bus_curve_pack(i, (uint16_t)(100 + 400 * i), (int16_t)(1300 - 150 * i));
            request(3, BUS_SVC_PARAM_GET, BUS_PARAM_COOLANT_CURVE, i, 0);
            memcpy(&v, tx[0].d + 4, 4);
            CHECK(n_tx == 1 && tx[0].d[3] == i && v == want);
        }
        request(3, BUS_SVC_PARAM_GET, BUS_PARAM_COOLANT_CURVE, 10, 0);
        CHECK(tx[0].d[1] == 0x84);
    }
}

static void test_frames(void)
{
    node_frame_t f = NODE_FRAME(BUS_ID_ENGINE1, 50, 5);
    bus_engine1_t e = {1850, 915, 0, 0};
    int i, sent = 0;
    t_now = 0xFFFFFF00u; /* millis() wraps during the test */
    boot();
    CHECK(!node_frame_due(&svc, &f));
    t_now += 5;
    CHECK(node_frame_due(&svc, &f) && !node_frame_due(&svc, &f));
    for (i = 0; i < 1000; i++)
    {
        t_now++;
        sent += node_frame_due(&svc, &f);
    }
    CHECK(sent == 20);
    t_now += 500; /* stalled: one frame, no burst */
    CHECK(node_frame_due(&svc, &f) && !node_frame_due(&svc, &f));
    t_now += 49;
    CHECK(!node_frame_due(&svc, &f));
    t_now += 1;
    CHECK(node_frame_due(&svc, &f));

    reset_tx();
    f.seq = 0x2A;
    CHECK(node_frame_send(&svc, &f, &e, sizeof e, BUS_FLAG_VALID));
    CHECK(tx[0].id == 0x130 && tx[0].len == 6 && hex_eq(tx[0].d, 6, "3A 07 93 03 01 2A"));
    tx_room = 0;
    CHECK(!node_frame_send(&svc, &f, &e, sizeof e, BUS_FLAG_VALID) && f.seq == 0x2B); /* skipped */
    tx_room = 9;
    f.seq = 255;
    CHECK(node_frame_send(&svc, &f, &e, sizeof e, BUS_FLAG_VALID) && f.seq == 0);
}

static void test_tables(void)
{
    node_cfg_t c = cfg_e;
    bus_channel_t ch[2];
    node_svc_t n;
    ch[0] = ch_e[0];
    ch[1] = ch_e[1];
    c.channels = ch;
    c.n_channels = 2;
    CHECK(node_svc_begin(&n, &c, &hal));
    ch[1].channel_id = 0;
    CHECK(!node_svc_begin(&n, &c, &hal)); /* duplicate channel_id */
    ch[1] = ch_e[1];
    ch[1].period_ms = 60;
    CHECK(!node_svc_begin(&n, &c, &hal)); /* same frame, different period */
    ch[1] = ch_e[1];
    ch[1].can_id = 0x110;
    CHECK(!node_svc_begin(&n, &c, &hal)); /* someone else's ID */
    ch[1] = ch_e[1];
    ch[1].name = "Thirteen chrs";
    CHECK(!node_svc_begin(&n, &c, &hal));
    c.n_channels = 0;
    CHECK(!node_svc_begin(&n, &c, &hal));
    c.n_channels = 1;
    c.node_id = 48;
    CHECK(!node_svc_begin(&n, &c, &hal));
}

int main(void)
{
    test_vectors();
    test_ids();
    test_values();
    test_curve();
    test_services();
    test_config();
    test_curve_upload();
    test_frames();
    test_tables();
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails != 0;
}
