#include "devices.h"

#include <stdio.h>

enum
{
    JOB_INFO = 1, /* node = BUS_NODE_BROADCAST for the scan */
    JOB_FETCH,
    JOB_STATUS,
    JOB_PARAM
};
enum
{
    PROBE_NONE = 0,
    PROBE_QUEUED,
    PROBE_OK,
    PROBE_FAILED
};

#define REC_VERSION 1u

/* Stored device record: this header, then n_ch raw descriptors. */
typedef struct BUS_PACKED
{
    uint8_t version;
    uint8_t node;
    uint8_t fw_ver;
    uint8_t n_ch;
    uint16_t desc_crc;
    uint16_t timeout_override;
    uint32_t serial;
    char name[BUS_NODE_NAME_LEN];
    uint8_t n_params;
} rec_hdr_t;

typedef struct BUS_PACKED
{
    uint8_t id, n;
    int32_t v[BUS_CURVE_MAX];
} rec_param_t;

typedef struct BUS_PACKED
{
    uint8_t kind;
    uint32_t key;
} rec_foreign_t;

#define REC_MAX (sizeof(rec_hdr_t) + BUS_MAX_CHANNELS * BUS_DESC_LEN)

static bool elapsed(const devices_t *d, uint32_t t, uint32_t ms) { return d->now - t >= ms; }

static void emit(devices_t *d, dev_event_type_t type, uint8_t node, uint8_t param, uint32_t arg, int32_t value)
{
    dev_event_t e;
    e.type = type;
    e.node = node;
    e.param = param;
    e.arg = arg;
    e.value = value;
    if (d->hal->event)
        d->hal->event(d->hal->ctx, &e);
}

/* ---------------------------- storage ----------------------------------- */

static void key_for(char key[8], char prefix, uint8_t node) { snprintf(key, 8, "%c%02u", prefix, (unsigned)(node % 100u)); }

/* Raw descriptors are rebuilt from the decoded ones, so nothing is kept twice. */
static void desc_to_raw(const bus_desc_t *c, uint8_t raw[BUS_DESC_LEN])
{
    bus_channel_t s;
    s.name = c->name;
    s.can_id = c->can_id;
    s.byte_offset = c->byte_offset;
    s.type = c->type;
    s.scale = c->scale;
    s.offset = c->offset;
    s.unit_type = c->unit_type;
    s.unit_label = c->unit_label;
    s.min = c->min;
    s.max = c->max;
    s.style = c->style;
    s.period_ms = c->period_ms;
    s.channel_id = c->channel_id;
    bus_desc_encode(&s, raw);
}

static void save_device(devices_t *d, const device_t *v)
{
    static uint8_t buf[REC_MAX];
    rec_hdr_t h;
    char key[8];
    uint8_t i;
    memset(&h, 0, sizeof h);
    h.version = REC_VERSION;
    h.node = v->node;
    h.fw_ver = v->fw_ver;
    h.n_ch = v->n_ch;
    h.desc_crc = v->desc_crc;
    h.timeout_override = v->timeout_override;
    h.serial = v->serial;
    memcpy(h.name, v->name, sizeof h.name);
    memcpy(buf, &h, sizeof h);
    for (i = 0; i < v->n_ch; i++)
        desc_to_raw(&v->ch[i], buf + sizeof h + (size_t)i * BUS_DESC_LEN);
    key_for(key, 'd', v->node);
    d->hal->save(d->hal->ctx, key, buf, sizeof h + (size_t)v->n_ch * BUS_DESC_LEN);
}

static void save_params(devices_t *d, const device_t *v)
{
    rec_param_t r[DEV_MAX_PARAMS];
    char key[8];
    uint8_t i;
    memset(r, 0, sizeof r);
    for (i = 0; i < v->n_params; i++)
    {
        r[i].id = v->params[i].id;
        r[i].n = v->params[i].n;
        memcpy(r[i].v, v->params[i].v, sizeof r[i].v);
    }
    key_for(key, 'p', v->node);
    d->hal->save(d->hal->ctx, key, r, sizeof r[0] * v->n_params);
}

static void save_foreign(devices_t *d)
{
    rec_foreign_t r[DEV_MAX_FOREIGN];
    uint8_t i, n = 0;
    for (i = 0; i < d->n_foreign; i++)
    {
        if (!d->foreign[i].ack || d->foreign[i].kind == FOREIGN_SELF)
            continue; /* a device on our ID must come back every power-up */
        r[n].kind = (uint8_t)d->foreign[i].kind;
        r[n].key = d->foreign[i].key;
        n++;
    }
    if (n)
        d->hal->save(d->hal->ctx, "foreign", r, sizeof r[0] * n);
    else
        d->hal->erase(d->hal->ctx, "foreign");
}

/* ---------------------------- device table ------------------------------ */

device_t *dev_find(devices_t *d, uint8_t node)
{
    uint8_t i;
    for (i = 0; i < d->n_dev; i++)
        if (d->dev[i].node == node)
            return &d->dev[i];
    return NULL;
}

const bus_desc_t *dev_channel(const device_t *v, uint8_t channel_id)
{
    uint8_t i;
    for (i = 0; i < v->n_ch; i++)
        if (v->ch_ok[i] && v->ch[i].channel_id == channel_id)
            return &v->ch[i];
    return NULL;
}

static dev_frame_t *find_frame(device_t *v, uint16_t id)
{
    uint8_t i;
    for (i = 0; i < v->n_frames; i++)
        if (v->frames[i].id == id)
            return &v->frames[i];
    return NULL;
}

/* Frames come from the descriptors; a frame that stays keeps its history. */
static void build_frames(device_t *v)
{
    dev_frame_t old[DEV_MAX_FRAMES];
    const uint8_t n_old = v->n_frames;
    uint8_t i, k;
    memcpy(old, v->frames, sizeof old);
    v->n_frames = 0;
    for (i = 0; i < v->n_ch; i++)
    {
        dev_frame_t *f;
        if (find_frame(v, v->ch[i].can_id) || v->n_frames >= DEV_MAX_FRAMES)
            continue;
        f = &v->frames[v->n_frames++];
        memset(f, 0, sizeof *f);
        for (k = 0; k < n_old; k++)
            if (old[k].id == v->ch[i].can_id)
                *f = old[k];
        f->id = v->ch[i].can_id;
        f->period_ms = v->ch[i].period_ms;
    }
}

/* Check and take over raw descriptors. False = they break the rules. */
static bool take_descs(device_t *v, const uint8_t (*raw)[BUS_DESC_LEN], uint8_t n)
{
    static bus_desc_t c[BUS_MAX_CHANNELS];
    static bool ok[BUS_MAX_CHANNELS];
    uint8_t i, j;
    if (n < 1u || n > BUS_MAX_CHANNELS)
        return false;
    for (i = 0; i < n; i++)
    {
        bus_desc_check_t r;
        bus_desc_decode(raw[i], &c[i]);
        r = bus_desc_check(v->node, &c[i]);
        if (r == BUS_DESC_BAD)
            return false;
        ok[i] = r == BUS_DESC_OK;
        for (j = 0; j < i; j++)
            if (c[j].channel_id == c[i].channel_id || (c[j].can_id == c[i].can_id && c[j].period_ms != c[i].period_ms))
                return false;
    }
    memcpy(v->ch, c, sizeof c[0] * n);
    memcpy(v->ch_ok, ok, sizeof ok[0] * n);
    v->n_ch = n;
    build_frames(v);
    return true;
}

static void load_device(devices_t *d, uint8_t node)
{
    static uint8_t buf[REC_MAX];
    rec_hdr_t h;
    rec_param_t r[DEV_MAX_PARAMS];
    char key[8];
    device_t *v;
    size_t n;
    uint8_t i;

    key_for(key, 'd', node);
    n = d->hal->load(d->hal->ctx, key, buf, sizeof buf);
    if (n < sizeof h || d->n_dev >= DEV_MAX)
        return;
    memcpy(&h, buf, sizeof h);
    if (h.version != REC_VERSION || h.node != node || n != sizeof h + (size_t)h.n_ch * BUS_DESC_LEN)
        return;
    v = &d->dev[d->n_dev];
    memset(v, 0, sizeof *v);
    v->node = node;
    if (!take_descs(v, (const uint8_t(*)[BUS_DESC_LEN])(buf + sizeof h), h.n_ch))
        return;
    v->fw_ver = h.fw_ver;
    v->desc_crc = h.desc_crc;
    v->timeout_override = h.timeout_override;
    v->serial = h.serial;
    memcpy(v->name, h.name, sizeof h.name);
    d->n_dev++;

    key_for(key, 'p', node);
    n = d->hal->load(d->hal->ctx, key, r, sizeof r);
    for (i = 0; i < DEV_MAX_PARAMS && (size_t)(i + 1u) * sizeof r[0] <= n; i++)
    {
        if (r[i].n < 1u || r[i].n > BUS_CURVE_MAX)
            break;
        v->params[i].id = r[i].id;
        v->params[i].n = r[i].n;
        memcpy(v->params[i].v, r[i].v, sizeof r[i].v);
        v->n_params = (uint8_t)(i + 1u);
    }
}

/* ---------------------------- foreign sources --------------------------- */

static foreign_t *find_foreign(devices_t *d, foreign_kind_t kind, uint32_t key)
{
    uint8_t i;
    for (i = 0; i < d->n_foreign; i++)
        if (d->foreign[i].kind == kind && d->foreign[i].key == key)
            return &d->foreign[i];
    return NULL;
}

static void note_foreign(devices_t *d, foreign_kind_t kind, uint32_t key, uint8_t info)
{
    foreign_t *f = find_foreign(d, kind, key);
    if (!f)
    {
        if (d->n_foreign >= DEV_MAX_FOREIGN)
            return; /* CAN is lit by the others already */
        f = &d->foreign[d->n_foreign++];
        memset(f, 0, sizeof *f);
        f->kind = kind;
        f->key = key;
    }
    f->info = info;
    f->t_last = d->now;
    if (!f->seen)
    {
        f->seen = true;
        if (!f->ack)
            emit(d, DEV_EV_FOREIGN, kind <= FOREIGN_VERSION ? (uint8_t)key : 0u, (uint8_t)kind, key, info);
    }
}

/* A node turned out fine after all. */
static void drop_foreign_node(devices_t *d, uint8_t node)
{
    uint8_t i = 0;
    bool stored = false;
    while (i < d->n_foreign)
    {
        if (d->foreign[i].kind <= FOREIGN_VERSION && d->foreign[i].key == node)
        {
            stored |= d->foreign[i].ack;
            d->foreign[i] = d->foreign[--d->n_foreign];
        }
        else
            i++;
    }
    if (stored)
        save_foreign(d);
}

/* ---------------------------- service client ---------------------------- */

static bool job_queued(const devices_t *d, uint8_t type, uint8_t node, uint8_t a0, uint8_t a1)
{
    uint8_t i;
    for (i = 0; i < d->n_jobs; i++)
        if (d->jobs[i].type == type && d->jobs[i].node == node && d->jobs[i].a0 == a0 && d->jobs[i].a1 == a1)
            return true;
    return false;
}

static bool add_job(devices_t *d, uint8_t type, uint8_t node, uint8_t a0, uint8_t a1)
{
    dev_job_t *j;
    if (job_queued(d, type, node, a0, a1))
        return true;
    if (d->n_jobs >= DEV_MAX_JOBS)
        return false;
    j = &d->jobs[d->n_jobs++];
    j->type = type;
    j->node = node;
    j->a0 = a0;
    j->a1 = a1;
    return true;
}

static void ask_info(devices_t *d, uint8_t node)
{
    if (add_job(d, JOB_INFO, node, 0, 0))
        d->probe[node].state = PROBE_QUEUED;
}

static void send_request(devices_t *d)
{
    static const uint8_t svc[] = {0, BUS_SVC_NODE_INFO, BUS_SVC_CHANNEL_DESC, BUS_SVC_STATUS, BUS_SVC_PARAM_GET};
    bus_svc_req_t q;
    uint8_t buf[sizeof q];
    memset(&q, 0, sizeof q);
    q.node_id = d->req.node;
    q.service = svc[d->req.type];
    q.arg0 = d->req.type == JOB_FETCH ? d->fetch_index : d->req.a0;
    q.arg1 = d->req.a1;
    q.seq = ++d->req_seq;
    d->part_mask = 0;
    if (d->req.type == JOB_INFO && d->req_attempt == 0)
        memset(d->info, 0, sizeof d->info);
    memcpy(buf, &q, sizeof q);
    d->hal->send(d->hal->ctx, BUS_ID_SVC_REQ, buf, sizeof buf); /* not sent = times out and retries */
    d->req_t = d->now;
    d->req_wait = false;
    d->req_attempt++;
}

static void node_failed(devices_t *d, uint8_t node)
{
    d->probe[node].state = PROBE_FAILED;
    note_foreign(d, FOREIGN_NODE, node, 0);
}

static void start_fetch(devices_t *d, uint8_t node, uint8_t n_ch, uint16_t crc)
{
    /* Goes first: its size and CRC are held here. */
    d->req.type = JOB_FETCH;
    d->req.node = node;
    d->req.a0 = d->req.a1 = 0;
    d->req_active = true;
    d->req_attempt = 0;
    d->fetch_index = 0;
    d->fetch_round = 0;
    d->fetch_n = n_ch;
    d->fetch_crc = crc;
    send_request(d);
}

static void mark_duplicate(devices_t *d, device_t *v, uint32_t a, uint32_t b)
{
    v->serial_now = a;
    v->serial_dup = b;
    if (v->duplicate)
        return;
    v->duplicate = true;
    v->dup_ack = false;
    emit(d, DEV_EV_DUPLICATE, v->node, 0, a, 0);
}

/* A complete NODE_INFO reply. Returns true if it started a descriptor fetch. */
static bool take_info(devices_t *d, uint8_t node)
{
    const uint8_t *p = d->info[node].d;
    uint16_t crc;
    uint32_t serial;
    device_t *v = dev_find(d, node);
    char name[BUS_NODE_NAME_LEN + 1];

    memcpy(&crc, p + 4, 2);
    memcpy(&serial, p + 8, 4);
    memset(name, 0, sizeof name);
    memcpy(name, p + 12, BUS_NODE_NAME_LEN);

    if (p[0] != BUS_PROTO_VERSION)
    {
        d->probe[node].state = PROBE_FAILED;
        note_foreign(d, FOREIGN_VERSION, node, p[0]);
        return false;
    }
    if (p[2] < 1u || p[2] > BUS_MAX_CHANNELS)
    {
        node_failed(d, node);
        return false;
    }
    d->probe[node].state = PROBE_OK;

    if (d->info[node].conflict && v)
    {
        mark_duplicate(d, v, serial, d->info[node].other_serial);
        return false;
    }
    if (v)
    {
        bool changed = false;
        if (v->serial_now && v->serial_now != serial)
        {
            mark_duplicate(d, v, v->serial_now, serial);
            return false;
        }
        v->serial_now = serial;
        if (v->serial != serial)
        {
            v->serial = serial;
            changed = true;
            emit(d, DEV_EV_REPLACED, node, 0, serial, v->n_params);
        }
        if (v->fw_ver != p[1] || memcmp(v->name, name, sizeof name) != 0)
        {
            v->fw_ver = p[1];
            memcpy(v->name, name, sizeof name);
            changed = true;
        }
        if (v->desc_crc == crc && v->n_ch == p[2])
        {
            if (changed)
                save_device(d, v);
            drop_foreign_node(d, node);
            return false;
        }
    }
    start_fetch(d, node, p[2], crc);
    return true;
}

static void finish_fetch(devices_t *d)
{
    const uint8_t node = d->req.node;
    const uint8_t *p = d->info[node].d;
    device_t *v = dev_find(d, node);
    const bool is_new = v == NULL;
    uint16_t crc = 0xFFFFu;
    uint8_t i;

    for (i = 0; i < d->fetch_n; i++)
        crc = bus_crc16(crc, d->fetch[i], BUS_DESC_LEN);
    if (crc != d->fetch_crc)
    {
        if (d->fetch_round++ == 0)
        {
            d->fetch_index = 0;
            d->req_attempt = 0;
            send_request(d);
            return;
        }
        d->req_active = false;
        node_failed(d, node);
        return;
    }
    d->req_active = false;
    if (is_new)
    {
        if (d->n_dev >= DEV_MAX)
            return; /* registry full: stays listed as foreign */
        v = &d->dev[d->n_dev];
        memset(v, 0, sizeof *v);
        v->node = node;
    }
    if (!take_descs(v, (const uint8_t(*)[BUS_DESC_LEN])d->fetch, d->fetch_n))
    {
        node_failed(d, node);
        return;
    }
    v->desc_crc = crc;
    v->fw_ver = p[1];
    memcpy(v->name, p + 12, BUS_NODE_NAME_LEN);
    memcpy(&v->serial, p + 8, 4);
    v->serial_now = v->serial;
    if (is_new)
    {
        d->n_dev++;
        v->t_ok = d->now;
    }
    save_device(d, v);
    drop_foreign_node(d, node);
    emit(d, is_new ? DEV_EV_NEW : DEV_EV_CHANGED, node, 0, v->serial, 0);
    if (d->info[node].conflict)
        mark_duplicate(d, v, v->serial, d->info[node].other_serial);
}

static void set_status(devices_t *d, uint8_t node, dev_status_t s, uint16_t err)
{
    device_t *v = dev_find(d, node);
    if (!v)
        return;
    v->status = s;
    v->err_code = err;
    emit(d, DEV_EV_STATUS, node, 0, (uint32_t)s, err);
}

/* The whole NODE_INFO listening window has passed. */
static void info_window_done(devices_t *d)
{
    const uint8_t full = (1u << BUS_NODE_INFO_PARTS) - 1u;
    const bool broadcast = d->req.node == BUS_NODE_BROADCAST;
    const uint8_t node = d->req.node;
    uint8_t n;

    if (broadcast)
    {
        d->req_active = false;
        /* Follow up one by one; that also fetches descriptors. */
        for (n = BUS_NODE_MIN; n <= BUS_NODE_MAX; n++)
            if (d->info[n].mask && n != BUS_NODE_SPEEDO)
            {
                const device_t *v = dev_find(d, n);
                uint32_t serial;
                uint16_t crc;
                memcpy(&serial, d->info[n].d + 8, 4);
                memcpy(&crc, d->info[n].d + 4, 2);
                /* Exactly what is stored: no need to ask again. */
                if (d->info[n].mask == full && !d->info[n].conflict && v && v->serial == serial &&
                    v->desc_crc == crc && v->n_ch == d->info[n].d[2] && d->info[n].d[0] == BUS_PROTO_VERSION &&
                    (!v->serial_now || v->serial_now == serial))
                    take_info(d, n);
                else
                    ask_info(d, n);
            }
        return;
    }
    if (d->info[node].conflict && !d->info[node].other_serial && d->req_retry_dup < 2u)
    {
        /* Mixed replies, only one serial so far: ask again to catch both. */
        d->req_retry_dup++;
        d->req_attempt = 0;
        send_request(d);
        return;
    }
    if (d->info[node].mask == full)
    {
        d->req_active = false;
        take_info(d, node);
        return;
    }
    if (d->req_attempt < BUS_T_SVC_ATTEMPTS)
    {
        send_request(d);
        return;
    }
    d->req_active = false;
    if (d->probe[node].has_frame) /* it sends data but can't identify itself */
        node_failed(d, node);
    else
        d->probe[node].state = PROBE_NONE;
}

static void request_failed(devices_t *d, bool answered)
{
    const dev_job_t j = d->req;
    d->req_active = false;
    switch (j.type)
    {
    case JOB_STATUS:
        set_status(d, j.node, answered ? DEV_ST_UNSUPPORTED : DEV_ST_NO_RESPONSE, 0);
        break;
    case JOB_FETCH:
    case JOB_INFO:
        node_failed(d, j.node);
        break;
    default: /* JOB_PARAM: arg = 1 if the node said no */
        emit(d, DEV_EV_PARAM, j.node, j.a0, answered ? 1u : 2u, 0);
        break;
    }
}

static void run_service(devices_t *d)
{
    if (d->req_active)
    {
        if (d->req_wait)
        {
            if (elapsed(d, d->req_t, BUS_T_NAK_RETRY_MS))
                send_request(d);
        }
        else if (elapsed(d, d->req_t, BUS_T_SVC_TIMEOUT_MS))
        {
            if (d->req.type == JOB_INFO)
                info_window_done(d);
            else if (d->req_attempt < BUS_T_SVC_ATTEMPTS)
                send_request(d);
            else
                request_failed(d, false);
        }
        return;
    }
    if (d->n_jobs == 0)
        return;
    if (d->jobs[0].type == JOB_PARAM && (d->cfg_active || d->n_cfg))
        return; /* reads wait until config has settled */
    d->req = d->jobs[0];
    memmove(&d->jobs[0], &d->jobs[1], sizeof d->jobs[0] * --d->n_jobs);
    d->req_active = true;
    d->req_attempt = 0;
    d->req_retry_dup = 0;
    send_request(d);
}

static void on_svc_resp(devices_t *d, uint8_t node, const bus_svc_resp_t *r)
{
    const uint8_t service = r->service;

    if (r->src_id != node)
        return;
    /* NODE_INFO parts count from anyone while a window is open. */
    if (service == BUS_SVC_NODE_INFO && d->req_active && d->req.type == JOB_INFO)
    {
        if (r->part >= BUS_NODE_INFO_PARTS || (d->req.node != BUS_NODE_BROADCAST && d->req.node != node))
            return;
        if (d->info[node].mask & (1u << r->part))
        {
            if (memcmp(d->info[node].d + 4u * r->part, r->data, 4) != 0)
            {
                d->info[node].conflict = true;
                if (r->part == 2u)
                    memcpy(&d->info[node].other_serial, r->data, 4);
            }
            return;
        }
        d->info[node].mask |= (uint8_t)(1u << r->part);
        memcpy(d->info[node].d + 4u * r->part, r->data, 4);
        return;
    }
    if (!d->req_active || d->req_wait || node != d->req.node)
        return;

    if (service & BUS_SVC_NAK)
    {
        static const uint8_t svc[] = {0, BUS_SVC_NODE_INFO, BUS_SVC_CHANNEL_DESC, BUS_SVC_STATUS, BUS_SVC_PARAM_GET};
        if ((service & 0x7Fu) != svc[d->req.type] || r->data[1] != d->req_seq)
            return;
        if (r->data[0] == BUS_NAK_NOT_READY && d->req_attempt < BUS_T_SVC_ATTEMPTS)
        {
            d->req_wait = true;
            d->req_t = d->now;
        }
        else
            request_failed(d, r->data[0] != BUS_NAK_NOT_READY);
        return;
    }
    if (d->req.type == JOB_STATUS && service == BUS_SVC_STATUS && r->part == 0 && r->data[3] == d->req_seq)
    {
        uint16_t err;
        memcpy(&err, r->data + 1, 2);
        d->req_active = false;
        set_status(d, node, r->data[0] == BUS_STATUS_OKAY ? DEV_ST_OKAY : DEV_ST_ERROR, err);
    }
    else if (d->req.type == JOB_PARAM && service == BUS_SVC_PARAM_GET && r->index == d->req.a0 && r->part == d->req.a1)
    {
        int32_t v;
        memcpy(&v, r->data, 4);
        d->req_active = false;
        emit(d, DEV_EV_PARAM, node, r->index, 0, v);
    }
    else if (d->req.type == JOB_FETCH && service == BUS_SVC_CHANNEL_DESC && r->index == d->fetch_index && r->part < BUS_DESC_PARTS)
    {
        memcpy(d->part_buf + 4u * r->part, r->data, 4);
        d->part_mask |= (uint16_t)(1u << r->part);
        d->req_t = d->now;
        if (d->part_mask != (1u << BUS_DESC_PARTS) - 1u)
            return;
        memcpy(d->fetch[d->fetch_index], d->part_buf, BUS_DESC_LEN);
        if (++d->fetch_index < d->fetch_n)
        {
            d->req_attempt = 0;
            send_request(d);
        }
        else
            finish_fetch(d);
    }
}

/* ---------------------------- config client ----------------------------- */

static void cfg_send(devices_t *d)
{
    const dev_cfg_t *c = &d->cfgq[0];
    bus_cfg_set_t m;
    uint8_t buf[sizeof m];
    m.node_id = c->node;
    m.param_id = c->param;
    m.value = c->value;
    m.seq = d->cfg_seq;
    memcpy(buf, &m, sizeof m);
    d->hal->send(d->hal->ctx, BUS_ID_CFG_SET, buf, sizeof buf);
    d->cfg_t = d->now;
    d->cfg_tries++;
    d->cfg_wait = false;
}

static void store_param(devices_t *d, uint8_t node, const dev_param_t *p)
{
    device_t *v = dev_find(d, node);
    uint8_t i;
    if (!v)
        return;
    for (i = 0; i < v->n_params && v->params[i].id != p->id; i++)
        ;
    if (i >= DEV_MAX_PARAMS)
        return;
    if (i == v->n_params)
        v->n_params++;
    v->params[i] = *p;
    save_params(d, v);
}

static void cfg_done(devices_t *d, uint32_t status)
{
    const dev_cfg_t c = d->cfgq[0];
    uint8_t drop = 1;
    bool last;

    d->cfg_active = false;
    last = d->n_cfg < 2u || c.group == 0 || d->cfgq[1].group != c.group;
    if (status != BUS_CFG_OK && c.group) /* the rest of the curve is pointless */
        while (drop < d->n_cfg && d->cfgq[drop].group == c.group)
            drop++;
    d->n_cfg = (uint8_t)(d->n_cfg - drop);
    memmove(&d->cfgq[0], &d->cfgq[drop], sizeof d->cfgq[0] * d->n_cfg);

    if (status == BUS_CFG_OK || status == BUS_CFG_SAVE_FAILED)
    {
        if (c.group == 0)
        {
            dev_param_t p;
            memset(&p, 0, sizeof p);
            p.id = c.param;
            p.n = 1;
            p.v[0] = c.value;
            store_param(d, c.node, &p);
        }
        else if (!last)
        {
            if (d->cfg_curve.n < BUS_CURVE_MAX)
                d->cfg_curve.v[d->cfg_curve.n++] = c.value;
        }
        else
        {
            d->cfg_curve.id = c.param;
            store_param(d, c.node, &d->cfg_curve);
        }
    }
    if (status != BUS_CFG_OK || last)
        emit(d, DEV_EV_CFG, c.node, c.param, status, c.value);
}

static void run_config(devices_t *d)
{
    if (d->cfg_active)
    {
        if (!elapsed(d, d->cfg_t, BUS_T_CFG_ACK_MS))
            return;
        if (d->cfg_tries <= BUS_T_CFG_RESENDS)
            cfg_send(d);
        else
            cfg_done(d, d->cfg_wait ? (uint32_t)BUS_CFG_BUSY : DEV_CFG_NO_ACK);
        return;
    }
    if (d->n_cfg == 0)
        return;
    /* A read already on the wire finishes first. */
    if (d->req_active && d->req.type == JOB_PARAM)
        return;
    if (d->cfgq[0].group != d->cfg_group || d->cfgq[0].group == 0)
    {
        d->cfg_group = d->cfgq[0].group;
        memset(&d->cfg_curve, 0, sizeof d->cfg_curve);
    }
    d->cfg_active = true;
    d->cfg_tries = 0;
    d->cfg_seq++;
    cfg_send(d);
}

static void on_cfg_ack(devices_t *d, uint8_t node, const bus_cfg_ack_t *a)
{
    const dev_cfg_t *c = &d->cfgq[0];
    if (!d->cfg_active || a->src_id != node || node != c->node || a->param_id != c->param || a->seq != d->cfg_seq)
        return;
    if (a->status == BUS_CFG_BUSY)
    {
        d->cfg_wait = true; /* resent after the ack timeout */
        d->cfg_t = d->now;
        return;
    }
    cfg_done(d, a->status);
}

static uint8_t next_group(devices_t *d)
{
    static uint8_t g;
    (void)d;
    if (++g == 0)
        g = 1;
    return g;
}

static bool cfg_push(devices_t *d, uint8_t node, uint8_t param, int32_t value, uint8_t group)
{
    dev_cfg_t *c;
    if (d->n_cfg >= DEV_MAX_CFG)
        return false;
    c = &d->cfgq[d->n_cfg++];
    c->node = node;
    c->param = param;
    c->value = value;
    c->group = group;
    return true;
}

bool dev_cfg_set(devices_t *d, uint8_t node, uint8_t param, int32_t value)
{
    if (cfg_push(d, node, param, value, 0))
        return true;
    emit(d, DEV_EV_CFG, node, param, DEV_CFG_QUEUE_FULL, value);
    return false;
}

bool dev_cfg_curve(devices_t *d, uint8_t node, uint8_t param, const bus_curve_t *c)
{
    const uint8_t g = next_group(d);
    uint8_t i;
    if (!bus_curve_ok(c))
        return false;
    if (d->n_cfg + c->n + 1u > DEV_MAX_CFG)
    {
        emit(d, DEV_EV_CFG, node, param, DEV_CFG_QUEUE_FULL, 0);
        return false;
    }
    for (i = 0; i < c->n; i++)
        cfg_push(d, node, param, bus_curve_pack(i, c->mv[i], c->y[i]), g);
    return cfg_push(d, node, param, bus_curve_pack(BUS_CURVE_COMMIT, 0, (int16_t)c->n), g);
}

int dev_restore(devices_t *d, uint8_t node)
{
    const device_t *v = dev_find(d, node);
    uint8_t i, k;
    int n = 0;
    if (!v)
        return 0;
    for (i = 0; i < v->n_params; i++)
    {
        const dev_param_t *p = &v->params[i];
        if (p->n == 1u)
            n += dev_cfg_set(d, node, p->id, p->v[0]);
        else
        {
            bus_curve_t c;
            memset(&c, 0, sizeof c);
            c.n = p->n;
            for (k = 0; k < p->n; k++)
            {
                uint8_t idx;
                bus_curve_unpack(p->v[k], &idx, &c.mv[k], &c.y[k]);
            }
            n += dev_cfg_curve(d, node, p->id, &c);
        }
    }
    return n;
}

void dev_param_get(devices_t *d, uint8_t node, uint8_t param, uint8_t point)
{
    if (!add_job(d, JOB_PARAM, node, param, point))
        emit(d, DEV_EV_PARAM, node, param, 2, 0);
}

/* ---------------------------- receive ----------------------------------- */

static void on_data(devices_t *d, uint8_t node, uint16_t id, const uint8_t *data, uint8_t dlc)
{
    const bool returned = d->probe[node].has_frame && elapsed(d, d->probe[node].t_frame, 5000u);
    device_t *v;
    dev_frame_t *f;
    uint8_t seq;

    d->probe[node].has_frame = true;
    d->probe[node].t_frame = d->now;
    if (d->probe[node].state == PROBE_NONE || (d->probe[node].state == PROBE_FAILED && returned))
        ask_info(d, node);
    if (d->probe[node].state == PROBE_FAILED)
    {
        foreign_t *x = find_foreign(d, FOREIGN_NODE, node);
        if (x)
            x->t_last = d->now;
        return; /* not decoded */
    }

    v = dev_find(d, node);
    f = v ? find_frame(v, id) : NULL;
    if (!f || dlc < 3u || dlc > 8u)
        return;
    seq = data[dlc - 1];
    if (f->seen && seq == f->seq)
        return; /* frozen sender: not fresh */
    if (f->seen && !elapsed(d, f->t_fresh, bus_frame_timeout_ms(f->period_ms)))
        f->lost += (uint8_t)(seq - f->seq - 1u);
    f->seen = true;
    f->seq = seq;
    f->dlc = dlc;
    memcpy(f->data, data, dlc);
    f->t_fresh = d->now;
}

void dev_rx(devices_t *d, uint32_t id, bool ext, bool remote, const uint8_t *data, uint8_t dlc, uint32_t now)
{
    uint8_t node;
    bus_class_t c;

    d->now = now;
    if (ext)
    {
        note_foreign(d, FOREIGN_EXT, id, 0);
        return;
    }
    if (remote)
    {
        note_foreign(d, FOREIGN_REMOTE, id, 0);
        return;
    }
    c = bus_classify(id, &node);
    if (node == BUS_NODE_SPEEDO)
    {
        note_foreign(d, FOREIGN_SELF, BUS_NODE_SPEEDO, 0);
        return;
    }
    switch (c)
    {
    case BUS_CLASS_DATA:
        on_data(d, node, (uint16_t)id, data, dlc);
        break;
    case BUS_CLASS_CFG_ACK:
        if (dlc == sizeof(bus_cfg_ack_t))
        {
            bus_cfg_ack_t a;
            memcpy(&a, data, sizeof a);
            on_cfg_ack(d, node, &a);
        }
        break;
    case BUS_CLASS_SVC_RESP:
        if (dlc == sizeof(bus_svc_resp_t))
        {
            bus_svc_resp_t r;
            memcpy(&r, data, sizeof r);
            on_svc_resp(d, node, &r);
        }
        break;
    default:
        note_foreign(d, FOREIGN_ID, id, 0);
        break;
    }
}

/* ---------------------------- presence ---------------------------------- */

static uint32_t frame_timeout(const device_t *v, const dev_frame_t *f)
{
    return v->timeout_override ? v->timeout_override : bus_frame_timeout_ms(f->period_ms);
}

static bool frame_stale(const devices_t *d, const device_t *v, const dev_frame_t *f)
{
    return !f->seen || d->now - f->t_fresh > frame_timeout(v, f);
}

static void judge_device(devices_t *d, device_t *v)
{
    uint8_t i, missing = 0, newly = 0;
    uint16_t which = 0;
    dev_state_t s;

    for (i = 0; i < v->n_frames; i++)
    {
        dev_frame_t *f = &v->frames[i];
        const bool m = frame_stale(d, v, f);
        if (m && !f->missing)
        {
            newly++;
            which = f->id;
        }
        f->missing = m;
        missing += m;
    }
    s = missing == 0 ? DEV_ONLINE : missing == v->n_frames ? DEV_OFFLINE : DEV_PARTIAL;
    if (s != DEV_ONLINE)
    {
        v->t_ok = d->now;
        if (s == DEV_OFFLINE)
            v->was_offline = true;
        if (newly && (!v->fault || s > v->state))
        {
            const bool first = !v->fault;
            v->fault = true;
            emit(d, DEV_EV_LOST, v->node, 0, s == DEV_OFFLINE ? 0u : which, 0);
            if (first) /* once per loss */
                dev_status_check(d, v->node);
        }
    }
    else if (v->fault && elapsed(d, v->t_ok, BUS_T_CAN_CLEAR_MS))
    {
        v->fault = false;
        emit(d, DEV_EV_BACK, v->node, 0, 0, 0);
        if (v->was_offline) /* may have been swapped or re-flashed meanwhile */
            ask_info(d, v->node);
        v->was_offline = false;
    }
    v->state = s;
}

static void unjudge(devices_t *d)
{
    uint8_t i, k;
    for (i = 0; i < d->n_dev; i++)
    {
        device_t *v = &d->dev[i];
        v->state = DEV_UNKNOWN;
        v->fault = false;
        v->t_ok = d->now;
        for (k = 0; k < v->n_frames; k++)
            v->frames[k].missing = false;
    }
}

void dev_poll(devices_t *d, bool ign, bool acc, uint32_t now)
{
    uint8_t i;
    d->now = now;

    if ((ign && !d->ign) || (acc && !d->acc) || !d->started)
        d->t_grace = now; /* IGN on, or ACC back after cranking */
    d->started = true;
    d->ign = ign;
    d->acc = acc;

    if (!ign || !acc)
    {
        if (d->armed)
            unjudge(d);
        d->armed = false;
        if (!ign)
            d->scanned = false;
    }
    else if (!d->armed && elapsed(d, d->t_grace, d->grace_ms))
    {
        d->armed = true;
        if (!d->scanned)
            add_job(d, JOB_INFO, BUS_NODE_BROADCAST, 0, 0);
        d->scanned = true;
    }
    if (d->armed)
        for (i = 0; i < d->n_dev; i++)
            judge_device(d, &d->dev[i]);

    run_service(d);
    run_config(d);
}

/* ---------------------------- values ------------------------------------ */

ch_result_t dev_read(devices_t *d, uint8_t node, uint8_t channel_id, float *out)
{
    device_t *v = dev_find(d, node);
    const bus_desc_t *c = v ? dev_channel(v, channel_id) : NULL;
    dev_frame_t *f = c ? find_frame(v, c->can_id) : NULL;
    if (!f)
        return CH_NONE;
    if (frame_stale(d, v, f))
        return CH_STALE;
    if (v->duplicate || !(f->data[f->dlc - 2] & BUS_FLAG_VALID))
        return CH_INVALID;
    return bus_channel_read(c, f->data, f->dlc, out) ? CH_OK : CH_FAULT;
}

uint8_t dev_flags(devices_t *d, uint8_t node, uint8_t channel_id)
{
    device_t *v = dev_find(d, node);
    const bus_desc_t *c = v ? dev_channel(v, channel_id) : NULL;
    dev_frame_t *f = c ? find_frame(v, c->can_id) : NULL;
    return f && !frame_stale(d, v, f) ? f->data[f->dlc - 2] : 0u;
}

bool dev_can_light(const devices_t *d)
{
    uint8_t i;
    if (!d->armed)
        return false;
    if (d->warn_fault || (d->bus_bad && d->n_dev > 0))
        return true;
    for (i = 0; i < d->n_dev; i++)
        if (d->dev[i].fault || (d->dev[i].duplicate && !d->dev[i].dup_ack))
            return true;
    for (i = 0; i < d->n_foreign; i++)
        if (d->foreign[i].seen && !d->foreign[i].ack)
            return true;
    return false;
}

uint32_t dev_lost_frames(const device_t *v)
{
    uint32_t n = 0;
    uint8_t i;
    for (i = 0; i < v->n_frames; i++)
        n += v->frames[i].lost;
    return n;
}

/* ---------------------------- user actions ------------------------------ */

void dev_set_bus_bad(devices_t *d, bool bad) { d->bus_bad = bad; }

void dev_status_check(devices_t *d, uint8_t node)
{
    device_t *v = dev_find(d, node);
    if (v && add_job(d, JOB_STATUS, node, 0, 0))
        v->status = DEV_ST_PENDING;
}

void dev_forget(devices_t *d, uint8_t node)
{
    device_t *v = dev_find(d, node);
    char key[8];
    uint8_t i;
    size_t rest;
    if (!v)
        return;
    key_for(key, 'd', node);
    d->hal->erase(d->hal->ctx, key);
    key_for(key, 'p', node);
    d->hal->erase(d->hal->ctx, key);
    i = (uint8_t)(v - d->dev);
    rest = (size_t)(d->n_dev - i - 1u);
    memmove(v, v + 1, rest * sizeof *v);
    d->n_dev--;
    d->probe[node].state = PROBE_NONE; /* if it is still there it comes back as new */
}

void dev_set_timeout(devices_t *d, uint8_t node, uint16_t ms)
{
    device_t *v = dev_find(d, node);
    if (!v)
        return;
    v->timeout_override = ms;
    save_device(d, v);
}

void dev_ack_duplicate(devices_t *d, uint8_t node)
{
    device_t *v = dev_find(d, node);
    if (v)
        v->dup_ack = true;
}

void dev_ack_foreign(devices_t *d, uint8_t index)
{
    if (index >= d->n_foreign)
        return;
    d->foreign[index].ack = true;
    save_foreign(d);
}

void dev_init(devices_t *d, const dev_hal_t *hal, uint32_t now)
{
    rec_foreign_t r[DEV_MAX_FOREIGN];
    size_t n;
    uint8_t node, i;
    memset(d, 0, sizeof *d);
    d->hal = hal;
    d->now = now;
    d->grace_ms = BUS_T_GRACE_MS;
    for (node = BUS_NODE_MIN; node <= BUS_NODE_MAX; node++)
        load_device(d, node);
    n = hal->load(hal->ctx, "foreign", r, sizeof r) / sizeof r[0];
    for (i = 0; i < n && i < DEV_MAX_FOREIGN; i++)
    {
        if (r[i].kind >= FOREIGN_SELF)
            continue;
        d->foreign[d->n_foreign].kind = (foreign_kind_t)r[i].kind;
        d->foreign[d->n_foreign].key = r[i].key;
        d->foreign[d->n_foreign].ack = true;
        d->n_foreign++;
    }
}
