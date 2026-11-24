/*
 * pulse_meter.h  —  pulse count → frequency (wheel sensor, tach). No hardware access.
 * ----------------------------------------------------------------------------
 * Frequency comes from the time between the last edges of two samples, not from
 * counting edges in a fixed window: at 10 Hz per mph a 100 ms count would only
 * resolve 1 mph.
 * ----------------------------------------------------------------------------
 */
#ifndef PULSE_METER_H
#define PULSE_METER_H

#include <stdbool.h>
#include <stdint.h>

#define PULSE_SAMPLE_MS 100u       /* call pulse_update this often        */
#define PULSE_EMA_ALPHA 0.30f      /* smoothing per sample             */

typedef struct
{
    uint32_t timeout_us; /* no edge for this long = stopped */
    uint32_t start_us;
    uint32_t count; /* edge count ... */
    uint32_t edge;  /* ... and time of the reference edge */
    bool has_ref;   /* an edge was seen within the timeout */
    bool valid;     /* something has been measured since boot (stopped counts) */
    bool lost;      /* no signal */
    float hz;       /* this sample */
    float hz_smooth;
} pulse_meter_t;

static inline void pulse_begin(pulse_meter_t *v, uint32_t timeout_us, uint32_t count, uint32_t now_us)
{
    v->timeout_us = timeout_us;
    v->start_us = now_us;
    v->count = count;
    v->edge = now_us;
    v->has_ref = false;
    v->valid = false;
    v->lost = true;
    v->hz = 0.0f;
    v->hz_smooth = 0.0f;
}

/* count = edges since boot, edge_us = time of the last one, now_us = time both
 * were read. All may wrap. */
static inline void pulse_update(pulse_meter_t *v, uint32_t count, uint32_t edge_us, uint32_t now_us)
{
    const uint32_t n = count - v->count;
    if (n > 0)
    {
        const uint32_t dt = edge_us - v->edge;
        if (v->has_ref && dt > 0)
        {
            v->hz = (float)n * 1.0e6f / (float)dt;
            v->lost = false;
            v->valid = true;
        }
        /* Without a reference this edge becomes it: speed needs a second one. */
        v->has_ref = true;
        v->count = count;
        v->edge = edge_us;
    }
    else if (v->has_ref)
    {
        const uint32_t since = now_us - v->edge;
        if (since > v->timeout_us)
        {
            /* Latched until new edges arrive, so micros() wrapping while
             * stopped can't bring the old signal back. */
            v->has_ref = false;
            v->lost = true;
            v->valid = true;
        }
        else if (since > 0 && v->hz * (float)since > 1.0e6f)
            v->hz = 1.0e6f / (float)since; /* slowing: can't be faster than this */
    }
    else if (!v->valid && now_us - v->start_us > v->timeout_us)
        v->valid = true; /* nothing since boot: stopped */

    if (v->lost)
    {
        v->hz = 0.0f;
        v->hz_smooth = 0.0f; /* stop at once, no smoothing tail */
    }
    else
        v->hz_smooth += PULSE_EMA_ALPHA * (v->hz - v->hz_smooth);
}

#endif /* PULSE_METER_H */
