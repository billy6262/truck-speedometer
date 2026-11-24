/*
 * bus.h  —  CAN protocol v2, shared by every node and the speedometer.
 * ----------------------------------------------------------------------------
 * Pure C99 / C++11, no Arduino or ESP-IDF dependencies. The specification is
 * docs/protocol-can-v2.md; "§" below refers to its sections.
 *
 * Bus: Classic CAN 2.0A, 500 kbps, 11-bit IDs, little-endian payloads.
 * ----------------------------------------------------------------------------
 */
#ifndef BUS_H
#define BUS_H

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
#define BUS_STATIC_ASSERT(c, msg) static_assert(c, msg)
#else
#define BUS_STATIC_ASSERT(c, msg) _Static_assert(c, msg)
#endif

#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "bus.h needs a little-endian GCC/Clang target"
#endif

#define BUS_PROTO_VERSION 2u
#define BUS_BITRATE_BPS 500000u

/* ======================== Node IDs (§2) ================================== */
#define BUS_NODE_A 1u
#define BUS_NODE_MOTOR 2u /* reserved, not in use */
#define BUS_NODE_ENGINE 3u
#define BUS_NODE_FUEL 4u
#define BUS_NODE_SPEEDO 5u
#define BUS_NODE_MIN 1u
#define BUS_NODE_MAX 47u
#define BUS_NODE_BROADCAST 0xFFu /* NODE_INFO requests only */

/* ======================== CAN IDs (§3) =================================== */
#define BUS_ID_DATA(node, n) (0x100u + ((unsigned)(node) << 4) + (unsigned)(n))
#define BUS_ID_CFG_SET 0x500u
#define BUS_ID_CFG_ACK(node) (0x580u + (unsigned)(node))
#define BUS_ID_SVC_REQ 0x600u
#define BUS_ID_SVC_RESP(node) (0x680u + (unsigned)(node))

#define BUS_ID_WHEEL 0x110u   /* NODE A: wheel speed + VR frequency */
#define BUS_ID_ENGINE1 0x130u /* Engine: RPM + coolant              */
#define BUS_ID_ENGINE2 0x131u /* Engine: oil pressure + oil temp    */
#define BUS_ID_FUELAUX 0x140u /* Fuel: level + battery (future)     */

typedef enum
{
    BUS_CLASS_UNKNOWN = 0, /* outside the map: non-compliant source */
    BUS_CLASS_DATA,
    BUS_CLASS_CFG_SET,
    BUS_CLASS_CFG_ACK,
    BUS_CLASS_SVC_REQ,
    BUS_CLASS_SVC_RESP
} bus_class_t;

/* What an 11-bit ID is for. *node = the node that owns it, 0 if none. */
static inline bus_class_t bus_classify(uint32_t id, uint8_t *node)
{
    bus_class_t c = BUS_CLASS_UNKNOWN;
    uint8_t n = 0;
    if (id >= BUS_ID_DATA(BUS_NODE_MIN, 0) && id <= BUS_ID_DATA(BUS_NODE_MAX, 15))
    {
        c = BUS_CLASS_DATA;
        n = (uint8_t)((id - 0x100u) >> 4);
    }
    else if (id == BUS_ID_CFG_SET)
        c = BUS_CLASS_CFG_SET;
    else if (id == BUS_ID_SVC_REQ)
        c = BUS_CLASS_SVC_REQ;
    else if (id >= BUS_ID_CFG_ACK(BUS_NODE_MIN) && id <= BUS_ID_CFG_ACK(BUS_NODE_MAX))
    {
        c = BUS_CLASS_CFG_ACK;
        n = (uint8_t)(id - 0x580u);
    }
    else if (id >= BUS_ID_SVC_RESP(BUS_NODE_MIN) && id <= BUS_ID_SVC_RESP(BUS_NODE_MAX))
    {
        c = BUS_CLASS_SVC_RESP;
        n = (uint8_t)(id - 0x680u);
    }
    if (node)
        *node = n;
    return c;
}

/* ======================== Values and flags (§1.2, §3.2) ================== */
#define BUS_NA_U8 0xFFu
#define BUS_NA_I8 ((int8_t)-128)
#define BUS_NA_U16 0xFFFFu
#define BUS_NA_I16 ((int16_t)-32768)
#define BUS_NA_U32 0xFFFFFFFFu
#define BUS_NA_I32 ((int32_t)(-2147483647 - 1))

#define BUS_FLAG_VALID 0x01u       /* node initialized and measured      */
#define BUS_FLAG_SIGNAL_LOST 0x02u /* pulse input has no signal          */
#define BUS_FLAG_FAULT 0x04u       /* a channel in this frame has failed */

/* Round and saturate a scaled value to its wire type. NaN = "not available". */
static inline uint8_t bus_sat_u8(float v)
{
    if (isnan(v))
        return BUS_NA_U8;
    if (v <= 0.0f)
        return 0;
    return v >= 254.0f ? 254u : (uint8_t)lroundf(v);
}

static inline uint16_t bus_sat_u16(float v)
{
    if (isnan(v))
        return BUS_NA_U16;
    if (v <= 0.0f)
        return 0;
    return v >= 65534.0f ? 65534u : (uint16_t)lroundf(v);
}

static inline int16_t bus_sat_i16(float v)
{
    if (isnan(v))
        return BUS_NA_I16;
    if (v <= -32767.0f)
        return -32767;
    return v >= 32767.0f ? (int16_t)32767 : (int16_t)lroundf(v);
}

/* ======================== Frames ========================================= */
#define BUS_PACKED __attribute__((packed))

/* Every data frame ends with flags, seq (§3.1). */
typedef struct BUS_PACKED
{
    uint16_t wheel_mph_x10;
    uint16_t vr_hz_x10;
    uint8_t flags;
    uint8_t seq;
} bus_wheel_t; /* 0x110 */

typedef struct BUS_PACKED
{
    uint16_t rpm;
    int16_t coolant_c_x10;
    uint8_t flags;
    uint8_t seq;
} bus_engine1_t; /* 0x130 */

typedef struct BUS_PACKED
{
    uint16_t oil_kpa;
    int16_t oil_c_x10;
    uint8_t flags;
    uint8_t seq;
} bus_engine2_t; /* 0x131 */

typedef struct BUS_PACKED
{
    uint8_t fuel_pct;
    uint16_t batt_mv;
    uint8_t flags;
    uint8_t seq;
} bus_fuelaux_t; /* 0x140 (future) */

typedef struct BUS_PACKED
{
    uint8_t node_id;
    uint8_t param_id;
    int32_t value;
    uint8_t seq;
} bus_cfg_set_t; /* 0x500 */

typedef struct BUS_PACKED
{
    uint8_t src_id;
    uint8_t param_id;
    int32_t echo;
    uint8_t status; /* BUS_CFG_* */
    uint8_t seq;
} bus_cfg_ack_t; /* 0x580 + node */

typedef struct BUS_PACKED
{
    uint8_t node_id;
    uint8_t service; /* BUS_SVC_* */
    uint8_t arg0;
    uint8_t arg1;
    uint8_t reserved[3];
    uint8_t seq;
} bus_svc_req_t; /* 0x600 */

typedef struct BUS_PACKED
{
    uint8_t src_id;
    uint8_t service;
    uint8_t index;
    uint8_t part;
    uint8_t data[4];
} bus_svc_resp_t; /* 0x680 + node */

BUS_STATIC_ASSERT(sizeof(bus_wheel_t) == 6, "0x110 size");
BUS_STATIC_ASSERT(sizeof(bus_engine1_t) == 6, "0x130 size");
BUS_STATIC_ASSERT(sizeof(bus_engine2_t) == 6, "0x131 size");
BUS_STATIC_ASSERT(sizeof(bus_fuelaux_t) == 5, "0x140 size");
BUS_STATIC_ASSERT(sizeof(bus_cfg_set_t) == 7, "CFG_SET size");
BUS_STATIC_ASSERT(sizeof(bus_cfg_ack_t) == 8, "CFG_ACK size");
BUS_STATIC_ASSERT(sizeof(bus_svc_req_t) == 8, "SVC_REQ size");
BUS_STATIC_ASSERT(sizeof(bus_svc_resp_t) == 8, "SVC_RESP size");

/* ======================== Config (§4) ==================================== */
#define BUS_CFG_OK 0u
#define BUS_CFG_BAD_PARAM 1u
#define BUS_CFG_BAD_VALUE 2u
#define BUS_CFG_SAVE_FAILED 3u
#define BUS_CFG_BUSY 4u

#define BUS_PARAM_K_SENSOR 0x10u /* NODE A: Hz per mph, milli-units */
/* 0x20..0x24 reserved with the motor node */
#define BUS_PARAM_COOLANT_TRIM 0x30u  /* Engine: 0.1 C                 */
#define BUS_PARAM_OILP_TRIM 0x31u     /* Engine: kPa                   */
#define BUS_PARAM_OILT_TRIM 0x32u     /* Engine: 0.1 C                 */
#define BUS_PARAM_TACH_PPR 0x33u      /* Engine: pulses per revolution */
#define BUS_PARAM_COOLANT_CURVE 0x34u /* Engine: curve points (§4.2)   */
#define BUS_PARAM_OILP_CURVE 0x35u
#define BUS_PARAM_OILT_CURVE 0x36u

/* Sender curves (§4.2): mV -> channel raw value, 2..10 points. */
#define BUS_CURVE_MAX 10u
#define BUS_CURVE_COMMIT 0xFu /* point index meaning "commit" / "count" */

typedef struct
{
    uint16_t mv[BUS_CURVE_MAX];
    int16_t y[BUS_CURVE_MAX];
    uint8_t n;
    uint8_t reserved; /* keep 0: the struct is stored as a blob */
} bus_curve_t;

static inline int32_t bus_curve_pack(uint8_t index, uint16_t mv, int16_t y)
{
    uint32_t u = ((uint32_t)(index & 0xFu) << 28) | ((uint32_t)(mv & 0xFFFu) << 16) | (uint16_t)y;
    int32_t v;
    memcpy(&v, &u, sizeof v);
    return v;
}

static inline void bus_curve_unpack(int32_t value, uint8_t *index, uint16_t *mv, int16_t *y)
{
    uint32_t u;
    uint16_t lo;
    memcpy(&u, &value, sizeof u);
    lo = (uint16_t)u;
    *index = (uint8_t)(u >> 28);
    *mv = (uint16_t)((u >> 16) & 0xFFFu);
    memcpy(y, &lo, sizeof lo);
}

static inline bool bus_curve_ok(const bus_curve_t *c)
{
    uint8_t i;
    if (c->n < 2u || c->n > BUS_CURVE_MAX)
        return false;
    for (i = 0; i < c->n; i++)
    {
        if (c->mv[i] > 4095u || c->y[i] == BUS_NA_I16)
            return false;
        if (i > 0 && c->mv[i] <= c->mv[i - 1])
            return false;
    }
    return true;
}

/* Linear between points, held at the end points. The curve must be valid. */
static inline float bus_curve_eval(const bus_curve_t *c, float mv)
{
    uint8_t i;
    if (isnan(mv))
        return mv;
    if (mv <= (float)c->mv[0])
        return (float)c->y[0];
    for (i = 1; i < c->n; i++)
    {
        if (mv <= (float)c->mv[i])
        {
            float x0 = (float)c->mv[i - 1], x1 = (float)c->mv[i];
            float y0 = (float)c->y[i - 1], y1 = (float)c->y[i];
            return y0 + (y1 - y0) * (mv - x0) / (x1 - x0);
        }
    }
    return (float)c->y[c->n - 1];
}

/* ======================== Services (§5) ================================== */
#define BUS_SVC_STATUS 0x01u
#define BUS_SVC_NODE_INFO 0x02u
#define BUS_SVC_CHANNEL_DESC 0x03u
#define BUS_SVC_PARAM_GET 0x04u
#define BUS_SVC_NAK 0x80u /* OR'd onto the service */

#define BUS_NAK_UNKNOWN_SERVICE 1u
#define BUS_NAK_BAD_ARG 2u
#define BUS_NAK_NOT_READY 3u

#define BUS_STATUS_OKAY 0u
#define BUS_STATUS_ERROR 1u

#define BUS_ERR_NVS 0x0001u   /* stored config failed to load       */
#define BUS_ERR_CAN 0x0002u   /* TX errors high or recent bus-off   */
#define BUS_ERR_PARAM 0x0004u /* stored parameter outside its range */
#define BUS_ERR_NODE_MASK 0xFFF0u
#define BUS_ERR_ENGINE_COOLANT 0x0010u
#define BUS_ERR_ENGINE_OILP 0x0020u
#define BUS_ERR_ENGINE_OILT 0x0040u

#define BUS_NODE_INFO_PARTS 5u
#define BUS_DESC_PARTS 12u
#define BUS_DESC_LEN 48u
#define BUS_MAX_CHANNELS 32u
#define BUS_NODE_NAME_LEN 8u
#define BUS_CH_NAME_LEN 12u
#define BUS_UNIT_LABEL_LEN 8u

#define BUS_TYPE_U8 0u
#define BUS_TYPE_I8 1u
#define BUS_TYPE_U16 2u
#define BUS_TYPE_I16 3u
#define BUS_TYPE_U32 4u
#define BUS_TYPE_I32 5u
#define BUS_TYPE_BIT(bit) (6u | ((unsigned)(bit) << 4)) /* bit 0..7 */

#define BUS_STYLE_NUMBER 0u
#define BUS_STYLE_ARC_GAUGE 1u
#define BUS_STYLE_BAR 2u
#define BUS_STYLE_SYMBOL 3u

#define BUS_UNIT_NONE 0u
#define BUS_UNIT_SPEED 1u    /* mph */
#define BUS_UNIT_DISTANCE 2u /* mi  */
#define BUS_UNIT_TEMP 3u     /* C   */
#define BUS_UNIT_PRESSURE 4u /* kPa */
#define BUS_UNIT_VOLTAGE 5u  /* V   */
#define BUS_UNIT_PERCENT 6u  /* %   */
#define BUS_UNIT_RPM 7u      /* rpm */
#define BUS_UNIT_FREQ 8u     /* Hz  */
#define BUS_UNIT_TIME 9u     /* s   */

/* A channel as a node declares it. Field order follows the tables in §7. */
typedef struct
{
    const char *name; /* ASCII, up to 12 bytes */
    uint16_t can_id;
    uint8_t byte_offset;
    uint8_t type; /* BUS_TYPE_* */
    float scale;
    float offset;
    uint8_t unit_type;
    const char *unit_label; /* UTF-8, up to 8 bytes */
    float min;
    float max;
    uint8_t style;
    uint16_t period_ms;
    uint8_t channel_id; /* permanent, never reused */
} bus_channel_t;

/* A channel as the speedometer receives it. */
typedef struct
{
    uint16_t can_id;
    uint8_t byte_offset;
    uint8_t type;
    float scale;
    float offset;
    float min;
    float max;
    uint16_t period_ms;
    uint8_t style;
    uint8_t unit_type;
    char name[BUS_CH_NAME_LEN + 1];
    char unit_label[BUS_UNIT_LABEL_LEN + 1];
    uint8_t channel_id;
} bus_desc_t;

/* CRC-16/CCITT-FALSE. Start with 0xFFFF; chain calls to cover several blocks. */
static inline uint16_t bus_crc16(uint16_t crc, const uint8_t *p, size_t len)
{
    while (len--)
    {
        int b;
        crc = (uint16_t)(crc ^ (uint16_t)(*p++ << 8));
        for (b = 0; b < 8; b++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
}

/* Copy text into a zero-padded field, never splitting a UTF-8 character. */
static inline void bus_put_text(uint8_t *dst, size_t len, const char *src)
{
    size_t n = strlen(src);
    if (n > len)
    {
        n = len;
        while (n > 0 && ((uint8_t)src[n] & 0xC0u) == 0x80u)
            n--;
    }
    memset(dst, 0, len);
    memcpy(dst, src, n);
}

static inline void bus_desc_encode(const bus_channel_t *c, uint8_t out[BUS_DESC_LEN])
{
    memset(out, 0, BUS_DESC_LEN);
    memcpy(out + 0, &c->can_id, 2);
    out[2] = c->byte_offset;
    out[3] = c->type;
    memcpy(out + 4, &c->scale, 4);
    memcpy(out + 8, &c->offset, 4);
    memcpy(out + 12, &c->min, 4);
    memcpy(out + 16, &c->max, 4);
    memcpy(out + 20, &c->period_ms, 2);
    out[22] = c->style;
    out[23] = c->unit_type;
    bus_put_text(out + 24, BUS_CH_NAME_LEN, c->name);
    bus_put_text(out + 36, BUS_UNIT_LABEL_LEN, c->unit_label);
    out[44] = c->channel_id;
}

/* Unknown style / unit_type fall back to NUMBER / NONE (§5.3). */
static inline void bus_desc_decode(const uint8_t in[BUS_DESC_LEN], bus_desc_t *d)
{
    memset(d, 0, sizeof *d);
    memcpy(&d->can_id, in + 0, 2);
    d->byte_offset = in[2];
    d->type = in[3];
    memcpy(&d->scale, in + 4, 4);
    memcpy(&d->offset, in + 8, 4);
    memcpy(&d->min, in + 12, 4);
    memcpy(&d->max, in + 16, 4);
    memcpy(&d->period_ms, in + 20, 2);
    d->style = in[22] <= BUS_STYLE_SYMBOL ? in[22] : (uint8_t)BUS_STYLE_NUMBER;
    d->unit_type = in[23] <= BUS_UNIT_TIME ? in[23] : (uint8_t)BUS_UNIT_NONE;
    memcpy(d->name, in + 24, BUS_CH_NAME_LEN);
    memcpy(d->unit_label, in + 36, BUS_UNIT_LABEL_LEN);
    d->channel_id = in[44];
}

/* CRC over a whole channel table (§5.2). */
static inline uint16_t bus_desc_crc(const bus_channel_t *ch, uint8_t n)
{
    uint16_t crc = 0xFFFFu;
    uint8_t i, buf[BUS_DESC_LEN];
    for (i = 0; i < n; i++)
    {
        bus_desc_encode(&ch[i], buf);
        crc = bus_crc16(crc, buf, sizeof buf);
    }
    return crc;
}

/* Bytes a channel type occupies, 0 = unknown type. */
static inline uint8_t bus_type_size(uint8_t type)
{
    const uint8_t t = type & 0x0Fu, hi = type >> 4;
    if (t == 6u)
        return hi <= 7u ? 1u : 0u;
    if (t > 6u || hi != 0u)
        return 0u;
    return (uint8_t)(1u << (t >> 1));
}

typedef enum
{
    BUS_DESC_OK = 0,
    BUS_DESC_SKIP, /* unknown type: ignore this channel       */
    BUS_DESC_BAD   /* breaks the rules: node is non-compliant */
} bus_desc_check_t;

/* Check one received descriptor (§5.3). */
static inline bus_desc_check_t bus_desc_check(uint8_t node, const bus_desc_t *d)
{
    const uint8_t size = bus_type_size(d->type);
    uint8_t owner;
    if (bus_classify(d->can_id, &owner) != BUS_CLASS_DATA || owner != node)
        return BUS_DESC_BAD;
    if (d->period_ms < 10u || !isfinite(d->scale) || !isfinite(d->offset))
        return BUS_DESC_BAD;
    if (size == 0u)
        return BUS_DESC_SKIP;
    /* Channel bytes are 0..5; a BIT may also be in the flags byte (6 at most). */
    if ((unsigned)d->byte_offset + size > ((d->type & 0x0Fu) == 6u ? 7u : 6u))
        return BUS_DESC_BAD;
    return BUS_DESC_OK;
}

/* Frame timeout from its period (§6.2). */
static inline uint32_t bus_frame_timeout_ms(uint16_t period_ms)
{
    const uint32_t t = 3u * (uint32_t)period_ms;
    if (t < 250u)
        return 250u;
    return t > 5000u ? 5000u : t;
}

/* Read one channel out of a received data frame. False = not valid, show "--"
 * (§3.3 rules 2-4; staleness is for the caller to check). */
static inline bool bus_channel_read(const bus_desc_t *d, const uint8_t *data, uint8_t dlc, float *out)
{
    const uint8_t size = bus_type_size(d->type), t = d->type & 0x0Fu;
    uint32_t u = 0;
    double raw;
    if (dlc < 3u || dlc > 8u || size == 0u || !(data[dlc - 2] & BUS_FLAG_VALID))
        return false;
    if ((unsigned)d->byte_offset + size > (unsigned)dlc - (t == 6u ? 1u : 2u))
        return false;
    memcpy(&u, data + d->byte_offset, size);
    if (t == 6u)
        raw = (double)((u >> (d->type >> 4)) & 1u);
    else
    {
        const bool is_signed = (t & 1u) != 0u;
        const uint32_t top = 1ul << (8u * size - 1u);  /* sign bit */
        const uint32_t ones = top | (top - 1u);        /* all bits */
        if (u == (is_signed ? top : ones))
            return false; /* "not available" */
        raw = (double)u;
        if (is_signed && (u & top))
            raw -= (double)ones + 1.0;
    }
    *out = (float)(raw * (double)d->scale + (double)d->offset);
    return true;
}

/* ======================== Timing (§9) ==================================== */
#define BUS_T_GRACE_MS 8000u
#define BUS_T_CAN_CLEAR_MS 1000u
#define BUS_T_SVC_TIMEOUT_MS 200u
#define BUS_T_SVC_ATTEMPTS 3u
#define BUS_T_INFO_JITTER_MS 50u
#define BUS_T_INFO_LISTEN_MS 200u
#define BUS_T_NAK_RETRY_MS 500u
#define BUS_T_CFG_ACK_MS 500u
#define BUS_T_CFG_RESENDS 2u
#define BUS_T_STAGING_MS 30000u
#define BUS_T_BUSOFF_MIN_MS 100u
#define BUS_T_BUSOFF_MAX_MS 1000u
#define BUS_T_BUSOFF_REPORT_MS 60000u
#define BUS_TEC_LIMIT 96u
#define BUS_TX_QUEUE_LEN 16u
#define BUS_RX_QUEUE_LEN_NODE 16u
#define BUS_RX_QUEUE_LEN_SPEEDO 64u

#endif /* BUS_H */
