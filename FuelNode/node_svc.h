/*
 * node_svc.h  —  node side of CAN protocol v2 (docs/protocol-can-v2.md).
 * ----------------------------------------------------------------------------
 * Answers STATUS / NODE_INFO / CHANNEL_DESC / PARAM_GET, handles CFG_SET
 * (ranges, staged curves, NVS, acks) and times the data frames. A node supplies
 * its ID, a channel table, a parameter table and a status callback.
 *
 * The core is portable C99 / C++11 and reaches hardware only through node_hal_t,
 * so it also runs on a PC (shared/test). The ESP32 Arduino port is at the end.
 *
 * Use:
 *   node_port_begin(&port, TX_GPIO, RX_GPIO, "engine");  // CAN + storage
 *   node_svc_begin(&svc, &cfg, &port.hal);               // loads parameters
 *   loop: node_port_poll(&port, &svc);
 *         if (node_frame_due(&svc, &f)) node_frame_send(&svc, &f, &e, sizeof e, flags);
 *
 * Not thread-safe: call everything from one task.
 * ----------------------------------------------------------------------------
 */
#ifndef NODE_SVC_H
#define NODE_SVC_H

#include "bus.h"

#define NODE_MAX_PARAMS 32u

typedef enum
{
    NODE_LOAD_OK = 0,
    NODE_LOAD_MISSING, /* never stored: use the default, not an error */
    NODE_LOAD_ERROR
} node_load_t;

typedef struct
{
    void *ctx;
    uint32_t serial; /* last 4 bytes of the factory MAC */
    uint32_t (*millis)(void *ctx);
    uint32_t (*random)(void *ctx); /* full-range random number */
    /* Queue a frame without blocking; false = not now. is_data frames must be
     * refused rather than queued behind a stuck bus (§8). */
    bool (*send)(void *ctx, uint16_t id, const uint8_t *data, uint8_t len, bool is_data);
    bool (*can_errors)(void *ctx); /* TEC >= BUS_TEC_LIMIT, or bus-off in the last 60 s */
    node_load_t (*load)(void *ctx, const char *key, void *buf, size_t len);
    bool (*save)(void *ctx, const char *key, const void *buf, size_t len);
} node_hal_t;

/* One parameter. A scalar sets value; a curve sets curve and curve_def. */
typedef struct
{
    uint8_t id;
    int32_t min, max, def;
    int32_t *value;
    bus_curve_t *curve;
    const bus_curve_t *curve_def;
} node_param_t;

#define NODE_PARAM(id, min, max, def, ptr) {(id), (min), (max), (def), (ptr), NULL, NULL}
#define NODE_PARAM_CURVE(id, ptr, def_ptr) {(id), 0, 0, 0, NULL, (ptr), (def_ptr)}

typedef struct
{
    uint8_t node_id;
    uint8_t fw_ver;
    const char *name; /* ASCII, up to 8 bytes */
    const bus_channel_t *channels;
    uint8_t n_channels;
    const node_param_t *params;
    uint8_t n_params;
    uint16_t (*status_bits)(void);      /* node-specific BUS_ERR_* bits; may be NULL */
    void (*on_param)(uint8_t param_id); /* parameter in use changed; may be NULL */
} node_cfg_t;

typedef struct
{
    const node_cfg_t *cfg;
    const node_hal_t *hal;
    uint32_t t_boot;
    uint16_t desc_crc;

    /* One bit per parameter (table index) */
    uint32_t unsaved;  /* value in use is not what NVS holds */
    uint32_t load_err; /* NVS read failed                    */
    uint32_t bad;      /* stored value was out of range      */

    /* Last request, for re-acking repeats */
    bool last_valid;
    bus_cfg_set_t last;
    bus_cfg_ack_t last_ack;
    bool ack_pending;
    bus_cfg_ack_t ack;

    /* Curve being uploaded */
    uint8_t stage_param; /* 0 = none */
    uint16_t stage_mask;
    uint32_t stage_t;
    bus_curve_t stage;

    /* Reply being sent */
    bool rep_active;
    uint8_t rep_service, rep_index, rep_part0, rep_parts, rep_next;
    uint32_t rep_due;
    uint8_t rep_data[BUS_DESC_LEN];
} node_svc_t;

/* ---------------------------- internals --------------------------------- */

static inline void node__key(char key[4], uint8_t param)
{
    static const char hex[] = "0123456789abcdef";
    key[0] = 'p';
    key[1] = hex[param >> 4];
    key[2] = hex[param & 15u];
    key[3] = '\0';
}

static inline int node__find(const node_svc_t *n, uint8_t param)
{
    uint8_t i;
    for (i = 0; i < n->cfg->n_params; i++)
        if (n->cfg->params[i].id == param)
            return i;
    return -1;
}

static inline bool node__save(node_svc_t *n, int i)
{
    const node_param_t *p = &n->cfg->params[i];
    const uint32_t bit = 1ul << i;
    char key[4];
    bool ok;
    node__key(key, p->id);
    ok = p->curve ? n->hal->save(n->hal->ctx, key, p->curve, sizeof *p->curve)
                  : n->hal->save(n->hal->ctx, key, p->value, sizeof *p->value);
    n->bad &= ~bit; /* the value in use is now a valid one either way */
    if (ok)
    {
        n->unsaved &= ~bit;
        n->load_err &= ~bit;
    }
    else
        n->unsaved |= bit;
    return ok;
}

static inline void node__load(node_svc_t *n, int i)
{
    const node_param_t *p = &n->cfg->params[i];
    const uint32_t bit = 1ul << i;
    bus_curve_t c;
    int32_t v = 0;
    node_load_t r;
    char key[4];
    bool ok;
    node__key(key, p->id);
    if (p->curve)
    {
        r = n->hal->load(n->hal->ctx, key, &c, sizeof c);
        ok = r == NODE_LOAD_OK && bus_curve_ok(&c);
        *p->curve = ok ? c : *p->curve_def;
    }
    else
    {
        r = n->hal->load(n->hal->ctx, key, &v, sizeof v);
        ok = r == NODE_LOAD_OK && v >= p->min && v <= p->max;
        *p->value = ok ? v : p->def;
    }
    if (ok)
        return;
    n->unsaved |= bit; /* a default, not stored */
    if (r == NODE_LOAD_ERROR)
        n->load_err |= bit;
    else if (r == NODE_LOAD_OK)
        n->bad |= bit;
}

/* Put a curve into use and store it, unless NVS already holds exactly that. */
static inline uint8_t node__apply_curve(node_svc_t *n, int i, const bus_curve_t *c)
{
    const node_param_t *p = &n->cfg->params[i];
    if (!(n->unsaved & (1ul << i)) && memcmp(p->curve, c, sizeof *c) == 0)
        return BUS_CFG_OK;
    *p->curve = *c;
    if (n->cfg->on_param)
        n->cfg->on_param(p->id);
    return node__save(n, i) ? BUS_CFG_OK : BUS_CFG_SAVE_FAILED;
}

static inline uint8_t node__apply_scalar(node_svc_t *n, int i, int32_t v)
{
    const node_param_t *p = &n->cfg->params[i];
    if (v < p->min || v > p->max)
        return BUS_CFG_BAD_VALUE;
    if (*p->value != v)
    {
        *p->value = v;
        n->unsaved |= 1ul << i;
        if (n->cfg->on_param)
            n->cfg->on_param(p->id);
    }
    if (!(n->unsaved & (1ul << i)))
        return BUS_CFG_OK;
    return node__save(n, i) ? BUS_CFG_OK : BUS_CFG_SAVE_FAILED;
}

static inline uint8_t node__set_curve_point(node_svc_t *n, int i, int32_t value)
{
    const uint8_t param = n->cfg->params[i].id;
    const uint32_t now = n->hal->millis(n->hal->ctx);
    uint8_t idx;
    uint16_t mv;
    int16_t y;
    bus_curve_unpack(value, &idx, &mv, &y);

    if (n->stage_param != param || now - n->stage_t > BUS_T_STAGING_MS)
        n->stage_mask = 0;

    if (idx < BUS_CURVE_MAX)
    {
        if (y == BUS_NA_I16)
            return BUS_CFG_BAD_VALUE;
        n->stage_param = param;
        n->stage.mv[idx] = mv;
        n->stage.y[idx] = y;
        n->stage_mask |= (uint16_t)(1u << idx);
        n->stage_t = now;
        return BUS_CFG_OK;
    }
    if (idx == BUS_CURVE_COMMIT)
    {
        const uint16_t have = n->stage_mask;
        bus_curve_t c;
        uint8_t k;
        n->stage_param = 0;
        n->stage_mask = 0;
        if (mv != 0 || y < 2 || y > (int16_t)BUS_CURVE_MAX)
            return BUS_CFG_BAD_VALUE;
        if ((have & ((1u << y) - 1u)) != ((1u << y) - 1u))
            return BUS_CFG_BAD_VALUE;
        memset(&c, 0, sizeof c);
        c.n = (uint8_t)y;
        for (k = 0; k < c.n; k++)
        {
            c.mv[k] = n->stage.mv[k];
            c.y[k] = n->stage.y[k];
        }
        return bus_curve_ok(&c) ? node__apply_curve(n, i, &c) : (uint8_t)BUS_CFG_BAD_VALUE;
    }
    return BUS_CFG_BAD_VALUE;
}

static inline void node__send_ack(node_svc_t *n)
{
    uint8_t buf[sizeof n->ack];
    memcpy(buf, &n->ack, sizeof buf);
    n->ack_pending = !n->hal->send(n->hal->ctx, (uint16_t)BUS_ID_CFG_ACK(n->cfg->node_id), buf, sizeof buf, false);
}

static inline void node__on_cfg(node_svc_t *n, const bus_cfg_set_t *m)
{
    int i;
    if (m->node_id != n->cfg->node_id) /* broadcast is never valid here */
        return;

    if (n->last_valid && memcmp(m, &n->last, sizeof *m) == 0)
        n->ack = n->last_ack; /* a resend: answer again, do nothing */
    else
    {
        n->ack.src_id = n->cfg->node_id;
        n->ack.param_id = m->param_id;
        n->ack.seq = m->seq;
        n->ack.echo = 0;
        i = node__find(n, m->param_id);
        if (i < 0)
            n->ack.status = BUS_CFG_BAD_PARAM;
        else if (n->cfg->params[i].curve)
        {
            n->ack.status = node__set_curve_point(n, i, m->value);
            n->ack.echo = n->ack.status == BUS_CFG_BAD_VALUE
                              ? bus_curve_pack(BUS_CURVE_COMMIT, 0, n->cfg->params[i].curve->n)
                              : m->value;
        }
        else
        {
            n->ack.status = node__apply_scalar(n, i, m->value);
            n->ack.echo = *n->cfg->params[i].value;
        }
        n->last = *m;
        n->last_ack = n->ack;
        n->last_valid = n->ack.status != BUS_CFG_SAVE_FAILED; /* a resend may retry the save */
    }
    node__send_ack(n);
}

static inline void node__reply(node_svc_t *n, uint8_t service, uint8_t index, uint8_t part0, uint8_t parts, uint32_t delay_ms)
{
    n->rep_active = true;
    n->rep_service = service;
    n->rep_index = index;
    n->rep_part0 = part0;
    n->rep_parts = parts;
    n->rep_next = 0;
    n->rep_due = n->hal->millis(n->hal->ctx) + delay_ms;
}

static inline void node__nak(node_svc_t *n, const bus_svc_req_t *q, uint8_t reason)
{
    n->rep_data[0] = reason;
    n->rep_data[1] = q->seq;
    node__reply(n, (uint8_t)(q->service | BUS_SVC_NAK), q->arg0, 0, 1, 0);
}

static inline uint16_t node_svc_err_code(const node_svc_t *n)
{
    uint16_t e = 0;
    if (n->load_err)
        e |= BUS_ERR_NVS;
    if (n->bad)
        e |= BUS_ERR_PARAM;
    if (n->hal->can_errors && n->hal->can_errors(n->hal->ctx))
        e |= BUS_ERR_CAN;
    if (n->cfg->status_bits)
        e |= (uint16_t)(n->cfg->status_bits() & BUS_ERR_NODE_MASK);
    return e;
}

static inline void node__on_svc(node_svc_t *n, const bus_svc_req_t *q)
{
    const node_cfg_t *c = n->cfg;
    uint8_t *d = n->rep_data;
    const bool broadcast = q->node_id == BUS_NODE_BROADCAST && q->service == BUS_SVC_NODE_INFO;
    if (q->node_id != c->node_id && !broadcast)
        return;

    memset(d, 0, sizeof n->rep_data); /* a newer request replaces an unfinished reply */
    switch (q->service)
    {
    case BUS_SVC_STATUS:
    {
        const uint16_t e = node_svc_err_code(n);
        d[0] = e ? BUS_STATUS_ERROR : BUS_STATUS_OKAY;
        memcpy(d + 1, &e, 2);
        d[3] = q->seq;
        node__reply(n, q->service, 0, 0, 1, 0);
        break;
    }
    case BUS_SVC_NODE_INFO:
        d[0] = BUS_PROTO_VERSION;
        d[1] = c->fw_ver;
        d[2] = c->n_channels;
        memcpy(d + 4, &n->desc_crc, 2);
        memcpy(d + 8, &n->hal->serial, 4);
        bus_put_text(d + 12, BUS_NODE_NAME_LEN, c->name);
        node__reply(n, q->service, 0, 0, BUS_NODE_INFO_PARTS,
                    n->hal->random(n->hal->ctx) % (BUS_T_INFO_JITTER_MS + 1u));
        break;
    case BUS_SVC_CHANNEL_DESC:
        if (q->arg0 >= c->n_channels)
        {
            node__nak(n, q, BUS_NAK_BAD_ARG);
            break;
        }
        bus_desc_encode(&c->channels[q->arg0], d);
        node__reply(n, q->service, q->arg0, 0, BUS_DESC_PARTS, 0);
        break;
    case BUS_SVC_PARAM_GET:
    {
        const int i = node__find(n, q->arg0);
        const bus_curve_t *cv = i < 0 ? NULL : c->params[i].curve;
        int32_t v;
        if (i >= 0 && !cv && q->arg1 == 0)
            v = *c->params[i].value;
        else if (cv && q->arg1 == BUS_CURVE_COMMIT)
            v = bus_curve_pack(BUS_CURVE_COMMIT, 0, cv->n);
        else if (cv && q->arg1 < cv->n)
            v = bus_curve_pack(q->arg1, cv->mv[q->arg1], cv->y[q->arg1]);
        else
        {
            node__nak(n, q, BUS_NAK_BAD_ARG);
            break;
        }
        memcpy(d, &v, 4);
        node__reply(n, q->service, q->arg0, q->arg1, 1, 0);
        break;
    }
    default:
        node__nak(n, q, BUS_NAK_UNKNOWN_SERVICE);
        break;
    }
}

/* The tables must follow the rules the speedometer will check. */
static inline bool node__tables_ok(const node_cfg_t *c)
{
    uint8_t i, j, buf[BUS_DESC_LEN];
    bus_desc_t d;
    if (c->node_id < BUS_NODE_MIN || c->node_id > BUS_NODE_MAX || strlen(c->name) > BUS_NODE_NAME_LEN)
        return false;
    if (c->n_channels < 1u || c->n_channels > BUS_MAX_CHANNELS || c->n_params > NODE_MAX_PARAMS)
        return false;
    for (i = 0; i < c->n_channels; i++)
    {
        bus_desc_encode(&c->channels[i], buf);
        bus_desc_decode(buf, &d);
        if (bus_desc_check(c->node_id, &d) != BUS_DESC_OK)
            return false;
        if (strlen(c->channels[i].name) > BUS_CH_NAME_LEN || strlen(c->channels[i].unit_label) > BUS_UNIT_LABEL_LEN)
            return false;
        for (j = 0; j < i; j++)
        {
            if (c->channels[j].channel_id == d.channel_id)
                return false;
            if (c->channels[j].can_id == d.can_id && c->channels[j].period_ms != d.period_ms)
                return false;
        }
    }
    for (i = 0; i < c->n_params; i++)
    {
        const node_param_t *p = &c->params[i];
        if (p->curve ? (p->value || !p->curve_def || !bus_curve_ok(p->curve_def))
                     : (!p->value || p->def < p->min || p->def > p->max))
            return false;
        for (j = 0; j < i; j++)
            if (c->params[j].id == p->id)
                return false;
    }
    return true;
}

/* ---------------------------- public API -------------------------------- */

/* Load parameters and get ready. False = the tables break a protocol rule.
 * cfg and hal must outlive n. */
static inline bool node_svc_begin(node_svc_t *n, const node_cfg_t *cfg, const node_hal_t *hal)
{
    uint8_t i;
    memset(n, 0, sizeof *n);
    if (!node__tables_ok(cfg))
        return false;
    n->cfg = cfg;
    n->hal = hal;
    n->t_boot = hal->millis(hal->ctx);
    n->desc_crc = bus_desc_crc(cfg->channels, cfg->n_channels);
    for (i = 0; i < cfg->n_params; i++)
        node__load(n, i);
    return true;
}

/* Feed every received standard data frame (not extended, not remote). */
static inline void node_svc_rx(node_svc_t *n, uint32_t id, const uint8_t *data, uint8_t dlc)
{
    if (id == BUS_ID_CFG_SET && dlc == sizeof(bus_cfg_set_t))
    {
        bus_cfg_set_t m;
        memcpy(&m, data, sizeof m);
        node__on_cfg(n, &m);
    }
    else if (id == BUS_ID_SVC_REQ && dlc == sizeof(bus_svc_req_t))
    {
        bus_svc_req_t q;
        memcpy(&q, data, sizeof q);
        node__on_svc(n, &q);
    }
}

/* Send whatever is waiting. Call every loop. */
static inline void node_svc_poll(node_svc_t *n)
{
    if (n->ack_pending)
        node__send_ack(n);
    while (n->rep_active && (int32_t)(n->hal->millis(n->hal->ctx) - n->rep_due) >= 0)
    {
        uint8_t buf[8];
        buf[0] = n->cfg->node_id;
        buf[1] = n->rep_service;
        buf[2] = n->rep_index;
        buf[3] = (uint8_t)(n->rep_part0 + n->rep_next);
        memcpy(buf + 4, n->rep_data + 4u * n->rep_next, 4);
        if (!n->hal->send(n->hal->ctx, (uint16_t)BUS_ID_SVC_RESP(n->cfg->node_id), buf, sizeof buf, false))
            return; /* queue full: carry on next time */
        if (++n->rep_next >= n->rep_parts)
            n->rep_active = false;
    }
}

/* Set a scalar from the node itself (e.g. the serial console). Same checks and
 * saving as CFG_SET; returns BUS_CFG_*. */
static inline uint8_t node_svc_set_local(node_svc_t *n, uint8_t param, int32_t value)
{
    const int i = node__find(n, param);
    if (i < 0 || n->cfg->params[i].curve)
        return BUS_CFG_BAD_PARAM;
    n->last_valid = false; /* a repeated CFG_SET must take effect again */
    return node__apply_scalar(n, i, value);
}

/* ---------------------------- data frames ------------------------------- */

typedef struct
{
    uint16_t id;
    uint16_t period_ms;
    uint16_t offset_ms; /* from boot (§3.1) */
    bool started;
    uint8_t seq;
    uint32_t next;
} node_frame_t;

#define NODE_FRAME(id, period_ms, offset_ms) {(id), (period_ms), (offset_ms), false, 0, 0}

/* True once per period. Late calls don't cause a catch-up burst. */
static inline bool node_frame_due(const node_svc_t *n, node_frame_t *f)
{
    const uint32_t now = n->hal->millis(n->hal->ctx);
    if (!f->started)
    {
        f->started = true;
        f->next = n->t_boot + f->offset_ms;
    }
    if ((int32_t)(now - f->next) < 0)
        return false;
    f->next += f->period_ms;
    if ((int32_t)(now - f->next) >= 0)
        f->next = now + f->period_ms;
    return true;
}

/* Send a frame struct; its last two bytes become flags and seq. False = skipped
 * this period (seq does not advance). */
static inline bool node_frame_send(node_svc_t *n, node_frame_t *f, const void *frame, uint8_t len, uint8_t flags)
{
    uint8_t buf[8];
    if (len < 3u || len > 8u)
        return false;
    memcpy(buf, frame, len);
    buf[len - 2] = flags;
    buf[len - 1] = f->seq;
    if (!n->hal->send(n->hal->ctx, f->id, buf, len, true))
        return false;
    f->seq++;
    return true;
}

/* ============================ ESP32 Arduino port ========================= */
#if defined(ARDUINO_ARCH_ESP32)

#include <Arduino.h>
#include "driver/twai.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "nvs.h"

/* Replies go into the driver queue a few at a time, so data frames are never
 * stuck behind a 12-frame descriptor. */
#define NODE_TX_DEPTH_REPLY 4u
#define NODE_TX_DEPTH_DATA 8u

typedef struct
{
    node_hal_t hal;
    const char *nvs_namespace;
    uint32_t busoff_wait; /* current back-off */
    uint32_t t_busoff;    /* last bus-off seen */
    uint32_t t_running;   /* when the bus last came up */
    bool busoff_seen;     /* t_busoff is meaningful */
    bool in_busoff;
} node_port_t;

static inline uint32_t node__esp_millis(void *) { return millis(); }
static inline uint32_t node__esp_random(void *) { return esp_random(); }

static inline bool node__esp_send(void *, uint16_t id, const uint8_t *data, uint8_t len, bool is_data)
{
    twai_status_info_t st;
    if (twai_get_status_info(&st) != ESP_OK || st.state != TWAI_STATE_RUNNING)
        return false;
    if (st.msgs_to_tx >= (is_data ? NODE_TX_DEPTH_DATA : NODE_TX_DEPTH_REPLY))
        return false;
    /* Error-passive with frames waiting: nobody is acknowledging. Don't queue old data. */
    if (is_data && st.tx_error_counter >= 128 && st.msgs_to_tx > 0)
        return false;
    twai_message_t m = {};
    m.identifier = id;
    m.data_length_code = len;
    memcpy(m.data, data, len);
    return twai_transmit(&m, 0) == ESP_OK;
}

static inline bool node__esp_can_errors(void *ctx)
{
    const node_port_t *p = (const node_port_t *)ctx;
    twai_status_info_t st;
    if (twai_get_status_info(&st) != ESP_OK || st.tx_error_counter >= BUS_TEC_LIMIT)
        return true;
    return p->busoff_seen && millis() - p->t_busoff < BUS_T_BUSOFF_REPORT_MS;
}

static inline node_load_t node__esp_load(void *ctx, const char *key, void *buf, size_t len)
{
    nvs_handle_t h;
    size_t got = len;
    esp_err_t e = nvs_open(((const node_port_t *)ctx)->nvs_namespace, NVS_READONLY, &h);
    if (e == ESP_OK)
    {
        e = nvs_get_blob(h, key, buf, &got);
        nvs_close(h);
    }
    if (e == ESP_ERR_NVS_NOT_FOUND) /* key, or the whole namespace on first boot */
        return NODE_LOAD_MISSING;
    return e == ESP_OK && got == len ? NODE_LOAD_OK : NODE_LOAD_ERROR;
}

static inline bool node__esp_save(void *ctx, const char *key, const void *buf, size_t len)
{
    nvs_handle_t h;
    if (nvs_open(((const node_port_t *)ctx)->nvs_namespace, NVS_READWRITE, &h) != ESP_OK)
        return false;
    esp_err_t e = nvs_set_blob(h, key, buf, len);
    if (e == ESP_OK)
        e = nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK;
}

/* tx/rx are GPIO numbers: use digitalPinToGPIONumber(D10) / (D9). */
static inline bool node_port_begin(node_port_t *p, int tx_gpio, int rx_gpio, const char *nvs_namespace)
{
    uint8_t mac[6] = {};
    memset(p, 0, sizeof *p);
    p->nvs_namespace = nvs_namespace;
    p->busoff_wait = BUS_T_BUSOFF_MIN_MS;
    esp_efuse_mac_get_default(mac);
    p->hal.ctx = p;
    p->hal.serial = ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5];
    p->hal.millis = node__esp_millis;
    p->hal.random = node__esp_random;
    p->hal.send = node__esp_send;
    p->hal.can_errors = node__esp_can_errors;
    p->hal.load = node__esp_load;
    p->hal.save = node__esp_save;

    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)tx_gpio, (gpio_num_t)rx_gpio, TWAI_MODE_NORMAL);
    g.tx_queue_len = BUS_TX_QUEUE_LEN;
    g.rx_queue_len = BUS_RX_QUEUE_LEN_NODE;
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    /* Pass 0x400, 0x500, 0x600, 0x700 only; node_svc_rx drops the other two. */
    twai_filter_config_t f;
    f.acceptance_code = 0x400u << 21;
    f.acceptance_mask = (0x300u << 21) | 0x1FFFFFu;
    f.single_filter = true;
    return twai_driver_install(&g, &t, &f) == ESP_OK && twai_start() == ESP_OK;
}

/* Receive, recover from bus-off, send replies. Call every loop. */
static inline void node_port_poll(node_port_t *p, node_svc_t *n)
{
    const uint32_t now = millis();
    twai_message_t m;
    twai_status_info_t st;

    while (twai_receive(&m, 0) == ESP_OK)
        if (!m.extd && !m.rtr)
            node_svc_rx(n, m.identifier, m.data, m.data_length_code);

    if (twai_get_status_info(&st) == ESP_OK)
    {
        switch (st.state)
        {
        case TWAI_STATE_BUS_OFF:
            if (!p->in_busoff)
            {
                p->in_busoff = true;
                p->busoff_seen = true;
                p->t_busoff = now;
            }
            else if (now - p->t_busoff >= p->busoff_wait)
                twai_initiate_recovery();
            break;
        case TWAI_STATE_STOPPED: /* recovery finished */
            if (twai_start() == ESP_OK)
            {
                p->in_busoff = false;
                p->t_running = now;
                p->busoff_wait *= 2;
                if (p->busoff_wait > BUS_T_BUSOFF_MAX_MS)
                    p->busoff_wait = BUS_T_BUSOFF_MAX_MS;
            }
            break;
        case TWAI_STATE_RUNNING:
            if (now - p->t_running > 5000u)
                p->busoff_wait = BUS_T_BUSOFF_MIN_MS;
            break;
        default: /* recovering */
            break;
        }
    }
    /* Old 60 s bus-off reports must not come back when millis() wraps. */
    if (p->busoff_seen && now - p->t_busoff >= BUS_T_BUSOFF_REPORT_MS && !p->in_busoff)
        p->busoff_seen = false;

    node_svc_poll(n);
}

#endif /* ARDUINO_ARCH_ESP32 */
#endif /* NODE_SVC_H */
