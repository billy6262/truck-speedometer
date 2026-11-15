/*
 * MotorNode.ino  —  NODE B  (DORHEA ESP32-WROOM-32, 38-pin)
 * ----------------------------------------------------------------------------
 * Receives vehicle speed over CAN (frame 0x100 from NODE A), converts it to a
 * target motor RPM, and drives a 3-phase SENSORED BLDC motor in closed-loop
 * VELOCITY control using SimpleFOC + an L6234 driver + the motor's own Hall
 * sensors. Broadcasts status (0x400) and accepts config (0x500) with ack (0x501).
 *
 * REQUIRES: "Simple FOC" library (Library Manager).
 *
 * WIRING (ESP32 GPIO)
 *   L6234 IN1 <- 25      L6234 IN2 <- 26      L6234 IN3 <- 27
 *   L6234 EN  <- 33
 *   Hall A -> 18   Hall B -> 19   Hall C -> 23   (each 10k pull-up to 3V3)
 *   CAN TX -> 4    CAN RX -> 5    (SN65HVD230 transceiver, 3.3V)
 *   GND common with the CAN bus and 12V supply return.
 *   Power the motor's Hall Vcc from 3.3V so its outputs are 3.3V-safe.
 *
 * SPEED -> RPM
 *   motor_RPM    = speed_mph * K_cable        (K_cable = motor RPM per mph)
 *   target_rad_s = motor_RPM * 2*PI / 60
 *
 * FAILSAFE: if no valid 0x100 frame within FAILSAFE_MS, target ramps to 0.
 *
 * SERIAL COMMANDS (115200 baud)
 *   help          show commands
 *   s?            print rx speed / target / measured rpm
 *   kc?           print K_cable
 *   kc <val>      set K_cable (motor RPM per mph)
 *   pp?           print pole pairs
 *   pp <n>        set pole pairs (requires reboot to re-init sensor)
 *   man <0|1>     manual mode off/on (ignore CAN speed, use commanded rpm)
 *   rpm <val>     manual target rpm (only in manual mode)
 *   vlim <val>    set voltage limit (V)
 *   pid <P> <I>   set velocity PID P and I terms
 *   save          persist config to flash (NVS)
 * ----------------------------------------------------------------------------
 */

#include <SimpleFOC.h>
#include <Preferences.h>
#include <math.h>
#include "driver/twai.h"
#include "bus.h"

// ---------------- Pin map ----------------
static const uint8_t PIN_PWM_A = 25;
static const uint8_t PIN_PWM_B = 26;
static const uint8_t PIN_PWM_C = 27;
static const uint8_t PIN_EN = 33;
static const uint8_t PIN_HALL_A = 18;
static const uint8_t PIN_HALL_B = 19;
static const uint8_t PIN_HALL_C = 23;
static const uint8_t PIN_CAN_TX = 4;
static const uint8_t PIN_CAN_RX = 5;

// ---------------- Config ----------------
static const uint32_t FAILSAFE_MS = 500; // stale speed -> stop
static const uint32_t STATUS_TX_MS = 50; // 20 Hz broadcast of 0x400
static const float SUPPLY_V = 12.0f;
static const float SLEW_RPM_S = 4000.0f; // max target change rate (rpm per second)
static const float TWO_PI_60 = (2.0f * PI / 60.0f);

// ---------------- Persisted params ----------------
uint8_t polePairs = 7;   // VERIFY for this motor!
float K_cable = 30.0f;   // motor RPM per mph (calibrate)
float voltageLim = 6.0f; // SimpleFOC voltage limit
float pidP = 0.20f;
float pidI = 2.00f;

// ---------------- SimpleFOC objects ----------------
BLDCMotor motor = BLDCMotor(7); // pole pairs overridden in setup()
BLDCDriver3PWM driver = BLDCDriver3PWM(PIN_PWM_A, PIN_PWM_B, PIN_PWM_C, PIN_EN);
HallSensor sensor = HallSensor(PIN_HALL_A, PIN_HALL_B, PIN_HALL_C, 7);

void doA() { sensor.handleA(); }
void doB() { sensor.handleB(); }
void doC() { sensor.handleC(); }

// ---------------- CAN RX state ----------------
uint16_t rxSpeedDeci = 0; // 0.1 mph units (from 0x100)
uint32_t lastRxMs = 0;
bool everRx = false;
uint8_t motorState = MOTOR_INIT;
uint8_t statusSeq = 0;
uint32_t lastStatusTx = 0;

// ---------------- Control state ----------------
Preferences prefs;
bool manualMode = false;
float manualRpm = 0.0f;
float targetRpm = 0.0f; // slewed target
uint32_t lastLoopUs = 0;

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

void sendAck(uint8_t param, int32_t value, uint8_t status)
{
    can_config_ack_t a = {};
    a.src_id = NODE_ID_B;
    a.param_id = param;
    a.value = value;
    a.status = status;
    canSend(CAN_ID_CONFIG_ACK, &a, sizeof(a));
}

void applyConfig(const can_config_cmd_t &c)
{
    switch (c.param_id)
    {
    case PARAM_K_CABLE:
        K_cable = MILLI_TO_FLOAT(c.value);
        saveConfig();
        sendAck(PARAM_K_CABLE, FLOAT_TO_MILLI(K_cable), CFG_OK);
        break;
    case PARAM_POLE_PAIRS:
        polePairs = (uint8_t)c.value;
        saveConfig(); // reboot to re-init sensor
        sendAck(PARAM_POLE_PAIRS, polePairs, CFG_OK);
        break;
    case PARAM_PID_P:
        pidP = MILLI_TO_FLOAT(c.value);
        motor.PID_velocity.P = pidP;
        saveConfig();
        sendAck(PARAM_PID_P, FLOAT_TO_MILLI(pidP), CFG_OK);
        break;
    case PARAM_PID_I:
        pidI = MILLI_TO_FLOAT(c.value);
        motor.PID_velocity.I = pidI;
        saveConfig();
        sendAck(PARAM_PID_I, FLOAT_TO_MILLI(pidI), CFG_OK);
        break;
    case PARAM_VLIM:
        voltageLim = MILLI_TO_FLOAT(c.value);
        motor.voltage_limit = voltageLim;
        saveConfig();
        sendAck(PARAM_VLIM, FLOAT_TO_MILLI(voltageLim), CFG_OK);
        break;
    default:
        sendAck(c.param_id, 0, CFG_BAD_PARAM);
        break;
    }
}

void pollCan()
{
    twai_message_t rx;
    while (twai_receive(&rx, 0) == ESP_OK)
    {
        if (rx.identifier == CAN_ID_SPEED)
        {
            can_speed_t s;
            memcpy(&s, rx.data, sizeof(s));
            rxSpeedDeci = s.wheel_mph_x10;
            lastRxMs = millis();
            everRx = true;
        }
        else if (rx.identifier == CAN_ID_CONFIG_CMD)
        {
            can_config_cmd_t c;
            memcpy(&c, rx.data, sizeof(c));
            if (c.node_id == NODE_ID_B)
                applyConfig(c);
        }
    }
}

void broadcastStatus()
{
    can_motor_t m;
    m.target_rpm = (uint16_t)constrain(targetRpm, 0.0f, 65535.0f);
    float meas = sensor.getVelocity() / TWO_PI_60;
    m.actual_rpm = (uint16_t)constrain(fabsf(meas), 0.0f, 65535.0f);
    m.state = motorState;
    m.flags = FLAG_VALID;
    m.seq = statusSeq++;
    canSend(CAN_ID_MOTOR_STATUS, &m, sizeof(m));
}

// ---------------- NVS ----------------
void loadConfig()
{
    prefs.begin("motor", true);
    polePairs = prefs.getUChar("pp", polePairs);
    K_cable = prefs.getFloat("kc", K_cable);
    voltageLim = prefs.getFloat("vl", voltageLim);
    pidP = prefs.getFloat("pp_p", pidP);
    pidI = prefs.getFloat("pp_i", pidI);
    prefs.end();
}

void saveConfig()
{
    prefs.begin("motor", false);
    prefs.putUChar("pp", polePairs);
    prefs.putFloat("kc", K_cable);
    prefs.putFloat("vl", voltageLim);
    prefs.putFloat("pp_p", pidP);
    prefs.putFloat("pp_i", pidI);
    prefs.end();
    Serial.println(F("config saved"));
}

// ---------------- Target computation ----------------
float desiredRpm()
{
    if (manualMode)
    {
        motorState = MOTOR_RUN;
        return manualRpm;
    }

    // Failsafe: no fresh data -> zero
    if (!everRx || (uint32_t)(millis() - lastRxMs) > FAILSAFE_MS)
    {
        motorState = MOTOR_FAILSAFE_ZERO;
        return 0.0f;
    }
    motorState = MOTOR_RUN;
    float mph = rxSpeedDeci / 10.0f;
    return mph * K_cable;
}

void slewTarget(float goalRpm)
{
    uint32_t nowUs = micros();
    float dt = (nowUs - lastLoopUs) * 1e-6f;
    lastLoopUs = nowUs;
    if (dt <= 0.0f || dt > 0.5f)
        dt = 0.001f;

    float maxStep = SLEW_RPM_S * dt;
    float diff = goalRpm - targetRpm;
    if (diff > maxStep)
        diff = maxStep;
    if (diff < -maxStep)
        diff = -maxStep;
    targetRpm += diff;
}

// ---------------- Serial console ----------------
void printHelp()
{
    Serial.println(F("cmds: help|s?|kc?|kc <v>|pp?|pp <n>|man <0|1>|rpm <v>|vlim <v>|pid <P> <I>|save"));
}

void handleSerial()
{
    static char buf[64];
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
            else if (!strcmp(buf, "s?"))
            {
                float mph = (everRx ? rxSpeedDeci / 10.0f : 0.0f);
                Serial.printf("rx=%.1f mph  target=%.0f rpm  meas=%.0f rpm  mode=%s\n",
                              mph, targetRpm, sensor.getVelocity() / TWO_PI_60,
                              manualMode ? "MANUAL" : "auto");
            }
            else if (!strcmp(buf, "kc?"))
                Serial.printf("K_cable=%.4f rpm/mph\n", K_cable);
            else if (!strcmp(buf, "pp?"))
                Serial.printf("pole_pairs=%u\n", polePairs);
            else if (!strcmp(buf, "save"))
                saveConfig();
            else if (!strncmp(buf, "kc ", 3))
            {
                K_cable = atof(buf + 3);
                Serial.printf("K_cable=%.4f\n", K_cable);
            }
            else if (!strncmp(buf, "pp ", 3))
            {
                polePairs = (uint8_t)atoi(buf + 3);
                Serial.printf("pole_pairs=%u (save+reboot)\n", polePairs);
            }
            else if (!strncmp(buf, "man ", 4))
            {
                manualMode = atoi(buf + 4) != 0;
                if (!manualMode)
                    manualRpm = 0;
                Serial.printf("manual=%d\n", manualMode);
            }
            else if (!strncmp(buf, "rpm ", 4))
            {
                manualRpm = atof(buf + 4);
                Serial.printf("manualRpm=%.0f\n", manualRpm);
            }
            else if (!strncmp(buf, "vlim ", 5))
            {
                voltageLim = atof(buf + 5);
                motor.voltage_limit = voltageLim;
                Serial.printf("vlim=%.2f\n", voltageLim);
            }
            else if (!strncmp(buf, "pid ", 4))
            {
                char *sp = strchr(buf + 4, ' ');
                if (sp)
                {
                    pidP = atof(buf + 4);
                    pidI = atof(sp + 1);
                    motor.PID_velocity.P = pidP;
                    motor.PID_velocity.I = pidI;
                    Serial.printf("pid P=%.3f I=%.3f\n", pidP, pidI);
                }
                else
                    Serial.println(F("usage: pid <P> <I>"));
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
    loadConfig();

    // Hall sensor
    sensor.pole_pairs = polePairs;
    sensor.init();
    sensor.enableInterrupts(doA, doB, doC);

    // Driver
    driver.voltage_power_supply = SUPPLY_V;
    driver.init();
    motor.linkDriver(&driver);
    motor.linkSensor(&sensor);

    // Motor / control config
    motor.pole_pairs = polePairs;
    motor.voltage_limit = voltageLim;
    motor.velocity_limit = 1000.0f; // rad/s ceiling
    motor.controller = MotionControlType::velocity;
    motor.torque_controller = TorqueControlType::voltage;
    motor.foc_modulation = FOCModulationType::SpaceVectorPWM;
    motor.PID_velocity.P = pidP;
    motor.PID_velocity.I = pidI;
    motor.PID_velocity.D = 0.0f;
    motor.LPF_velocity.Tf = 0.02f;

    motor.useMonitoring(Serial);
    motor.init();
    motor.initFOC();

    // CAN bus
    canInit();
    motorState = MOTOR_RUN;

    lastLoopUs = micros();
    Serial.printf("NODE B motor controller ready (CAN 500k, pp=%u, K_cable=%.2f)\n", polePairs, K_cable);
    printHelp();
}

void loop()
{
    motor.loopFOC();

    pollCan();
    slewTarget(desiredRpm());
    motor.move(targetRpm * TWO_PI_60); // rpm -> rad/s

    uint32_t now = millis();
    if (now - lastStatusTx >= STATUS_TX_MS)
    {
        lastStatusTx = now;
        broadcastStatus();
    }

    handleSerial();
}
