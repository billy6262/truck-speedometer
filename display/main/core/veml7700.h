/*
 * veml7700.h  —  VEML7700 ranges and lux conversion. Portable.
 * Absolute accuracy depends on the windshield and mounting anyway: the thresholds
 * are set in the truck from the live reading.
 */
#ifndef VEML7700_H
#define VEML7700_H

#include <stdint.h>

#define VEML_ADDR 0x10u
#define VEML_REG_CONF 0x00u
#define VEML_REG_ALS 0x04u
#define VEML_RANGES 4
#define VEML_START_RANGE 2

/* Most sensitive first. */
static const struct
{
    uint8_t gain_bits; /* 0 = x1, 1 = x2, 2 = x1/8, 3 = x1/4 */
    uint8_t it_bits;   /* 0 = 100 ms, 8 = 50, 12 = 25        */
    uint16_t it_ms;
    float gain;
} VEML_RANGE[VEML_RANGES] = {
    {1, 0, 100, 2.0f},
    {0, 0, 100, 1.0f},
    {2, 0, 100, 0.125f},
    {2, 12, 25, 0.125f},
};

static inline uint16_t veml_conf(int r) { return (uint16_t)(VEML_RANGE[r].gain_bits << 11 | VEML_RANGE[r].it_bits << 6); }

/* Two integration periods after a change. */
static inline uint32_t veml_settle_ms(int r) { return 2u * VEML_RANGE[r].it_ms + 10u; }

static inline float veml_lux(int r, uint16_t counts)
{
    /* 0.0042 lx per count at gain x2, 800 ms */
    const float lx = counts * 0.0042f * (2.0f / VEML_RANGE[r].gain) * (800.0f / VEML_RANGE[r].it_ms);
    /* Vishay's correction for the low gains, where the sensor is not linear */
    if (VEML_RANGE[r].gain < 1.0f && lx > 1000.0f)
        return (((6.0135e-13f * lx - 9.3924e-9f) * lx + 8.1488e-5f) * lx + 1.0023f) * lx;
    return lx;
}

/* Keep the count between 200 and 30000. */
static inline int veml_next_range(int r, uint16_t counts)
{
    if (counts > 30000u && r < VEML_RANGES - 1)
        return r + 1;
    if (counts < 200u && r > 0)
        return r - 1;
    return r;
}

#endif /* VEML7700_H */
