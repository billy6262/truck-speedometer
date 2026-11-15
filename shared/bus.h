/*
 * bus.h  —  Shared CAN protocol definitions for the whole gauge/speedometer system.
 * ----------------------------------------------------------------------------
 * Pure C header (no Arduino/ESP-IDF deps) so it can be included by both the
 * Arduino nodes and the ESP-IDF display project.
 *
 * Bus: Classic CAN 2.0A, 500 kbps, 11-bit IDs. Values are little-endian, scaled
 * integers packed into <=8-byte frames.
 * ----------------------------------------------------------------------------
 */
#ifndef GAUGE_BUS_H
#define GAUGE_BUS_H

#include <stdint.h>

/* ---- Bus configuration ---- */
#define CAN_BITRATE_BPS 500000u

/* ---- CAN message IDs (11-bit) ---- */
#define CAN_ID_SPEED 0x100u        /* NODE A: wheel + GPS speed          */
#define CAN_ID_TIME 0x101u         /* NODE A: GPS date/time/fix (RTC)    */
#define CAN_ID_ENGINE1 0x200u      /* Engine: rpm + coolant temp         */
#define CAN_ID_ENGINE2 0x201u      /* Engine: oil pressure + oil temp    */
#define CAN_ID_FUELAUX 0x300u      /* Fuel/Aux: fuel % + battery voltage */
#define CAN_ID_MOTOR_STATUS 0x400u /* NODE B: target/actual rpm + state  */
#define CAN_ID_CONFIG_CMD 0x500u   /* Display -> node: set parameter     */
#define CAN_ID_CONFIG_ACK 0x501u   /* Node -> display: ack               */

/* ---- Node IDs (for config addressing) ---- */
#define NODE_ID_NONE 0u
#define NODE_ID_A 1u /* sensor/GPS hub    */
#define NODE_ID_B 2u /* motor controller  */
#define NODE_ID_ENGINE 3u
#define NODE_ID_FUEL 4u
#define NODE_ID_DISPLAY 5u

/* ---- Parameter IDs (config) ---- */
/* NODE A */
#define PARAM_K_SENSOR 0x10u /* float Hz per mph, sent as milli-units int32 */
/* NODE B */
#define PARAM_K_CABLE 0x20u    /* float rpm per mph, milli-units int32        */
#define PARAM_POLE_PAIRS 0x21u /* int                                        */
#define PARAM_PID_P 0x22u      /* float, milli-units int32                    */
#define PARAM_PID_I 0x23u      /* float, milli-units int32                    */
#define PARAM_VLIM 0x24u       /* float volts, milli-units int32             */
/* Engine (sender curve: point index in high byte of value handled by node) */
#define PARAM_COOLANT_CAL 0x30u
#define PARAM_OILP_CAL 0x31u
#define PARAM_OILT_CAL 0x32u
#define PARAM_RPM_PPR 0x33u /* pulses per revolution (int)                 */

/* ---- Config ack status ---- */
#define CFG_OK 0u
#define CFG_BAD_PARAM 1u
#define CFG_BAD_VALUE 2u
#define CFG_NOT_ME 3u

/* ---- Scaling helpers ---- */
/* float <-> int32 milli-units for transporting reals over config frames */
#define FLOAT_TO_MILLI(f) ((int32_t)((f) * 1000.0f))
#define MILLI_TO_FLOAT(i) ((float)(i) / 1000.0f)

/* Speed: 0.1 mph units. Temp: 0.1 C units (signed). Pressure: kPa (uint16).
 * Voltage: millivolts (uint16). Fuel: 0..100 %. RPM: raw uint16. */

/* ---- Flag bits (per-frame status byte) ---- */
#define FLAG_VALID 0x01u       /* payload valid / in range        */
#define FLAG_GPS_FIX 0x02u     /* (speed frame) GPS fix valid      */
#define FLAG_SIGNAL_LOST 0x04u /* sensor input absent              */
#define FLAG_FAULT 0x08u       /* node-detected fault              */

/* ---- Motor state enum (0x400 byte) ---- */
#define MOTOR_INIT 0u
#define MOTOR_RUN 1u
#define MOTOR_FAILSAFE_ZERO 2u
#define MOTOR_FAULT 3u

/* ============================================================================
 * Packed frame layouts. Use memcpy to/from the 8-byte CAN payload.
 * ==========================================================================*/
#if defined(__GNUC__)
#define GB_PACKED __attribute__((packed))
#else
#define GB_PACKED
#endif

typedef struct GB_PACKED
{
    uint16_t wheel_mph_x10; /* 0.1 mph */
    uint16_t gps_mph_x10;   /* 0.1 mph */
    uint8_t flags;
    uint8_t seq;
} can_speed_t; /* ID 0x100, 6 bytes */

typedef struct GB_PACKED
{
    uint8_t year_2000; /* year - 2000 */
    uint8_t month;     /* 1..12 */
    uint8_t day;       /* 1..31 */
    uint8_t hour;      /* 0..23 UTC */
    uint8_t minute;    /* 0..59 */
    uint8_t second;    /* 0..59 */
    uint8_t sats;      /* satellite count */
    uint8_t flags;     /* FLAG_GPS_FIX etc */
} can_time_t;          /* ID 0x101, 8 bytes */

typedef struct GB_PACKED
{
    uint16_t rpm;
    int16_t coolant_c_x10; /* 0.1 C */
    uint8_t flags;
    uint8_t seq;
} can_engine1_t; /* ID 0x200, 6 bytes */

typedef struct GB_PACKED
{
    uint16_t oil_kpa;
    int16_t oil_c_x10; /* 0.1 C */
    uint8_t flags;
    uint8_t seq;
} can_engine2_t; /* ID 0x201, 6 bytes */

typedef struct GB_PACKED
{
    uint8_t fuel_pct; /* 0..100 */
    uint16_t batt_mv; /* millivolts */
    uint8_t flags;
    uint8_t seq;
} can_fuelaux_t; /* ID 0x300, 5 bytes */

typedef struct GB_PACKED
{
    uint16_t target_rpm;
    uint16_t actual_rpm;
    uint8_t state; /* MOTOR_* */
    uint8_t flags;
    uint8_t seq;
} can_motor_t; /* ID 0x400, 7 bytes */

typedef struct GB_PACKED
{
    uint8_t node_id;  /* target NODE_ID_* */
    uint8_t param_id; /* PARAM_* */
    int32_t value;    /* milli-units or raw int */
    uint8_t reserved;
    uint8_t seq;
} can_config_cmd_t; /* ID 0x500, 8 bytes */

typedef struct GB_PACKED
{
    uint8_t src_id; /* replying NODE_ID_* */
    uint8_t param_id;
    int32_t value;  /* echoed applied value */
    uint8_t status; /* CFG_* */
    uint8_t seq;
} can_config_ack_t; /* ID 0x501, 8 bytes */

#endif /* GAUGE_BUS_H */
