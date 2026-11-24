/*
 * EngineNode.ino  —  Engine sensor node  (Arduino Nano ESP32 / ESP32-S3)
 * ----------------------------------------------------------------------------
 * Reads coolant temp, oil pressure and oil temp senders plus a tach signal and
 * broadcasts them on CAN: 0x130 (rpm + coolant, 20 Hz), 0x131 (oil, 10 Hz).
 * Speaks protocol v2 (docs/protocol-can-v2.md). It is also the TEMPLATE for new
 * nodes: copy it, pick a free node ID, fill in the tables below. The speedometer
 * discovers the channels by itself.
 *
 * bus.h, node_svc.h and pulse_meter.h are exact copies of the files in /shared
 * (the Arduino IDE only compiles headers in the sketch folder).
 *
 * WIRING
 *   Coolant sender -> A0, oil pressure -> A1, oil temp -> A2
 *     (divider + pull-up + RC filter, clamped to 3V3)
 *   Tach -> D2 (conditioned square, interrupt)
 *   CAN TX -> D10, CAN RX -> D9  (SN65HVD230, 3.3 V);  GND -> common ground
 *
 * The default sender curves are PLACEHOLDERS: set the real ones from the
 * speedometer's Calibration page (parameters 0x34-0x36).
 *
 * SERIAL COMMANDS (115200 baud)
 *   help | s? | mv? | st?    show values, sender millivolts, status
 *   ppr <n>                  set and store tach pulses per revolution
 * ----------------------------------------------------------------------------
 */

#include <math.h>
#include <stdlib.h>
#include "bus.h"
#include "node_svc.h"
#include "pulse_meter.h"

// ---------------- Configuration ----------------
static const uint8_t FW_VERSION = 1;
static const uint8_t TACH_PIN = D2;
static const uint8_t CAN_TX_PIN = D10;
static const uint8_t CAN_RX_PIN = D9;
static const uint32_t RPM_TIMEOUT_US = 800000; // no pulses -> engine stopped
static const uint32_t TACH_GLITCH_US = 100;    // ignore edges closer than this (ringing)
static const uint32_t ADC_SAMPLE_MS = 10;
static const float ADC_EMA_ALPHA = 0.2f;
static const float RAIL_LOW_MV = 60.0f;    // at or below: sender shorted
static const float RAIL_HIGH_MV = 3050.0f; // at or above: sender open
static const uint32_t RAIL_MS = 300;       // for this long

// ---------------- Protocol tables ----------------
static const bus_channel_t CHANNELS[] = {
    {"RPM", BUS_ID_ENGINE1, 0, BUS_TYPE_U16, 1, 0, BUS_UNIT_RPM, "rpm", 0, 6000, BUS_STYLE_ARC_GAUGE, 50, 0},
    {"Coolant", BUS_ID_ENGINE1, 2, BUS_TYPE_I16, 0.1f, 0, BUS_UNIT_TEMP, "\xC2\xB0" "C", 40, 130, BUS_STYLE_ARC_GAUGE, 50, 1},
    {"Oil Press", BUS_ID_ENGINE2, 0, BUS_TYPE_U16, 1, 0, BUS_UNIT_PRESSURE, "kPa", 0, 700, BUS_STYLE_ARC_GAUGE, 100, 2},
    {"Oil Temp", BUS_ID_ENGINE2, 2, BUS_TYPE_I16, 0.1f, 0, BUS_UNIT_TEMP, "\xC2\xB0" "C", 40, 150, BUS_STYLE_ARC_GAUGE, 100, 3},
};

// Placeholder curves: mV -> 0.1 C / kPa
static const bus_curve_t COOLANT_DEFAULT = {{500, 2500}, {1200, -100}, 2, 0};
static const bus_curve_t OILP_DEFAULT = {{500, 2500}, {0, 700}, 2, 0};
static const bus_curve_t OILT_DEFAULT = {{500, 2500}, {1500, -100}, 2, 0};

// ---------------- Senders ----------------
typedef struct
{
    uint8_t pin;
    uint16_t errBit;
    int32_t trim;      // channel raw units, owned by node_svc
    bus_curve_t curve; // owned by node_svc
    float mv;          // filtered; NAN until the first good sample
    uint32_t goodMs;   // last sample away from the rails
    bool fault;
} sender_t;

static sender_t coolant = {A0, BUS_ERR_ENGINE_COOLANT, 0, {}, NAN, 0, false};
static sender_t oilP = {A1, BUS_ERR_ENGINE_OILP, 0, {}, NAN, 0, false};
static sender_t oilT = {A2, BUS_ERR_ENGINE_OILT, 0, {}, NAN, 0, false};
static sender_t *const SENDERS[] = {&coolant, &oilP, &oilT};

static int32_t tachPpr;

static const node_param_t PARAMS[] = {
    NODE_PARAM(BUS_PARAM_COOLANT_TRIM, -500, 500, 0, &coolant.trim),
    NODE_PARAM(BUS_PARAM_OILP_TRIM, -200, 200, 0, &oilP.trim),
    NODE_PARAM(BUS_PARAM_OILT_TRIM, -500, 500, 0, &oilT.trim),
    NODE_PARAM(BUS_PARAM_TACH_PPR, 1, 60, 2, &tachPpr), // 2 = placeholder, verify
    NODE_PARAM_CURVE(BUS_PARAM_COOLANT_CURVE, &coolant.curve, &COOLANT_DEFAULT),
    NODE_PARAM_CURVE(BUS_PARAM_OILP_CURVE, &oilP.curve, &OILP_DEFAULT),
    NODE_PARAM_CURVE(BUS_PARAM_OILT_CURVE, &oilT.curve, &OILT_DEFAULT),
};

static uint16_t statusBits()
{
    uint16_t e = 0;
    for (sender_t *s : SENDERS)
        if (s->fault)
            e |= s->errBit;
    return e;
}

static const node_cfg_t NODE = {
    BUS_NODE_ENGINE, FW_VERSION, "ENGINE",
    CHANNELS, sizeof CHANNELS / sizeof CHANNELS[0],
    PARAMS, sizeof PARAMS / sizeof PARAMS[0],
    statusBits, NULL};

// ---------------- Runtime state ----------------
static node_port_t port;
static node_svc_t svc;
static node_frame_t frame1 = NODE_FRAME(BUS_ID_ENGINE1, 50, 5);
static node_frame_t frame2 = NODE_FRAME(BUS_ID_ENGINE2, 100, 15);
static bool svcReady = false;

static pulse_meter_t tach;
static uint32_t lastTachMs = 0, lastAdcMs = 0;
static volatile uint32_t g_tachCount = 0;
static volatile uint32_t g_lastTachUs = 0;

// ---------------- Tach ----------------
static void IRAM_ATTR onTach()
{
    const uint32_t now = micros();
    if (now - g_lastTachUs < TACH_GLITCH_US)
        return;
    g_lastTachUs = now;
    g_tachCount = g_tachCount + 1;
}

static void sampleTach()
{
    if (millis() - lastTachMs < PULSE_SAMPLE_MS)
        return;
    lastTachMs = millis();

    noInterrupts();
    const uint32_t count = g_tachCount;
    const uint32_t edge = g_lastTachUs;
    const uint32_t now = micros();
    interrupts();
    pulse_update(&tach, count, edge, now);
}

static float rpm() // NAN until known
{
    return tach.valid ? tach.hz_smooth * 60.0f / (float)tachPpr : NAN;
}

// ---------------- Sender readings ----------------
static void sampleSender(sender_t *s, uint32_t now)
{
    const float mv = (float)analogReadMilliVolts(s->pin);
    if (mv > RAIL_LOW_MV && mv < RAIL_HIGH_MV)
    {
        if (s->fault || isnan(s->mv))
            s->mv = mv; // start fresh, don't blend with an old reading
        else
            s->mv += ADC_EMA_ALPHA * (mv - s->mv);
        s->goodMs = now;
        s->fault = false;
    }
    else if (now - s->goodMs >= RAIL_MS)
    {
        s->fault = true; // until then the last good value stands
        s->mv = NAN;
    }
}

static void sampleSenders()
{
    const uint32_t now = millis();
    if (now - lastAdcMs < ADC_SAMPLE_MS)
        return;
    lastAdcMs = now;
    for (sender_t *s : SENDERS)
        sampleSender(s, now);
}

// Channel raw units; NAN when not available.
static float senderRaw(const sender_t *s)
{
    return bus_curve_eval(&s->curve, s->mv) + (float)s->trim;
}

// ---------------- Data frames ----------------
static void sendFrames()
{
    if (node_frame_due(&svc, &frame1))
    {
        bus_engine1_t e = {};
        e.rpm = bus_sat_u16(rpm());
        e.coolant_c_x10 = bus_sat_i16(senderRaw(&coolant));
        const bool measured = tach.valid || coolant.fault || !isnan(coolant.mv);
        const uint8_t flags = (measured ? BUS_FLAG_VALID : 0u) |
                              (tach.lost ? BUS_FLAG_SIGNAL_LOST : 0u) |
                              (coolant.fault ? BUS_FLAG_FAULT : 0u);
        node_frame_send(&svc, &frame1, &e, sizeof e, flags);
    }
    if (node_frame_due(&svc, &frame2))
    {
        bus_engine2_t e = {};
        e.oil_kpa = bus_sat_u16(senderRaw(&oilP));
        e.oil_c_x10 = bus_sat_i16(senderRaw(&oilT));
        const bool measured = oilP.fault || oilT.fault || !isnan(oilP.mv) || !isnan(oilT.mv);
        const uint8_t flags = (measured ? BUS_FLAG_VALID : 0u) |
                              (oilP.fault || oilT.fault ? BUS_FLAG_FAULT : 0u);
        node_frame_send(&svc, &frame2, &e, sizeof e, flags);
    }
}

// ---------------- Serial console ----------------
static void handleCommand(const char *cmd)
{
    if (!strcmp(cmd, "help"))
        Serial.println("commands: help | s? | mv? | st? | ppr <n>");
    else if (!strcmp(cmd, "s?"))
        Serial.printf("rpm=%.0f coolant=%.1fC oilP=%.0fkPa oilT=%.1fC\n", rpm(), senderRaw(&coolant) / 10.0f,
                      senderRaw(&oilP), senderRaw(&oilT) / 10.0f);
    else if (!strcmp(cmd, "mv?"))
        Serial.printf("coolant=%.0f oilP=%.0f oilT=%.0f mV, tach=%.1f Hz\n", coolant.mv, oilP.mv, oilT.mv, tach.hz);
    else if (!strcmp(cmd, "st?"))
        Serial.printf("node %u fw %u serial %08lX err 0x%04X\n", NODE.node_id, FW_VERSION,
                      (unsigned long)port.hal.serial, node_svc_err_code(&svc));
    else if (!strncmp(cmd, "ppr ", 4))
    {
        const uint8_t r = node_svc_set_local(&svc, BUS_PARAM_TACH_PPR, atol(cmd + 4));
        Serial.printf("ppr=%ld, %s\n", (long)tachPpr,
                      r == BUS_CFG_OK ? "stored" : r == BUS_CFG_BAD_VALUE ? "out of range (1 to 60)" : "NOT STORED");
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
    analogReadResolution(12);

    const bool canOk = node_port_begin(&port, digitalPinToGPIONumber(CAN_TX_PIN),
                                       digitalPinToGPIONumber(CAN_RX_PIN), "engine");
    svcReady = node_svc_begin(&svc, &NODE, &port.hal);

    for (sender_t *s : SENDERS)
        s->goodMs = millis();
    pinMode(TACH_PIN, INPUT);
    attachInterrupt(digitalPinToInterrupt(TACH_PIN), onTach, RISING);
    pulse_begin(&tach, RPM_TIMEOUT_US, g_tachCount, micros());

    Serial.printf("ENGINE node, CAN %s, tables %s\n", canOk ? "ok" : "FAILED", svcReady ? "ok" : "BAD");
}

void loop()
{
    if (!svcReady) // a programming error in the tables: stay off the bus
        return;
    node_port_poll(&port, &svc);
    sampleTach();
    sampleSenders();
    sendFrames();
    handleSerial();
}
