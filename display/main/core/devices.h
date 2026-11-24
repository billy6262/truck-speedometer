/*
 * devices.h  —  speedometer side of CAN protocol v2 (docs/protocol-can-v2.md):
 * discovery, device registry, presence, channel values, services, config, and
 * what lights CAN.
 * ----------------------------------------------------------------------------
 * Portable C, no ESP-IDF. Not thread-safe: the app calls it under its lock.
 * Times are millis (uint32_t, may wrap).
 * ----------------------------------------------------------------------------
 */
#ifndef DEVICES_H
#define DEVICES_H

#include "bus.h"

#define DEV_MAX 16u
#define DEV_MAX_FRAMES 16u
#define DEV_MAX_FOREIGN 16u
#define DEV_MAX_JOBS 48u
#define DEV_MAX_CFG 64u
#define DEV_MAX_PARAMS 12u

/* ---------------------------- events ------------------------------------ */
typedef enum
{
    DEV_EV_NEW = 1,       /* device added                                   */
    DEV_EV_REPLACED,      /* same node ID, new hardware                     */
    DEV_EV_DUPLICATE,     /* two devices with one node ID                   */
    DEV_EV_CHANGED,       /* descriptors re-read                            */
    DEV_EV_LOST,          /* arg = missing frame ID, 0 = whole device       */
    DEV_EV_BACK,
    DEV_EV_FOREIGN,       /* non-compliant source; arg = foreign_t.key      */
    DEV_EV_STATUS,        /* status check finished; arg = DEV_ST_*          */
    DEV_EV_CFG,           /* config finished; arg = BUS_CFG_* or DEV_CFG_*  */
    DEV_EV_PARAM          /* PARAM_GET finished; value in value             */
} dev_event_type_t;

#define DEV_CFG_NO_ACK 0x100u
#define DEV_CFG_QUEUE_FULL 0x101u

typedef struct
{
    dev_event_type_t type;
    uint8_t node;
    uint8_t param;
    uint32_t arg;
    int32_t value;
} dev_event_t;

typedef struct
{
    void *ctx;
    bool (*send)(void *ctx, uint16_t id, const uint8_t *data, uint8_t len);
    bool (*save)(void *ctx, const char *key, const void *buf, size_t len);
    /* Bytes read, 0 = nothing stored. */
    size_t (*load)(void *ctx, const char *key, void *buf, size_t cap);
    void (*erase)(void *ctx, const char *key);
    void (*event)(void *ctx, const dev_event_t *e);
} dev_hal_t;

/* ---------------------------- devices ----------------------------------- */
typedef enum
{
    DEV_UNKNOWN = 0, /* not judged: IGN off, or in the grace period */
    DEV_ONLINE,
    DEV_PARTIAL,
    DEV_OFFLINE
} dev_state_t;

typedef enum
{
    DEV_ST_NONE = 0,
    DEV_ST_PENDING,
    DEV_ST_OKAY,
    DEV_ST_ERROR,
    DEV_ST_NO_RESPONSE,
    DEV_ST_UNSUPPORTED
} dev_status_t;

typedef struct
{
    uint16_t id;
    uint16_t period_ms;
    bool seen;        /* since power-up */
    uint32_t t_fresh; /* last time seq changed */
    uint8_t seq;
    uint8_t dlc;
    uint8_t data[8];
    uint32_t lost;    /* frames missed, by seq gaps */
    bool missing;
} dev_frame_t;

typedef struct
{
    uint8_t id;
    uint8_t n; /* 1 = scalar, else curve points */
    int32_t v[BUS_CURVE_MAX];
} dev_param_t;

typedef struct
{
    /* stored */
    uint8_t node;
    uint8_t fw_ver;
    uint8_t n_ch;
    uint16_t desc_crc;
    uint16_t timeout_override; /* ms, 0 = from the descriptors */
    uint32_t serial;
    char name[BUS_NODE_NAME_LEN + 1];
    uint8_t n_params;
    dev_param_t params[DEV_MAX_PARAMS]; /* last acked values */
    /* this power-up */
    bus_desc_t ch[BUS_MAX_CHANNELS];
    bool ch_ok[BUS_MAX_CHANNELS]; /* known type */
    uint8_t n_frames;
    dev_frame_t frames[DEV_MAX_FRAMES];
    uint32_t serial_now; /* serial reported since power-up, 0 = none yet */
    uint32_t serial_dup; /* the other serial of a duplicate */
    bool duplicate;
    bool dup_ack;
    dev_state_t state;
    bool fault;          /* lights CAN until 1 s of normal traffic */
    bool was_offline;
    uint32_t t_ok;       /* since when all frames have been arriving */
    dev_status_t status;
    uint16_t err_code;
} device_t;

typedef enum
{
    FOREIGN_NODE = 0, /* key = node ID: doesn't answer or breaks the rules */
    FOREIGN_VERSION,  /* key = node ID: other protocol version             */
    FOREIGN_ID,       /* key = 11-bit ID outside the map, 0x500, 0x600     */
    FOREIGN_EXT,      /* key = 29-bit ID                                   */
    FOREIGN_REMOTE,   /* key = ID of a remote frame                        */
    FOREIGN_SELF      /* another device uses the speedometer's ID          */
} foreign_kind_t;

typedef struct
{
    foreign_kind_t kind;
    uint32_t key;
    uint8_t info; /* protocol version for FOREIGN_VERSION */
    bool seen;    /* this power-up */
    bool ack;
    uint32_t t_last;
} foreign_t;

typedef struct
{
    uint8_t type, node, a0, a1;
} dev_job_t;

typedef struct
{
    uint8_t node, param;
    int32_t value;
    uint8_t group; /* entries of one curve upload share a group */
} dev_cfg_t;

typedef struct
{
    const dev_hal_t *hal;
    uint32_t now;

    device_t dev[DEV_MAX];
    uint8_t n_dev;
    foreign_t foreign[DEV_MAX_FOREIGN];
    uint8_t n_foreign;

    /* discovery, per node ID */
    struct
    {
        uint8_t state; /* 0 = not asked, 1 = queued, 2 = answered, 3 = failed */
        uint32_t t_frame;
        bool has_frame;
    } probe[BUS_NODE_MAX + 1];

    /* power and grace */
    bool ign, acc, armed, scanned, started;
    uint32_t t_grace;
    uint32_t grace_ms;

    /* bus, from the driver */
    bool bus_bad;
    bool warn_fault; /* a sensor behind an enabled warning has failed */

    /* service client */
    dev_job_t jobs[DEV_MAX_JOBS];
    uint8_t n_jobs;
    bool req_active, req_wait;
    dev_job_t req;
    uint8_t req_attempt, req_seq, req_retry_dup, fetch_index, fetch_round;
    uint32_t req_t;
    uint16_t part_mask;
    uint8_t part_buf[BUS_DESC_LEN];
    uint8_t fetch[BUS_MAX_CHANNELS][BUS_DESC_LEN];
    uint8_t fetch_n;
    uint16_t fetch_crc;
    struct
    {
        uint8_t mask;
        bool conflict;
        uint32_t other_serial;
        uint8_t d[4 * BUS_NODE_INFO_PARTS];
    } info[BUS_NODE_MAX + 1];

    /* config client */
    dev_cfg_t cfgq[DEV_MAX_CFG];
    uint8_t n_cfg;
    bool cfg_active, cfg_wait;
    uint8_t cfg_tries, cfg_seq, cfg_group;
    uint32_t cfg_t;
    dev_param_t cfg_curve; /* points acked so far */
} devices_t;

/* Load stored devices. */
void dev_init(devices_t *d, const dev_hal_t *hal, uint32_t now);

/* Every received frame. */
void dev_rx(devices_t *d, uint32_t id, bool ext, bool remote, const uint8_t *data, uint8_t dlc, uint32_t now);

/* Call every 10 ms or so. */
void dev_poll(devices_t *d, bool ign, bool acc, uint32_t now);

/* Bus-off or error-passive, from the driver. */
void dev_set_bus_bad(devices_t *d, bool bad);

device_t *dev_find(devices_t *d, uint8_t node);
const bus_desc_t *dev_channel(const device_t *v, uint8_t channel_id);

typedef enum
{
    CH_OK = 0,
    CH_NONE,   /* no such device or channel        */
    CH_STALE,  /* no data                          */
    CH_INVALID,/* FLAG_VALID clear, or duplicate   */
    CH_FAULT   /* frame is fine, channel "not available" */
} ch_result_t;
ch_result_t dev_read(devices_t *d, uint8_t node, uint8_t channel_id, float *out);
/* Flags byte of the frame a channel is on; 0 if stale. */
uint8_t dev_flags(devices_t *d, uint8_t node, uint8_t channel_id);

/* Anything lighting CAN right now? */
bool dev_can_light(const devices_t *d);

/* User actions */
void dev_status_check(devices_t *d, uint8_t node);
void dev_forget(devices_t *d, uint8_t node);
void dev_set_timeout(devices_t *d, uint8_t node, uint16_t ms); /* 0 = default */
void dev_ack_duplicate(devices_t *d, uint8_t node);
void dev_ack_foreign(devices_t *d, uint8_t index);
bool dev_cfg_set(devices_t *d, uint8_t node, uint8_t param, int32_t value);
bool dev_cfg_curve(devices_t *d, uint8_t node, uint8_t param, const bus_curve_t *c);
void dev_param_get(devices_t *d, uint8_t node, uint8_t param, uint8_t point);
/* Send every stored parameter again; returns how many were queued. */
int dev_restore(devices_t *d, uint8_t node);
uint32_t dev_lost_frames(const device_t *v);

#endif /* DEVICES_H */
