/*
 * EngineNode.ino  —  Engine Sensor Node  (Arduino Nano ESP32 / ESP32-S3)
 * ----------------------------------------------------------------------------
 * Reference TEMPLATE for a CAN sensor node. Reads analog engine senders
 * (coolant temp, oil pressure, oil temp) and a tach signal (engine RPM), then
 * BROADCASTS them on the CAN bus:
 *     0x200 (ENGINE1): rpm + coolant temp        @ 20 Hz
 *     0x201 (ENGINE2): oil pressure + oil temp   @ 10 Hz
 * Accepts config 0x500 (sender trims + RPM pulses/rev), persists to NVS,
 * replies 0x501. Copy this file to make new sensor nodes: change CAN IDs,
 * NODE_ID, channels, and calibration.
 *
 * WIRING (Arduino Nano ESP32)
 *   Coolant sender  -> A0   (divider + pull-up + RC filter; clamp to 3V3)
 *   Oil pressure    -> A1   (divider + RC)
 *   Oil temp        -> A2   (divider + RC)
 *   Tach input      -> D2   (conditioned square via opto/clamp; interrupt)
 *   CAN TX -> D10, CAN RX -> D9   (SN65HVD230 transceiver, 3.3V)
 *   GND -> common ground / differential CAN pair.
 *
 * NOTE: the sender->engineering-unit maps below are PLACEHOLDER linear fits.
 * Replace with the real (non-linear) curves for your specific senders, or add
 * an on-board ADS1115 (local I2C) for better analog. Config trims add an offset
 * in each channel's native units.
 *
 * SERIAL COMMANDS (115200 baud): help | s? | ppr <n> | save
 * ----------------------------------------------------------------------------
 */

#include <Preferences.h>
#include <math.h>
#include "driver/twai.h"
#include "bus.h"

// ---------------- Pin map ----------------
static const uint8_t PIN_COOLANT = A0;
static const uint8_t PIN_OILP = A1;
static const uint8_t PIN_OILT = A2;
static const uint8_t PIN_TACH = D2;
static const uint8_t PIN_CAN_TX = D10;
static const uint8_t PIN_CAN_RX = D9;

// ---------------- Timing ----------------
static const uint32_t ENG1_TX_MS = 50;  // 20 Hz (rpm + coolant)
static const uint32_t ENG2_TX_MS = 100; // 10 Hz (oil P + oil T)
static const uint32_t RPM_SAMPLE_MS = 100;
static const uint32_t RPM_ZERO_MS = 800; // no pulses -> 0 rpm

// ---------------- Persisted config ----------------
Preferences prefs;
uint16_t rpmPPR = 2;       // tach pulses per engine revolution (VERIFY)
int16_t coolantTrim10 = 0; // 0.1 C offset
int16_t oilTrimKpa = 0;    // kPa offset
int16_t oilTempTrim10 = 0; // 0.1 C offset

// ---------------- Runtime ----------------
volatile uint32_t g_tachCount = 0;
volatile uint32_t g_lastTachUs = 0;

float rpm = 0.0f;
int16_t coolantC10 = 0;
uint16_t oilKpa = 0;
int16_t oilTC10 = 0;

uint8_t seq1 = 0, seq2 = 0;
uint32_t lastEng1Tx = 0, lastEng2Tx = 0, lastRpmSample = 0;
uint32_t rpmWinStartUs = 0, rpmWinStartCnt = 0;

// ---------------- ISR ----------------
void IRAM_ATTR onTach()
{
    g_tachCount++;
    g_lastTachUs = micros();
}

// ---------------- NVS ----------------
void loadConfig()
{
    prefs.begin("engine", true);
    rpmPPR = prefs.getUShort("ppr", rpmPPR);
    coolantTrim10 = prefs.getShort("ct", coolantTrim10);
    oilTrimKpa = prefs.getShort("op", oilTrimKpa);
    oilTempTrim10 = prefs.getShort("ot", oilTempTrim10);
    prefs.end();
}

void saveConfig()
{
    prefs.begin("engine", false);
    prefs.putUShort("ppr", rpmPPR);
    prefs.putShort("ct", coolantTrim10);
    prefs.putShort("op", oilTrimKpa);
    prefs.putShort("ot", oilTempTrim10);
    prefs.end();
    Serial.println(F("config saved"));
}

// ---------------- Sender maps (PLACEHOLDER linear fits) ----------------
// Replace these with real curves for your senders.
static float mapLin(float x, float x0, float x1, float y0, float y1)
{
    if (x1 == x0)
        return y0;
    return y0 + (y1 - y0) * (x - x0) / (x1 - x0);
}

void readSenders()
{
    // ESP32-S3 ADC in millivolts (0..~3100 usable). Divider/sender specific.
    float mvC = analogReadMilliVolts(PIN_COOLANT);
    float mvP = analogReadMilliVolts(PIN_OILP);
    float mvT = analogReadMilliVolts(PIN_OILT);

    // Placeholder: 0.5..2.5 V -> engineering range. TODO real curves.
    float coolant = mapLin(mvC, 500, 2500, 120.0f, -10.0f); // C (higher V = cooler, example)
    float oilp = mapLin(mvP, 500, 2500, 0.0f, 700.0f);      // kPa
    float oilt = mapLin(mvT, 500, 2500, 150.0f, -10.0f);    // C

    coolantC10 = (int16_t)lroundf(coolant * 10.0f) + coolantTrim10;
    oilKpa = (uint16_t)constrain(lroundf(oilp) + oilTrimKpa, 0L, 65535L);
    oilTC10 = (int16_t)lroundf(oilt * 10.0f) + oilTempTrim10;
}

// ---------------- RPM ----------------
void sampleRpm()
{
    uint32_t now = millis();
    if (now - lastRpmSample < RPM_SAMPLE_MS)
        return;
    lastRpmSample = now;

    noInterrupts();
    uint32_t cnt = g_tachCount;
    uint32_t last = g_lastTachUs;
    interrupts();

    uint32_t nowUs = micros();
    uint32_t dC = cnt - rpmWinStartCnt;
    uint32_t dt = nowUs - rpmWinStartUs;
    rpmWinStartCnt = cnt;
    rpmWinStartUs = nowUs;

    float freq = (dt > 0) ? ((float)dC * 1000000.0f / (float)dt) : 0.0f;
    if ((uint32_t)(micros() - last) > RPM_ZERO_MS * 1000UL)
        freq = 0.0f;

    float r = (rpmPPR > 0) ? (freq * 60.0f / (float)rpmPPR) : 0.0f;
    rpm += 0.4f * (r - rpm); // light smoothing
    if (rpm < 5.0f)
        rpm = 0.0f;
}

// ---------------- CAN ----------------
void canInit()
{
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
        (gpio_num_t)digitalPinToGPIONumber(PIN_CAN_TX),
        (gpio_num_t)digitalPinToGPIONumber(PIN_CAN_RX),
        TWAI_MODE_NORMAL);
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    twai_driver_install(&g, &t, &f);
    twai_start();
}

static void canSend(uint32_t id, const void *data, uint8_t len)
{
    twai_message_t m = {};
    m.identifier = id;
    m.data_length_code = len;
    memcpy(m.data, data, len);
    twai_transmit(&m, pdMS_TO_TICKS(5));
}

void broadcastEngine1()
{
    can_engine1_t e;
    e.rpm = (uint16_t)constrain((long)lroundf(rpm), 0L, 65535L);
    e.coolant_c_x10 = coolantC10;
    e.flags = FLAG_VALID;
    e.seq = seq1++;
    canSend(CAN_ID_ENGINE1, &e, sizeof(e));
}

void broadcastEngine2()
{
    can_engine2_t e;
    e.oil_kpa = oilKpa;
    e.oil_c_x10 = oilTC10;
    e.flags = FLAG_VALID;
    e.seq = seq2++;
    canSend(CAN_ID_ENGINE2, &e, sizeof(e));
}

void sendAck(uint8_t param, int32_t value, uint8_t status)
{
    can_config_ack_t a = {};
    a.src_id = NODE_ID_ENGINE;
    a.param_id = param;
    a.value = value;
    a.status = status;
    canSend(CAN_ID_CONFIG_ACK, &a, sizeof(a));
}

void applyConfig(const can_config_cmd_t &c)
{
    switch (c.param_id)
    {
    case PARAM_RPM_PPR:
        rpmPPR = (uint16_t)c.value;
        saveConfig();
        sendAck(PARAM_RPM_PPR, rpmPPR, CFG_OK);
        break;
    case PARAM_COOLANT_CAL:
        coolantTrim10 = (int16_t)c.value;
        saveConfig();
        sendAck(PARAM_COOLANT_CAL, coolantTrim10, CFG_OK);
        break;
    case PARAM_OILP_CAL:
        oilTrimKpa = (int16_t)c.value;
        saveConfig();
        sendAck(PARAM_OILP_CAL, oilTrimKpa, CFG_OK);
        break;
    case PARAM_OILT_CAL:
        oilTempTrim10 = (int16_t)c.value;
        saveConfig();
        sendAck(PARAM_OILT_CAL, oilTempTrim10, CFG_OK);
        break;
    default:
        sendAck(c.param_id, 0, CFG_BAD_PARAM);
        break;
    }
}

void pollConfig()
{
    twai_message_t rx;
    while (twai_receive(&rx, 0) == ESP_OK)
    {
        if (rx.identifier != CAN_ID_CONFIG_CMD)
            continue;
        can_config_cmd_t c;
        memcpy(&c, rx.data, sizeof(c));
        if (c.node_id == NODE_ID_ENGINE)
            applyConfig(c);
    }
}

// ---------------- Serial ----------------
void handleSerial()
{
    static char buf[48];
    static uint8_t idx = 0;
    while (Serial.available())
    {
        char ch = (char)Serial.read();
        if (ch == '\n' || ch == '\r')
        {
            if (idx == 0)
                continue;
            buf[idx] = '\0';
            idx = 0;
            if (!strcmp(buf, "help"))
                Serial.println(F("cmds: help | s? | ppr <n> | save"));
            else if (!strcmp(buf, "s?"))
                Serial.printf("rpm=%.0f coolant=%.1fC oilP=%ukPa oilT=%.1fC ppr=%u\n",
                              rpm, coolantC10 / 10.0f, oilKpa, oilTC10 / 10.0f, rpmPPR);
            else if (!strcmp(buf, "save"))
                saveConfig();
            else if (!strncmp(buf, "ppr ", 4))
            {
                rpmPPR = (uint16_t)atoi(buf + 4);
                Serial.printf("ppr=%u\n", rpmPPR);
            }
            else
                Serial.println(F("?"));
        }
        else if (idx < sizeof(buf) - 1)
        {
            buf[idx++] = ch;
        }
    }
}

// ---------------- Arduino ----------------
void setup()
{
    Serial.begin(115200);
    delay(200);

    pinMode(PIN_TACH, INPUT);
    attachInterrupt(digitalPinToInterrupt(PIN_TACH), onTach, RISING);
    analogReadResolution(12);

    canInit();
    loadConfig();

    rpmWinStartUs = micros();
    rpmWinStartCnt = g_tachCount;

    Serial.println(F("Engine sensor node ready (CAN 500k)"));
}

void loop()
{
    readSenders();
    sampleRpm();
    pollConfig();

    uint32_t now = millis();
    if (now - lastEng1Tx >= ENG1_TX_MS)
    {
        lastEng1Tx = now;
        broadcastEngine1();
    }
    if (now - lastEng2Tx >= ENG2_TX_MS)
    {
        lastEng2Tx = now;
        broadcastEngine2();
    }

    handleSerial();
}
