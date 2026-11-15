/*
 * can_bus.h — TWAI (CAN) receive task + config transmit for the display.
 */
#ifndef GAUGE_CAN_BUS_H
#define GAUGE_CAN_BUS_H

#include <stdint.h>

/* CAN transceiver GPIO — CONFIRM free pins from the Waveshare P4 BSP/wiki. */
#define DISPLAY_CAN_TX_GPIO 20 /* TODO: verify on the 40-pin header */
#define DISPLAY_CAN_RX_GPIO 21 /* TODO: verify on the 40-pin header */

/* Raw frame handed to the logger (verbatim CAN traffic). */
typedef struct
{
    uint64_t ts_us;
    uint32_t id;
    uint8_t dlc;
    uint8_t data[8];
} raw_frame_t;

void can_bus_start(void);

/* Broadcast a config command (0x500) from the Calibration UI. */
void can_send_config(uint8_t node_id, uint8_t param_id, int32_t value);

#endif /* GAUGE_CAN_BUS_H */
