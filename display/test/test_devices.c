/*
 * The speedometer's device code (core/devices.c) talking to real node code
 * (shared/node_svc.h) over a simulated bus. Build: see shared/test/run.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include "devices.h"
#include "node_svc.h"
#include "check.h"

static uint32_t now;
static devices_t dv;

/* ---------------------------- bus --------------------------------------- */
typedef struct
{
    uint16_t id;
    uint8_t len, d[8];
    int from; /* node index, -1 = speedometer */
    uint32_t t;
} fr_t;
static fr_t q[512];
static int nq;
static int count_id[0x800]; /* frames seen, by ID */

static void put(uint16_t id, const uint8_t *d, uint8_t len, int from)
{
    if (nq >= 512)
        return;
    q[nq].id = id;
    q[nq].len = len;
    memcpy(q[nq].d, d, len);
    q[nq].from = from;
    q[nq].t = now + 1;
    nq++;
}

/* ---------------------------- nodes ------------------------------------- */
static const bus_channel_t ch_a[] = {
    {"Wheel Speed", BUS_ID_WHEEL, 0, BUS_TYPE_U16, 0.1f, 0, BUS_UNIT_SPEED, "mph", 0, 160, BUS_STYLE_NUMBER, 20, 0},
    {"VR Freq", BUS_ID_WHEEL, 2, BUS_TYPE_U16, 0.1f, 0, BUS_UNIT_FREQ, "Hz", 0, 2000, BUS_STYLE_NUMBER, 20, 1},
    {"Wheel Signal", BUS_ID_WHEEL, 4, BUS_TYPE_BIT(1), -1, 1, BUS_UNIT_NONE, "", 0, 1, BUS_STYLE_SYMBOL, 20, 2},
};
static const bus_channel_t ch_e[] = {
    {"RPM", BUS_ID_ENGINE1, 0, BUS_TYPE_U16, 1, 0, BUS_UNIT_RPM, "rpm", 0, 6000, BUS_STYLE_ARC_GAUGE, 50, 0},
    {"Coolant", BUS_ID_ENGINE1, 2, BUS_TYPE_I16, 0.1f, 0, BUS_UNIT_TEMP, "C", 40, 130, BUS_STYLE_ARC_GAUGE, 50, 1},
    {"Oil Press", BUS_ID_ENGINE2, 0, BUS_TYPE_U16, 1, 0, BUS_UNIT_PRESSURE, "kPa", 0, 700, BUS_STYLE_ARC_GAUGE, 100, 2},
    {"Oil Temp", BUS_ID_ENGINE2, 2, BUS_TYPE_I16, 0.1f, 0, BUS_UNIT_TEMP, "C", 40, 150, BUS_STYLE_ARC_GAUGE, 100, 3},
};
static int32_t ka, ppr;
static bus_curve_t curve;
static const bus_curve_t curve_def = {{500, 2500}, {1200, -100}, 2, 0};
static const node_param_t par_a[] = {NODE_PARAM(BUS_PARAM_K_SENSOR, 500, 50000, 5000, &ka)};
static const node_param_t par_e[] = {NODE_PARAM(BUS_PARAM_TACH_PPR, 1, 60, 2, &ppr),
                                     NODE_PARAM_CURVE(BUS_PARAM_COOLANT_CURVE, &curve, &curve_def)};
static uint16_t bits_e;
static uint16_t get_bits(void) { return bits_e; }
static node_cfg_t cfg_a = {BUS_NODE_A, 1, "NODE A", ch_a, 3, par_a, 1, NULL, NULL};
static node_cfg_t cfg_e = {BUS_NODE_ENGINE, 1, "ENGINE", ch_e, 4, par_e, 2, get_bits, NULL};

typedef struct
{
    node_hal_t hal;
    node_svc_t svc;
    node_frame_t f1, f2;
    bool on;       /* powered */
    bool mute;     /* answers but sends no data */
    bool no_f2;    /* one frame missing */
    bool deaf;     /* sends data, answers nothing */
    bool frozen;   /* seq stuck */
    bool na;       /* oil pressure "not available" */
    int drop;      /* drop this many service replies */
    uint32_t rnd;
    int flash_n;
    struct
    {
        char key[4];
        uint8_t d[64];
        size_t len;
    } flash[4];
    bool is_engine;
} sim_node_t;
static sim_node_t n[3]; /* 0 = NODE A, 1 = ENGINE, 2 = spare */

static uint32_t hm(void *c) { (void)c; return now; }
static uint32_t hr(void *c) { return ((sim_node_t *)c)->rnd; }
static bool he(void *c) { (void)c; return false; }
static bool hs(void *c, uint16_t id, const uint8_t *d, uint8_t len, bool is_data)
{
    sim_node_t *s = (sim_node_t *)c;
    if (!is_data && s->drop > 0)
    {
        s->drop--;
        return true;
    }
    put(id, d, len, (int)(s - n));
    return true;
}
static node_load_t hl(void *c, const char *key, void *buf, size_t len)
{
    sim_node_t *s = (sim_node_t *)c;
    int i;
    for (i = 0; i < s->flash_n; i++)
        if (!strcmp(s->flash[i].key, key))
        {
            memcpy(buf, s->flash[i].d, len);
            return NODE_LOAD_OK;
        }
    return NODE_LOAD_MISSING;
}
static bool hw(void *c, const char *key, const void *buf, size_t len)
{
    sim_node_t *s = (sim_node_t *)c;
    int i;
    for (i = 0; i < s->flash_n && strcmp(s->flash[i].key, key); i++)
        ;
    if (i == s->flash_n)
        s->flash_n++;
    strcpy(s->flash[i].key, key);
    memcpy(s->flash[i].d, buf, len);
    s->flash[i].len = len;
    return true;
}

static void power(sim_node_t *s, const node_cfg_t *c, uint32_t serial)
{
    const uint32_t r = s->rnd;
    const int nf = s->flash_n;
    (void)r;
    (void)nf;
    s->hal.ctx = s;
    s->hal.serial = serial;
    s->hal.millis = hm;
    s->hal.random = hr;
    s->hal.send = hs;
    s->hal.can_errors = he;
    s->hal.load = hl;
    s->hal.save = hw;
    s->is_engine = c->node_id == BUS_NODE_ENGINE;
    memset(&s->f1, 0, sizeof s->f1);
    memset(&s->f2, 0, sizeof s->f2);
    s->f1.id = s->is_engine ? BUS_ID_ENGINE1 : BUS_ID_WHEEL;
    s->f1.period_ms = s->is_engine ? 50 : 20;
    s->f2.id = BUS_ID_ENGINE2;
    s->f2.period_ms = 100;
    s->on = true;
    CHECK(node_svc_begin(&s->svc, c, &s->hal));
}

static void node_step(sim_node_t *s)
{
    if (!s->on)
        return;
    node_svc_poll(&s->svc);
    if (s->mute)
        return;
    if (node_frame_due(&s->svc, &s->f1))
    {
        if (s->is_engine)
        {
            bus_engine1_t e = {1850, 915, 0, 0};
            node_frame_send(&s->svc, &s->f1, &e, sizeof e, BUS_FLAG_VALID);
        }
        else
        {
            bus_wheel_t w = {625, 6250, 0, 0};
            node_frame_send(&s->svc, &s->f1, &w, sizeof w, BUS_FLAG_VALID);
        }
        if (s->frozen)
            s->f1.seq--;
    }
    if (s->is_engine && !s->no_f2 && node_frame_due(&s->svc, &s->f2))
    {
        bus_engine2_t e = {310, 900, 0, 0};
        if (s->na)
            e.oil_kpa = 0xFFFF;
        node_frame_send(&s->svc, &s->f2, &e, sizeof e, (uint8_t)(BUS_FLAG_VALID | (s->na ? BUS_FLAG_FAULT : 0)));
        if (s->frozen)
            s->f2.seq--;
    }
}

/* ---------------------------- speedometer side -------------------------- */
static struct
{
    char key[8];
    uint8_t d[2048];
    size_t len;
} nvs[32];
static int n_nvs, n_saves;
static dev_event_t ev[256];
static int n_ev;

static bool ds(void *c, uint16_t id, const uint8_t *d, uint8_t len)
{
    (void)c;
    put(id, d, len, -1);
    return true;
}
static int slot(const char *key)
{
    int i;
    for (i = 0; i < n_nvs; i++)
        if (!strcmp(nvs[i].key, key))
            return i;
    return -1;
}
static bool dsave(void *c, const char *key, const void *buf, size_t len)
{
    int i = slot(key);
    (void)c;
    if (i < 0)
        i = n_nvs++;
    strcpy(nvs[i].key, key);
    memcpy(nvs[i].d, buf, len);
    nvs[i].len = len;
    n_saves++;
    return true;
}
static size_t dload(void *c, const char *key, void *buf, size_t cap)
{
    const int i = slot(key);
    (void)c;
    if (i < 0 || nvs[i].len > cap)
        return 0;
    memcpy(buf, nvs[i].d, nvs[i].len);
    return nvs[i].len;
}
static void derase(void *c, const char *key)
{
    const int i = slot(key);
    (void)c;
    if (i >= 0)
        nvs[i] = nvs[--n_nvs];
}
static void devent(void *c, const dev_event_t *e)
{
    (void)c;
    if (n_ev < 256)
        ev[n_ev++] = *e;
}
static const dev_hal_t dhal = {NULL, ds, dsave, dload, derase, devent};

static int events(dev_event_type_t t, uint8_t node)
{
    int i, k = 0;
    for (i = 0; i < n_ev; i++)
        k += ev[i].type == t && (node == 0 || ev[i].node == node);
    return k;
}
static const dev_event_t *last(dev_event_type_t t)
{
    int i;
    for (i = n_ev - 1; i >= 0; i--)
        if (ev[i].type == t)
            return &ev[i];
    return NULL;
}

static bool ign = true, acc = true;
static void run(uint32_t ms)
{
    while (ms--)
    {
        int i, k;
        now++;
        for (i = 0; i < 3; i++)
            node_step(&n[i]);
        for (i = 0; i < nq;)
        {
            if ((int32_t)(now - q[i].t) < 0)
            {
                i++;
                continue;
            }
            {
                const fr_t f = q[i];
                memmove(&q[i], &q[i + 1], sizeof q[0] * (size_t)(--nq - i));
                count_id[f.id]++;
                if (f.from >= 0)
                    dev_rx(&dv, f.id, false, false, f.d, f.len, now);
                else
                    for (k = 0; k < 3; k++)
                        if (n[k].on && !n[k].deaf)
                            node_svc_rx(&n[k].svc, f.id, f.d, f.len);
            }
        }
        if (now % 10 == 0)
            dev_poll(&dv, ign, acc, now);
    }
}
static void speedo_boot(void)
{
    nq = 0;
    n_ev = 0;
    memset(count_id, 0, sizeof count_id);
    dev_init(&dv, &dhal, now);
}

static float val(uint8_t node, uint8_t ch)
{
    float v = -1;
    return dev_read(&dv, node, ch, &v) == CH_OK ? v : NAN;
}

int main(void)
{
    float v;
    int i;
    device_t *e;

    n[0].rnd = 7;
    n[1].rnd = 33;
    power(&n[0], &cfg_a, 0xA0000001u);
    power(&n[1], &cfg_e, 0xE0000001u);

    /* First ever boot: both found by listening, described, stored, no CAN light */
    speedo_boot();
    run(2000);
    CHECK(dv.n_dev == 2 && events(DEV_EV_NEW, 1) == 1 && events(DEV_EV_NEW, 3) == 1);
    e = dev_find(&dv, 3);
    CHECK(e && !strcmp(e->name, "ENGINE") && e->serial == 0xE0000001u && e->n_ch == 4 && e->n_frames == 2);
    CHECK(fabsf(val(1, 0) - 62.5f) < 0.01f && val(3, 0) == 1850 && fabsf(val(3, 1) - 91.5f) < 0.01f);
    CHECK(val(3, 2) == 310 && val(1, 2) == 1);
    CHECK(dev_read(&dv, 3, 9, &v) == CH_NONE && dev_read(&dv, 9, 0, &v) == CH_NONE);
    CHECK(!dev_can_light(&dv) && e->state == DEV_UNKNOWN);
    run(8000);
    CHECK(!dev_can_light(&dv) && e->state == DEV_ONLINE && dev_lost_frames(e) == 0);
    CHECK(count_id[0x600] < 20 && events(DEV_EV_STATUS, 0) == 0); /* never polled */

    /* Second boot: descriptors come from the store, only NODE_INFO is asked */
    n_saves = 0;
    speedo_boot();
    CHECK(dv.n_dev == 2);
    run(200);
    CHECK(val(3, 0) == 1850);
    run(9000);
    CHECK(n_saves == 0 && events(DEV_EV_NEW, 0) == 0 && count_id[0x600] == 3); /* 2 nodes + scan */
    CHECK(!dev_can_light(&dv));
    e = dev_find(&dv, 3);

    /* Unplug: CAN light within the timeout, one automatic STATUS, then back after 1 s */
    n_ev = 0;
    n[1].on = false;
    run(400);
    CHECK(dev_can_light(&dv) && e->state == DEV_OFFLINE && dev_read(&dv, 3, 0, &v) == CH_STALE);
    run(5000);
    CHECK(events(DEV_EV_LOST, 3) >= 1 && events(DEV_EV_STATUS, 3) == 1 && e->status == DEV_ST_NO_RESPONSE);
    n[1].on = true;
    run(900);
    CHECK(dev_can_light(&dv));
    run(400);
    CHECK(!dev_can_light(&dv) && events(DEV_EV_BACK, 3) == 1);
    run(1000);
    CHECK(events(DEV_EV_REPLACED, 0) == 0);

    /* Alive but not sending */
    n_ev = 0;
    n[1].mute = true;
    run(1500);
    CHECK(e->status == DEV_ST_OKAY && dev_can_light(&dv));
    n[1].mute = false;
    run(2500);
    CHECK(!dev_can_light(&dv));

    /* Only the oil frame stops: partial, named, RPM still shown */
    n_ev = 0;
    n[1].no_f2 = true;
    bits_e = BUS_ERR_ENGINE_OILP;
    run(1500);
    CHECK(e->state == DEV_PARTIAL && dev_can_light(&dv) && val(3, 0) == 1850 && isnan(val(3, 2)));
    CHECK(events(DEV_EV_LOST, 3) == 1 && last(DEV_EV_LOST)->arg == BUS_ID_ENGINE2);
    CHECK(e->status == DEV_ST_ERROR && e->err_code == BUS_ERR_ENGINE_OILP);
    /* ... then the rest too: reported again, but still one STATUS */
    n[1].on = false;
    run(1500);
    CHECK(e->state == DEV_OFFLINE && events(DEV_EV_LOST, 3) == 2 && events(DEV_EV_STATUS, 3) == 1);
    n[1].on = true;
    n[1].no_f2 = false;
    bits_e = 0;
    run(2500);
    CHECK(!dev_can_light(&dv));

    /* Frozen seq counts as lost */
    n[0].frozen = true;
    run(800);
    CHECK(dev_find(&dv, 1)->state == DEV_OFFLINE && isnan(val(1, 0)));
    n[0].frozen = false;
    run(2000);
    CHECK(!dev_can_light(&dv));

    /* Sensor fault: that channel only; CAN only through an enabled warning */
    n[1].na = true;
    run(300);
    CHECK(dev_read(&dv, 3, 2, &v) == CH_FAULT && val(3, 3) == 90 && !dev_can_light(&dv));
    CHECK(dev_flags(&dv, 3, 2) & BUS_FLAG_FAULT);
    dv.warn_fault = true;
    CHECK(dev_can_light(&dv));
    dv.warn_fault = false;
    n[1].na = false;
    run(300);

    /* Cranking: ACC drops with IGN on, nodes reboot. No light, no notification. */
    n_ev = 0;
    acc = false;
    n[0].on = n[1].on = false;
    run(3000);
    CHECK(!dev_can_light(&dv) && isnan(val(3, 0)));
    acc = true;
    run(1500);
    power(&n[0], &cfg_a, 0xA0000001u);
    power(&n[1], &cfg_e, 0xE0000001u);
    run(12000);
    CHECK(!dev_can_light(&dv) && events(DEV_EV_LOST, 0) == 0 && e->state == DEV_ONLINE);

    /* IGN off: missing nodes are expected. IGN on: 8 s grace, then the light. */
    ign = false;
    n[1].on = false;
    run(20000);
    CHECK(!dev_can_light(&dv));
    ign = true;
    run(7900);
    CHECK(!dev_can_light(&dv));
    run(300);
    CHECK(dev_can_light(&dv));
    power(&n[1], &cfg_e, 0xE0000001u);
    run(3000);
    CHECK(!dev_can_light(&dv));

    /* A stored device that never appears lights CAN after the grace period */
    n[1].on = false;
    speedo_boot();
    run(8500);
    CHECK(dev_can_light(&dv) && dev_find(&dv, 3)->state == DEV_OFFLINE);
    /* A bus problem alone also does */
    n[1].on = true;
    run(2000);
    CHECK(!dev_can_light(&dv));
    dev_set_bus_bad(&dv, true);
    CHECK(dev_can_light(&dv));
    dev_set_bus_bad(&dv, false);

    /* Forget: gone, and found again as new */
    n_ev = 0;
    dev_forget(&dv, 1);
    CHECK(dv.n_dev == 1 && slot("d01") < 0);
    run(1000);
    CHECK(dv.n_dev == 2 && events(DEV_EV_NEW, 1) == 1 && fabsf(val(1, 0) - 62.5f) < 0.01f);

    /* Config, read back */
    n_ev = 0;
    CHECK(dev_cfg_set(&dv, 1, BUS_PARAM_K_SENSOR, 10250));
    run(200);
    CHECK(ka == 10250 && events(DEV_EV_CFG, 1) == 1 && last(DEV_EV_CFG)->arg == BUS_CFG_OK);
    dev_cfg_set(&dv, 1, BUS_PARAM_K_SENSOR, 1);
    run(200);
    CHECK(ka == 10250 && last(DEV_EV_CFG)->arg == BUS_CFG_BAD_VALUE);
    dev_param_get(&dv, 1, BUS_PARAM_K_SENSOR, 0);
    run(200);
    CHECK(last(DEV_EV_PARAM)->arg == 0 && last(DEV_EV_PARAM)->value == 10250);
    dev_param_get(&dv, 1, 0x77, 0);
    run(200);
    CHECK(last(DEV_EV_PARAM)->arg == 1);
    {
        bus_curve_t c = {{400, 1450, 3000}, {1300, 875, -50}, 3, 0};
        n_ev = 0;
        CHECK(dev_cfg_curve(&dv, 3, BUS_PARAM_COOLANT_CURVE, &c));
        CHECK(dev_cfg_set(&dv, 3, BUS_PARAM_TACH_PPR, 4));
        dev_param_get(&dv, 3, BUS_PARAM_TACH_PPR, 0); /* waits for the config above */
        run(500);
        CHECK(curve.n == 3 && curve.y[1] == 875 && ppr == 4);
        CHECK(events(DEV_EV_CFG, 3) == 2 && last(DEV_EV_PARAM)->value == 4);
        c.mv[1] = 100;
        CHECK(!dev_cfg_curve(&dv, 3, BUS_PARAM_COOLANT_CURVE, &c)); /* refused here already */
    }
    /* Lost ack: resent with the same seq, one result */
    n_ev = 0;
    n[0].drop = 2;
    dev_cfg_set(&dv, 1, BUS_PARAM_K_SENSOR, 9000);
    run(1700);
    CHECK(ka == 9000 && events(DEV_EV_CFG, 1) == 1 && last(DEV_EV_CFG)->arg == BUS_CFG_OK);
    n[0].drop = 99;
    dev_cfg_set(&dv, 1, BUS_PARAM_K_SENSOR, 9100);
    run(2500);
    CHECK(last(DEV_EV_CFG)->arg == DEV_CFG_NO_ACK);
    n[0].drop = 0;

    /* Replaced board: notified, bindings kept, calibration restored on request */
    n_ev = 0;
    n[1].on = false;
    run(1000);
    n[1].flash_n = 0;
    power(&n[1], &cfg_e, 0xE0000002u);
    CHECK(ppr == 2 && curve.n == 2);
    /* a swap needs a power cycle: the dash restarts too */
    speedo_boot();
    run(3000);
    e = dev_find(&dv, 3);
    CHECK(events(DEV_EV_REPLACED, 3) == 1 && events(DEV_EV_DUPLICATE, 0) == 0 && e->serial == 0xE0000002u);
    CHECK(val(3, 2) == 310 && ppr == 2);
    CHECK(dev_restore(&dv, 3) == 2);
    run(800);
    CHECK(ppr == 4 && curve.n == 3 && curve.mv[2] == 3000 && curve.y[2] == -50);

    /* Re-flashed with another channel table: re-read, old IDs still work */
    {
        static bus_channel_t ch2[3];
        node_cfg_t c2 = cfg_e;
        ch2[0] = ch_e[2];
        ch2[1] = ch_e[0];
        ch2[2] = ch_e[3];
        c2.channels = ch2;
        c2.n_channels = 3;
        n_ev = 0;
        power(&n[1], &c2, 0xE0000002u);
        speedo_boot();
        run(3000);
        e = dev_find(&dv, 3);
        CHECK(events(DEV_EV_CHANGED, 3) == 1 && e->n_ch == 3);
        CHECK(val(3, 0) == 1850 && val(3, 2) == 310 && isnan(val(3, 1)));
        power(&n[1], &cfg_e, 0xE0000002u);
        speedo_boot();
        run(3000);
        CHECK(dev_find(&dv, 3)->n_ch == 4);
    }

    /* A lost descriptor part: the request is repeated */
    dev_forget(&dv, 3);
    while (!(dv.req_active && dv.req.type == 2)) /* fetching descriptors */
        run(1);
    n[1].drop = 3;
    run(4000);
    CHECK(dev_find(&dv, 3) && val(3, 0) == 1850);
    CHECK(dv.n_foreign == 0);

    /* Descriptors that don't match their CRC: tried twice, then non-compliant */
    dev_forget(&dv, 3);
    n[1].svc.desc_crc ^= 1u;
    run(4000);
    CHECK(!dev_find(&dv, 3) && dv.n_foreign == 1 && dv.foreign[0].kind == FOREIGN_NODE);
    n[1].on = false;
    run(6000);
    power(&n[1], &cfg_e, 0xE0000002u);
    run(4000);
    CHECK(dev_find(&dv, 3) && dv.n_foreign == 0);

    /* Another board under the same ID while running: noticed when it comes back */
    n[1].on = false;
    run(1000);
    power(&n[1], &cfg_e, 0xE0000005u);
    run(4000);
    CHECK(dev_find(&dv, 3)->duplicate);
    power(&n[1], &cfg_e, 0xE0000002u);

    /* Duplicate node ID: two ENGINEs, replies spread by jitter */
    n_ev = 0;
    n[2].rnd = 11;
    power(&n[2], &cfg_e, 0xE0000009u);
    n[2].mute = true; /* data collisions are the controller's business */
    speedo_boot();
    run(10000);
    e = dev_find(&dv, 3);
    CHECK(e->duplicate && events(DEV_EV_DUPLICATE, 3) == 1 && dev_can_light(&dv));
    CHECK((e->serial_now == 0xE0000002u && e->serial_dup == 0xE0000009u) ||
          (e->serial_now == 0xE0000009u && e->serial_dup == 0xE0000002u));
    CHECK(dev_read(&dv, 3, 0, &v) == CH_INVALID);
    dev_ack_duplicate(&dv, 3);
    CHECK(!dev_can_light(&dv));
    n[2].on = false;
    speedo_boot();
    run(9000);
    CHECK(!dev_find(&dv, 3)->duplicate && !dev_can_light(&dv));

    /* Non-compliant: sends data but doesn't answer */
    n_ev = 0;
    {
        node_cfg_t c9 = cfg_a;
        static bus_channel_t ch9[1];
        ch9[0] = ch_a[0];
        ch9[0].can_id = 0x190;
        c9.node_id = 9;
        c9.channels = ch9;
        c9.n_channels = 1;
        c9.n_params = 0;
        power(&n[2], &c9, 0x99u);
        n[2].mute = false;
        n[2].deaf = true;
        n[2].f1.id = 0x190;
        run(2000);
        CHECK(events(DEV_EV_FOREIGN, 9) == 1 && dev_can_light(&dv) && !dev_find(&dv, 9));
        CHECK(dv.n_foreign == 1 && dv.foreign[0].kind == FOREIGN_NODE && dv.foreign[0].key == 9);
        i = count_id[0x600];
        run(5000);
        CHECK(count_id[0x600] == i); /* not pestered */
        dev_ack_foreign(&dv, 0);
        CHECK(!dev_can_light(&dv));
        speedo_boot();
        run(12000);
        CHECK(!dev_can_light(&dv) && events(DEV_EV_FOREIGN, 0) == 0); /* remembered */
        /* Goes quiet, comes back fixed: accepted */
        n[2].on = false;
        run(6000);
        n[2].deaf = false;
        n[2].on = true;
        run(2000);
        CHECK(dev_find(&dv, 9) && dv.n_foreign == 0 && slot("foreign") < 0);
        n[2].on = false;
        dev_forget(&dv, 9);
    }
    /* Other protocol version, IDs outside the map, extended, remote, our own ID */
    {
        static const uint8_t z[8] = {3, 0, 0, 0, 0, 0, 0, 0};
        static const uint16_t bad[] = {0x100, 0x200 - 0x1FF, 0x400, 0x500, 0x501, 0x600, 0x7FF};
        speedo_boot();
        run(8500);
        CHECK(!dev_can_light(&dv));
        for (i = 0; i < 7; i++)
            dev_rx(&dv, bad[i], false, false, z, 8, now);
        dev_rx(&dv, 0x12345, true, false, z, 8, now);
        dev_rx(&dv, 0x110, false, true, z, 0, now);
        dev_rx(&dv, 0x155, false, false, z, 8, now);
        CHECK(dv.n_foreign == 10 && dev_can_light(&dv));
        for (i = 0; i < 10; i++)
            dev_ack_foreign(&dv, (uint8_t)i);
        CHECK(!dev_can_light(&dv));
        speedo_boot();
        run(9000);
        CHECK(dv.n_foreign == 9); /* "our own ID" is not remembered */
        dev_rx(&dv, 0x155, false, false, z, 8, now);
        CHECK(dev_can_light(&dv));
        for (i = 0; i < 100; i++) /* table full: no overflow */
            dev_rx(&dv, 0x10000u + (uint32_t)i, true, false, z, 8, now);
        CHECK(dv.n_foreign == DEV_MAX_FOREIGN);
    }
    derase(NULL, "foreign");

    /* Version mismatch */
    speedo_boot();
    {
        bus_svc_resp_t r;
        uint8_t z[6] = {0, 0, 0, 0, 1, 1};
        memset(&r, 0, sizeof r);
        dev_rx(&dv, 0x1A0, false, false, z, 6, now); /* node 10 */
        run(20);
        r.src_id = 10;
        r.service = BUS_SVC_NODE_INFO;
        for (i = 0; i < 5; i++)
        {
            /* node 10's turn comes after the known ones: answer every request */
            int k;
            for (k = 0; k < 60; k++)
            {
                uint8_t p;
                for (p = 0; p < 5; p++)
                {
                    uint8_t b[8];
                    r.part = p;
                    memset(r.data, 0, 4);
                    if (p == 0)
                        r.data[0] = 3;
                    memcpy(b, &r, 8);
                    dev_rx(&dv, 0x68A, false, false, b, 8, now);
                }
                run(10);
            }
        }
        CHECK(dv.n_foreign == 1 && dv.foreign[0].kind == FOREIGN_VERSION && dv.foreign[0].info == 3);
    }

    /* Corrupt stored record: ignored, device found again */
    speedo_boot();
    nvs[slot("d03")].d[0] = 99;
    speedo_boot();
    CHECK(dv.n_dev == 1);
    run(2000);
    CHECK(dv.n_dev == 2 && val(3, 0) == 1850);

    /* millis() wraps while running */
    now = 0xFFFFFFFFu - 4000u;
    power(&n[0], &cfg_a, 0xA0000001u);
    power(&n[1], &cfg_e, 0xE0000002u);
    speedo_boot();
    run(15000);
    CHECK(!dev_can_light(&dv) && val(1, 2) == 1 && events(DEV_EV_LOST, 0) == 0);

    return check_done();
}
