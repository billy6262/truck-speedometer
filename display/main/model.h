/*
 * model.h — shared telemetry model for the display. Populated by the CAN RX task,
 * read by the LVGL UI and the logger. Thread-safe via a mutex.
 */
#ifndef GAUGE_MODEL_H
#define GAUGE_MODEL_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* Warning flag bits (computed on the display from thresholds). */
#define WARN_OIL_PRESSURE 0x0001u
#define WARN_COOLANT_HOT 0x0002u
#define WARN_OIL_HOT 0x0004u
#define WARN_LOW_VOLTAGE 0x0008u
#define WARN_LOW_FUEL 0x0010u

typedef struct
{
    /* speed (0x100) */
    float wheel_mph;
    float gps_mph;
    bool gps_fix;
    uint32_t t_speed_ms;

    /* engine (0x200 / 0x201) */
    uint16_t rpm;
    float coolant_c;
    uint32_t t_eng1_ms;
    uint16_t oil_kpa;
    float oil_c;
    uint32_t t_eng2_ms;

    /* fuel/aux (0x300) */
    uint8_t fuel_pct;
    float batt_v;
    uint32_t t_fuel_ms;

    /* motor status (0x400) */
    uint16_t motor_target_rpm;
    uint16_t motor_actual_rpm;
    uint8_t motor_state;
    uint32_t t_motor_ms;

    /* time (0x101) */
    bool time_valid;
    struct tm utc;

    uint16_t warn_flags;
} telemetry_t;

void model_init(void);
void model_lock(void);
void model_unlock(void);
telemetry_t *model_get(void);          /* call between lock/unlock */
void model_snapshot(telemetry_t *out); /* atomic copy */

/* stale if a source hasn't updated within its timeout (ms). */
bool model_source_stale(uint32_t t_last_ms, uint32_t timeout_ms);

/* recompute warn_flags from current values + thresholds (call after updates). */
void model_update_warnings(void);

#endif /* GAUGE_MODEL_H */
