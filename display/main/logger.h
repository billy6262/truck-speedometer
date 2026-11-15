/*
 * logger.h — microSD data logger (raw CAN + binary + CSV). Auto new file-set per
 * power-on session, GPS/RTC timestamps, periodic flush, power-loss safe close.
 */
#ifndef GAUGE_LOGGER_H
#define GAUGE_LOGGER_H

#include <stdbool.h>
#include <stdint.h>
#include "can_bus.h"

typedef struct
{
    bool enable_raw;
    bool enable_bin;
    bool enable_csv;
    uint16_t bin_hz;    /* binary sample rate  */
    uint16_t csv_hz;    /* csv sample rate      */
    uint32_t rotate_mb; /* rotate file at size  */
} logger_cfg_t;

/* Start the logger task + mount SD. Returns false if SD mount fails. */
bool logger_start(const logger_cfg_t *cfg);

/* Non-blocking submit of a raw CAN frame (called from CAN RX task). */
void logger_submit_raw(const raw_frame_t *f);

/* Flush + close current files safely (call on ignition-off / safe-eject). */
void logger_safe_close(void);

/* Free space / current session info for the Logs UI. */
uint64_t logger_free_bytes(void);
const char *logger_session_dir(void);

#endif /* GAUGE_LOGGER_H */
