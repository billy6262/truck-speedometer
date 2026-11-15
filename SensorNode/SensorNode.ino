/*
 * SensorNode.ino  —  NODE A  (Arduino Nano ESP32 / ESP32-S3)
 * ----------------------------------------------------------------------------
 * Reads a conditioned 2007 Crown Victoria front ABS variable-reluctance (VR)
 * wheel-speed signal + a GPS receiver, converts pulse frequency to vehicle speed
 * (MPH), and BROADCASTS speed (0x100) and GPS time (0x101) on the CAN bus. Accepts
 * config command 0x500 (param K_sensor) and replies 0x501.
 *
 * WIRING
 *   VR conditioner output (MAX9926/LM393, clean 3.3V square) -> D2 (interrupt)
 *   GPS TX -> D7 (UART1 RX)   ;   MCU TX -> D6 (UART1 TX -> GPS RX)
 *   CAN TX -> D10, CAN RX -> D9  (SN65HVD230 transceiver, 3.3V)
 *   GND    -> common ground / differential CAN pair to the rest of the bus
 *
 * SPEED MATH
 *   freq_Hz   = pulses / second   (measured over SAMPLE_MS window)
 *   speed_mph = freq_Hz / K_sensor      (K_sensor = Hz per MPH, calibrated)
 *
 * SERIAL COMMANDS (115200 baud)
 *   help        show commands
 *   f?          print raw frequency (Hz)
 *   s?          print current speed (mph)
 *   k?          print K_sensor
 *   k <value>   set K_sensor (Hz per mph)
 *   cal <mph>   calibrate: K_sensor = current_freq / <mph>
 *   save        persist K_sensor to flash (NVS)
 * ----------------------------------------------------------------------------
 */

#include <Preferences.h>
#include <math.h>
#include <TinyGPS++.h> // library "TinyGPSPlus" (Mikal Hart); header is TinyGPS++.h
#include "driver/twai.h"
#include "bus.h"

// ---------------- Configuration ----------------
static const uint8_t VR_PIN = D2;            // conditioned VR input
static const uint8_t GPS_RX_PIN = D7;        // GPS TX -> here (UART1 RX)
static const uint8_t GPS_TX_PIN = D6;        // -> GPS RX (UART1 TX)
static const uint8_t CAN_TX_PIN = D10;       // TWAI TX -> transceiver
static const uint8_t CAN_RX_PIN = D9;        // TWAI RX <- transceiver
static const uint32_t SAMPLE_MS = 100;       // frequency measurement window
static const uint32_t ZERO_TIMEOUT_MS = 600; // no edges -> speed 0
static const uint32_t SPEED_TX_MS = 20;      // 50 Hz broadcast of 0x100
static const uint32_t TIME_TX_MS = 1000;     // 1 Hz broadcast of 0x101
static const float SPEED_EMA_ALPHA = 0.30f;  // speed smoothing (0..1)
static const float MAX_MPH = 200.0f;

// ---------------- Runtime state ----------------
Preferences prefs;
TinyGPSPlus gps;

volatile uint32_t g_pulseCount = 0; // total edges since boot
volatile uint32_t g_lastEdgeUs = 0; // micros() of last edge

float K_sensor = 5.0f; // Hz per mph (placeholder until calibrated)
float freqHz = 0.0f;
float speedMph = 0.0f;
uint8_t speedSeq = 0;

uint32_t lastSampleMs = 0;
uint32_t lastSpeedTx = 0;
uint32_t lastTimeTx = 0;
uint32_t windowStartUs = 0;
uint32_t windowStartCnt = 0;

// ---------------- ISR ----------------
void IRAM_ATTR onPulse()
{
    g_pulseCount++;
    g_lastEdgeUs = micros();
}

// ---------------- NVS ----------------
void loadConfig()
{
    prefs.begin("sensor", true);
    K_sensor = prefs.getFloat("k", K_sensor);
    prefs.end();
}

void saveConfig()
{
    prefs.begin("sensor", false);
    prefs.putFloat("k", K_sensor);
    prefs.end();
    Serial.printf("saved K_sensor=%.4f\n", K_sensor);
}

// ---------------- Frequency sampling ----------------
void sampleFrequency()
{
    uint32_t now = millis();
    if (now - lastSampleMs < SAMPLE_MS)
        return;
    lastSampleMs = now;

    noInterrupts();
    uint32_t count = g_pulseCount;
    uint32_t lastEdge = g_lastEdgeUs;
    interrupts();

    uint32_t nowUs = micros();
    uint32_t dCount = count - windowStartCnt;
    uint32_t dtUs = nowUs - windowStartUs;
    windowStartCnt = count;
    windowStartUs = nowUs;

    float f = (dtUs > 0) ? ((float)dCount * 1000000.0f / (float)dtUs) : 0.0f;

    // Force zero if no edges seen recently (vehicle stopped)
    if ((uint32_t)(micros() - lastEdge) > ZERO_TIMEOUT_MS * 1000UL)
    {
        f = 0.0f;
    }
    freqHz = f;

    float instSpeed = (K_sensor > 0.0001f) ? (f / K_sensor) : 0.0f;
    speedMph += SPEED_EMA_ALPHA * (instSpeed - speedMph);
    if (speedMph < 0.05f)
        speedMph = 0.0f;
    if (speedMph > MAX_MPH)
        speedMph = MAX_MPH;
}

// ---------------- CAN ----------------
void canInit()
{
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
        (gpio_num_t)digitalPinToGPIONumber(CAN_TX_PIN),
        (gpio_num_t)digitalPinToGPIONumber(CAN_RX_PIN),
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

void broadcastSpeed()
{
    can_speed_t s;
    s.wheel_mph_x10 = (uint16_t)lroundf(constrain(speedMph, 0.0f, MAX_MPH) * 10.0f);
    float gmph = gps.speed.isValid() ? (float)gps.speed.mph() : 0.0f;
    s.gps_mph_x10 = (uint16_t)lroundf(constrain(gmph, 0.0f, MAX_MPH) * 10.0f);
    s.flags = FLAG_VALID;
    if (gps.location.isValid() && gps.speed.isValid())
        s.flags |= FLAG_GPS_FIX;
    if (freqHz <= 0.01f)
        s.flags |= FLAG_SIGNAL_LOST;
    s.seq = speedSeq++;
    canSend(CAN_ID_SPEED, &s, sizeof(s));
}

void broadcastTime()
{
    if (!gps.date.isValid() || !gps.time.isValid())
        return;
    can_time_t t;
    t.year_2000 = (uint8_t)(gps.date.year() - 2000);
    t.month = gps.date.month();
    t.day = gps.date.day();
    t.hour = gps.time.hour();
    t.minute = gps.time.minute();
    t.second = gps.time.second();
    t.sats = (uint8_t)gps.satellites.value();
    t.flags = gps.location.isValid() ? FLAG_GPS_FIX : 0;
    canSend(CAN_ID_TIME, &t, sizeof(t));
}

void sendAck(uint8_t param, int32_t value, uint8_t status)
{
    can_config_ack_t a = {};
    a.src_id = NODE_ID_A;
    a.param_id = param;
    a.value = value;
    a.status = status;
    canSend(CAN_ID_CONFIG_ACK, &a, sizeof(a));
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
        if (c.node_id != NODE_ID_A)
            continue;
        if (c.param_id == PARAM_K_SENSOR)
        {
            K_sensor = MILLI_TO_FLOAT(c.value);
            saveConfig();
            sendAck(PARAM_K_SENSOR, FLOAT_TO_MILLI(K_sensor), CFG_OK);
        }
        else
        {
            sendAck(c.param_id, 0, CFG_BAD_PARAM);
        }
    }
}

// ---------------- Serial console ----------------
void printHelp()
{
    Serial.println(F("commands: help | f? | s? | k? | k <val> | cal <mph> | save"));
}

void handleSerial()
{
    static char buf[48];
    static uint8_t idx = 0;

    while (Serial.available())
    {
        char c = (char)Serial.read();
        if (c == '\n' || c == '\r')
        {
            if (idx == 0)
                continue;
            buf[idx] = '\0';
            idx = 0;

            if (!strcmp(buf, "help"))
                printHelp();
            else if (!strcmp(buf, "f?"))
                Serial.printf("freq=%.2f Hz\n", freqHz);
            else if (!strcmp(buf, "s?"))
                Serial.printf("speed=%.2f mph\n", speedMph);
            else if (!strcmp(buf, "k?"))
                Serial.printf("K_sensor=%.4f Hz/mph\n", K_sensor);
            else if (!strcmp(buf, "save"))
                saveConfig();
            else if (!strncmp(buf, "k ", 2))
            {
                K_sensor = atof(buf + 2);
                Serial.printf("K_sensor=%.4f (unsaved)\n", K_sensor);
            }
            else if (!strncmp(buf, "cal ", 4))
            {
                float mph = atof(buf + 4);
                if (mph > 0.5f && freqHz > 0.5f)
                {
                    K_sensor = freqHz / mph;
                    Serial.printf("calibrated K_sensor=%.4f from %.1f Hz @ %.1f mph (run 'save')\n",
                                  K_sensor, freqHz, mph);
                }
                else
                {
                    Serial.println(F("cal failed: need moving signal and mph>0.5"));
                }
            }
            else
                Serial.println(F("?"));
        }
        else if (idx < sizeof(buf) - 1)
        {
            buf[idx++] = c;
        }
    }
}

// ---------------- Arduino ----------------
void setup()
{
    Serial.begin(115200);
    delay(200);

    pinMode(VR_PIN, INPUT);
    attachInterrupt(digitalPinToInterrupt(VR_PIN), onPulse, RISING);

    Serial1.begin(9600, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN); // GPS NMEA
    canInit();

    loadConfig();

    windowStartUs = micros();
    windowStartCnt = g_pulseCount;

    Serial.println(F("NODE A sensor/GPS hub ready (CAN 500k)"));
    printHelp();
}

void loop()
{
    sampleFrequency();

    while (Serial1.available())
        gps.encode(Serial1.read());

    uint32_t now = millis();
    if (now - lastSpeedTx >= SPEED_TX_MS)
    {
        lastSpeedTx = now;
        broadcastSpeed();
    }
    if (now - lastTimeTx >= TIME_TX_MS)
    {
        lastTimeTx = now;
        broadcastTime();
    }

    pollConfig();
    handleSerial();
}
