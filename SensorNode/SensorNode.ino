/*
 * SensorNode.ino  —  NODE A, wheel speed  (Arduino Nano ESP32 / ESP32-S3)
 * ----------------------------------------------------------------------------
 * Reads a conditioned 2007 Crown Victoria front ABS variable-reluctance (VR)
 * wheel-speed signal and broadcasts speed + raw frequency on CAN (0x110, 50 Hz).
 * Speaks protocol v2 (docs/protocol-can-v2.md): K_sensor over 0x500 / 0x581 and
 * the services on 0x600 / 0x681. GPS lives on the speedometer.
 *
 * bus.h, node_svc.h and pulse_meter.h are exact copies of the files in /shared (the
 * Arduino IDE only compiles headers in the sketch folder). Edit those, then copy them here.
 *
 * WIRING
 *   VR conditioner output (MAX9926, clean 3.3 V square) -> D2 (interrupt)
 *   CAN TX -> D10, CAN RX -> D9  (SN65HVD230 transceiver, 3.3 V)
 *   GND    -> common ground / differential CAN pair to the rest of the bus
 *
 * SPEED MATH
 *   speed_mph = freq_Hz / K_sensor      (K_sensor = Hz per mph, calibrated)
 *
 * SERIAL COMMANDS (115200 baud)
 *   help | f? | s? | k? | st?    show frequency, speed, K_sensor, status
 *   k <value>                    set and store K_sensor (Hz per mph)
 *   cal <mph>                    set and store K_sensor from the current frequency
 * ----------------------------------------------------------------------------
 */

#include <math.h>
#include <stdlib.h>
#include "bus.h"
#include "node_svc.h"
#include "pulse_meter.h"

// ---------------- Configuration ----------------
static const uint8_t FW_VERSION = 1;
static const uint8_t VR_PIN = D2;
static const uint8_t CAN_TX_PIN = D10;
static const uint8_t CAN_RX_PIN = D9;
static const uint32_t ZERO_TIMEOUT_US = 600000; // no edges -> stopped
static const float MAX_MPH = 200.0f;

// ---------------- Protocol tables ----------------
static int32_t kSensorMilli; // Hz per mph × 1000, owned by node_svc

static const bus_channel_t CHANNELS[] = {
    {"Wheel Speed", BUS_ID_WHEEL, 0, BUS_TYPE_U16, 0.1f, 0, BUS_UNIT_SPEED, "mph", 0, 160, BUS_STYLE_NUMBER, 20, 0},
    {"VR Freq", BUS_ID_WHEEL, 2, BUS_TYPE_U16, 0.1f, 0, BUS_UNIT_FREQ, "Hz", 0, 2000, BUS_STYLE_NUMBER, 20, 1},
    {"Wheel Signal", BUS_ID_WHEEL, 4, BUS_TYPE_BIT(1), -1, 1, BUS_UNIT_NONE, "", 0, 1, BUS_STYLE_SYMBOL, 20, 2},
};

static const node_param_t PARAMS[] = {
    NODE_PARAM(BUS_PARAM_K_SENSOR, 500, 50000, 5000, &kSensorMilli), // 5.0 = placeholder until calibrated
};

static const node_cfg_t NODE = {
    BUS_NODE_A, FW_VERSION, "NODE A",
    CHANNELS, sizeof CHANNELS / sizeof CHANNELS[0],
    PARAMS, sizeof PARAMS / sizeof PARAMS[0],
    NULL, NULL};

// ---------------- Runtime state ----------------
static node_port_t port;
static node_svc_t svc;
static node_frame_t wheelFrame = NODE_FRAME(BUS_ID_WHEEL, 20, 0);
static bool svcReady = false;

static pulse_meter_t vr;
static uint32_t lastSampleMs = 0;
static volatile uint32_t g_pulseCount = 0; // edges since boot
static volatile uint32_t g_lastEdgeUs = 0; // micros() of the last one

// ---------------- Wheel sensor ----------------
static void IRAM_ATTR onPulse()
{
    g_pulseCount = g_pulseCount + 1;
    g_lastEdgeUs = micros();
}

static void sampleWheel()
{
    if (millis() - lastSampleMs < PULSE_SAMPLE_MS)
        return;
    lastSampleMs = millis();

    noInterrupts();
    const uint32_t count = g_pulseCount;
    const uint32_t edge = g_lastEdgeUs;
    const uint32_t now = micros();
    interrupts();
    pulse_update(&vr, count, edge, now);
}

static float kSensor() { return kSensorMilli / 1000.0f; }

static float speedMph()
{
    const float mph = vr.hz_smooth / kSensor();
    return mph > MAX_MPH ? MAX_MPH : mph;
}

static void sendWheel()
{
    bus_wheel_t w = {};
    w.wheel_mph_x10 = bus_sat_u16(vr.valid ? speedMph() * 10.0f : NAN);
    w.vr_hz_x10 = bus_sat_u16(vr.valid ? vr.hz * 10.0f : NAN);
    const uint8_t flags = (vr.valid ? BUS_FLAG_VALID : 0u) | (vr.lost ? BUS_FLAG_SIGNAL_LOST : 0u);
    node_frame_send(&svc, &wheelFrame, &w, sizeof w, flags);
}

// ---------------- Serial console ----------------
static void setK(float k)
{
    if (!(k >= 0.5f && k <= 50.0f))
    {
        Serial.println("out of range: K_sensor must be 0.5 to 50 Hz/mph");
        return;
    }
    const float old = kSensor();
    const uint8_t r = node_svc_set_local(&svc, BUS_PARAM_K_SENSOR, (int32_t)lroundf(k * 1000.0f));
    Serial.printf("K_sensor %.3f -> %.3f Hz/mph, %s\n", old, kSensor(), r == BUS_CFG_OK ? "stored" : "NOT STORED");
}

static void handleCommand(const char *cmd)
{
    if (!strcmp(cmd, "help"))
        Serial.println("commands: help | f? | s? | k? | st? | k <Hz per mph> | cal <mph>");
    else if (!strcmp(cmd, "f?"))
        Serial.printf("freq=%.2f Hz%s\n", vr.hz, vr.lost ? " (no signal)" : "");
    else if (!strcmp(cmd, "s?"))
        Serial.printf("speed=%.2f mph\n", speedMph());
    else if (!strcmp(cmd, "k?"))
        Serial.printf("K_sensor=%.3f Hz/mph\n", kSensor());
    else if (!strcmp(cmd, "st?"))
        Serial.printf("node %u fw %u serial %08lX err 0x%04X\n", NODE.node_id, FW_VERSION,
                      (unsigned long)port.hal.serial, node_svc_err_code(&svc));
    else if (!strncmp(cmd, "k ", 2))
        setK((float)atof(cmd + 2));
    else if (!strncmp(cmd, "cal ", 4))
    {
        const float mph = (float)atof(cmd + 4);
        if (mph > 0.5f && !vr.lost)
            setK(vr.hz_smooth / mph);
        else
            Serial.println("cal failed: need a moving signal and mph > 0.5");
    }
    else
        Serial.println("?");
}

static void handleSerial()
{
    static char buf[48];
    static uint8_t len = 0;
    while (Serial.available())
    {
        const char c = (char)Serial.read();
        if (c != '\n' && c != '\r')
        {
            if (len < sizeof buf - 1)
                buf[len++] = c;
        }
        else if (len > 0)
        {
            buf[len] = '\0';
            len = 0;
            handleCommand(buf);
        }
    }
}

// ---------------- Arduino ----------------
void setup()
{
    Serial.begin(115200);

    const bool canOk = node_port_begin(&port, digitalPinToGPIONumber(CAN_TX_PIN),
                                       digitalPinToGPIONumber(CAN_RX_PIN), "nodea");
    svcReady = node_svc_begin(&svc, &NODE, &port.hal);

    pinMode(VR_PIN, INPUT);
    attachInterrupt(digitalPinToInterrupt(VR_PIN), onPulse, RISING);
    pulse_begin(&vr, ZERO_TIMEOUT_US, g_pulseCount, micros());

    Serial.printf("NODE A wheel speed, CAN %s, tables %s\n", canOk ? "ok" : "FAILED", svcReady ? "ok" : "BAD");
}

void loop()
{
    if (!svcReady) // a programming error in the tables: stay off the bus
        return;
    node_port_poll(&port, &svc);
    sampleWheel();
    if (node_frame_due(&svc, &wheelFrame))
        sendWheel();
    handleSerial();
}
