/*
 * FuelNode.ino  —  Fuel / aux node  (Arduino Nano ESP32 / ESP32-S3)   *** STUB ***
 * ----------------------------------------------------------------------------
 * Planned: fuel level and battery voltage on 0x140 (5 Hz). The protocol side is
 * complete; the two read functions below are stubs that report "not available",
 * so the speedometer lists the node but shows "--".
 *
 * bus.h and node_svc.h are exact copies of the files in /shared.
 *
 * WIRING (proposed)
 *   Fuel sender -> A0 (divider + pull-up), battery 12 V -> A1 (divider)
 *   CAN TX -> D10, CAN RX -> D9  (SN65HVD230, 3.3 V);  GND -> common ground
 * ----------------------------------------------------------------------------
 */

#include <math.h>
#include "bus.h"
#include "node_svc.h"

static const uint8_t FW_VERSION = 0; // stub

static const bus_channel_t CHANNELS[] = {
    {"Fuel", BUS_ID_FUELAUX, 0, BUS_TYPE_U8, 1, 0, BUS_UNIT_PERCENT, "%", 0, 100, BUS_STYLE_BAR, 200, 0},
    {"Battery", BUS_ID_FUELAUX, 1, BUS_TYPE_U16, 0.001f, 0, BUS_UNIT_VOLTAGE, "V", 10, 16, BUS_STYLE_NUMBER, 200, 1},
};

// TODO(fuel): parameters for the fuel sender curve and battery divider (0x40+)
static const node_cfg_t NODE = {
    BUS_NODE_FUEL, FW_VERSION, "FUEL",
    CHANNELS, sizeof CHANNELS / sizeof CHANNELS[0],
    NULL, 0, NULL, NULL};

static node_port_t port;
static node_svc_t svc;
static node_frame_t frame = NODE_FRAME(BUS_ID_FUELAUX, 200, 25);
static bool svcReady = false;

static float fuelPercent() { return NAN; } // TODO(fuel): read the sender, damp slosh
static float batteryMv() { return NAN; }   // TODO(fuel): read the divider

void setup()
{
    Serial.begin(115200);
    const bool canOk = node_port_begin(&port, digitalPinToGPIONumber(D10), digitalPinToGPIONumber(D9), "fuel");
    svcReady = node_svc_begin(&svc, &NODE, &port.hal);
    Serial.printf("FUEL node (stub), CAN %s, tables %s\n", canOk ? "ok" : "FAILED", svcReady ? "ok" : "BAD");
}

void loop()
{
    if (!svcReady)
        return;
    node_port_poll(&port, &svc);
    if (node_frame_due(&svc, &frame))
    {
        bus_fuelaux_t f = {};
        f.fuel_pct = bus_sat_u8(fuelPercent());
        f.batt_mv = bus_sat_u16(batteryMv());
        node_frame_send(&svc, &frame, &f, sizeof f, 0); // FLAG_VALID once something is measured
    }
}
