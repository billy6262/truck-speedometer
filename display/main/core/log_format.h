/*
 * log_format.h  —  what the log files contain. Portable, so it can be tested.
 *
 * log.bin: "SPD2" | u16 n | n × { u8 node, u8 channel, char name[12] } then records
 *          { u64 uptime_us, u32 flags, f64 lat, f64 lon, f64 total_m, f32 v[n] },
 *          NaN = not available. Values are in base units.
 * log.csv: the same, as text.
 * The channel set is fixed per file; a new device starts a new file.
 */
#ifndef LOG_FORMAT_H
#define LOG_FORMAT_H

#include "app.h"

#define LOG_MAX_CHANNELS 96u

#define LF_IGN 0x00000001u
#define LF_ACC 0x00000002u
#define LF_HIGH_BEAM 0x00000004u
#define LF_NIGHT 0x00000008u
#define LF_HEADLIGHTS 0x00000010u
#define LF_ENGINE 0x00000020u
#define LF_SRC_SHIFT 6u       /* 2 bits: speed_src_id_t        */
#define LF_WARN_SHIFT 8u      /* 7 bits: warning condition true */
#define LF_LIT_SHIFT 16u      /* 7 bits: warning light on       */

typedef struct
{
    uint16_t n;
    chan_ref_t ch[LOG_MAX_CHANNELS];
} log_layout_t;

typedef struct
{
    uint64_t uptime_us;
    uint32_t flags;
    double lat, lon, total_m;
    float v[LOG_MAX_CHANNELS];
} log_row_t;

void log_layout(app_t *a, log_layout_t *l);
bool log_layout_same(app_t *a, const log_layout_t *l);
void log_sample(app_t *a, const log_layout_t *l, uint64_t uptime_us, log_row_t *r);

size_t log_bin_header(const log_layout_t *l, uint8_t *buf, size_t cap);
size_t log_bin_row(const log_layout_t *l, const log_row_t *r, uint8_t *buf, size_t cap);
size_t log_csv_header(const log_layout_t *l, char *buf, size_t cap);
size_t log_csv_row(const log_layout_t *l, const log_row_t *r, char *buf, size_t cap);

#define LOG_GPX_HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" \
                     "<gpx version=\"1.1\" creator=\"speedometer\" xmlns=\"http://www.topografix.com/GPX/1/1\">\n<trk><trkseg>\n"
#define LOG_GPX_TAIL "</trkseg></trk></gpx>\n"
/* 0 = nothing to write (no fix). */
size_t log_gpx_point(const app_t *a, char *buf, size_t cap);

#endif /* LOG_FORMAT_H */
