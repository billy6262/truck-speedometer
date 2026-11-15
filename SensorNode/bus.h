/*
 * bus.h  —  COPY of /shared/bus.h for Arduino IDE (which only compiles headers
 * inside the sketch folder). KEEP IN SYNC with /shared/bus.h (the canonical source).
 * ----------------------------------------------------------------------------
 * Shared CAN protocol definitions. Classic CAN 2.0A, 500 kbps, 11-bit IDs.
 * Values little-endian, scaled integers packed into <=8-byte frames.
 */
#ifndef GAUGE_BUS_H
#define GAUGE_BUS_H

#include <stdint.h>

/* ---- Bus configuration ---- */
#define CAN_BITRATE_BPS 500000u

/* ---- CAN message IDs (11-bit) ---- */
#define CAN_ID_SPEED 0x100u
#define CAN_ID_TIME 0x101u
#define CAN_ID_ENGINE1 0x200u
#define CAN_ID_ENGINE2 0x201u
#define CAN_ID_FUELAUX 0x300u
#define CAN_ID_MOTOR_STATUS 0x400u
#define CAN_ID_CONFIG_CMD 0x500u
#define CAN_ID_CONFIG_ACK 0x501u

/* ---- Node IDs ---- */
#define NODE_ID_NONE 0u
#define NODE_ID_A 1u
#define NODE_ID_B 2u
#define NODE_ID_ENGINE 3u
#define NODE_ID_FUEL 4u
#define NODE_ID_DISPLAY 5u

/* ---- Parameter IDs ---- */
#define PARAM_K_SENSOR 0x10u
#define PARAM_K_CABLE 0x20u
#define PARAM_POLE_PAIRS 0x21u
#define PARAM_PID_P 0x22u
#define PARAM_PID_I 0x23u
#define PARAM_VLIM 0x24u
#define PARAM_COOLANT_CAL 0x30u
#define PARAM_OILP_CAL 0x31u
#define PARAM_OILT_CAL 0x32u
#define PARAM_RPM_PPR 0x33u

/* ---- Config ack status ---- */
#define CFG_OK 0u
#define CFG_BAD_PARAM 1u
#define CFG_BAD_VALUE 2u
#define CFG_NOT_ME 3u

/* ---- Scaling helpers ---- */
#define FLOAT_TO_MILLI(f) ((int32_t)((f) * 1000.0f))
#define MILLI_TO_FLOAT(i) ((float)(i) / 1000.0f)

/* ---- Flag bits ---- */
#define FLAG_VALID 0x01u
#define FLAG_GPS_FIX 0x02u
#define FLAG_SIGNAL_LOST 0x04u
#define FLAG_FAULT 0x08u

/* ---- Motor state enum ---- */
#define MOTOR_INIT 0u
#define MOTOR_RUN 1u
#define MOTOR_FAILSAFE_ZERO 2u
#define MOTOR_FAULT 3u

#if defined(__GNUC__)
#define GB_PACKED __attribute__((packed))
#else
#define GB_PACKED
#endif

typedef struct GB_PACKED
{
    uint16_t wheel_mph_x10;
    uint16_t gps_mph_x10;
    uint8_t flags;
    uint8_t seq;
} can_speed_t;

typedef struct GB_PACKED
{
    uint8_t year_2000;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t sats;
    uint8_t flags;
} can_time_t;

typedef struct GB_PACKED
{
    uint16_t rpm;
    int16_t coolant_c_x10;
    uint8_t flags;
    uint8_t seq;
} can_engine1_t;

typedef struct GB_PACKED
{
    uint16_t oil_kpa;
    int16_t oil_c_x10;
    uint8_t flags;
    uint8_t seq;
} can_engine2_t;

typedef struct GB_PACKED
{
    uint8_t fuel_pct;
    uint16_t batt_mv;
    uint8_t flags;
    uint8_t seq;
} can_fuelaux_t;

typedef struct GB_PACKED
{
    uint16_t target_rpm;
    uint16_t actual_rpm;
    uint8_t state;
    uint8_t flags;
    uint8_t seq;
} can_motor_t;

typedef struct GB_PACKED
{
    uint8_t node_id;
    uint8_t param_id;
    int32_t value;
    uint8_t reserved;
    uint8_t seq;
} can_config_cmd_t;

typedef struct GB_PACKED
{
    uint8_t src_id;
    uint8_t param_id;
    int32_t value;
    uint8_t status;
    uint8_t seq;
} can_config_ack_t;

#endif /* GAUGE_BUS_H */
