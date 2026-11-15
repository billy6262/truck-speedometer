# Component 02 — Speedometer Motor Controller (NODE B)

Listens for vehicle speed on CAN and drives a **3-phase sensored BLDC** motor in closed-loop
velocity control (SimpleFOC + L6234 + Hall feedback) to spin the mechanical speedometer cable.
Accepts calibration for `K_cable`, pole pairs, and PID.

Board: **ESP32-WROOM-32** (38-pin). Toolchain: Arduino + **Simple FOC**.

---

## 1. Responsibilities

- Receive `0x100` (wheel/GPS speed) → target motor RPM = `speed_mph × K_cable`.
- Closed-loop velocity control of BLDC via Hall sensors.
- Broadcast `0x400` status (target/actual RPM, state) at 20 Hz.
- Receive `0x500` config (K_cable, pole_pairs, PID P/I, Vlim), persist NVS, reply `0x501`.
- **Failsafe:** stale `0x100` > 500 ms → ramp target to 0 (needle to zero).

## 2. Pinout (ESP32-WROOM-32)

| Signal            | GPIO         | Notes                    |
| ----------------- | ------------ | ------------------------ |
| L6234 IN1/IN2/IN3 | 25 / 26 / 27 | PWM                      |
| L6234 EN          | 33           | enable                   |
| Hall A / B / C    | 18 / 19 / 23 | 10 kΩ pull-ups to 3V3    |
| CAN TX / RX       | 4 / 5        | TWAI → SN65HVD230        |
| GND / 5V          | GND / 5V     | common ground; node buck |

> Power motor Hall Vcc from 3.3 V so outputs are 3.3 V-safe.

## 3. Driver

- **L6234** three-phase driver (12 V). Bootstrap/decoupling per datasheet ref design.
- SimpleFOC: `BLDCDriver3PWM` + `HallSensor` + `MotionControlType::velocity`.
- **Pole pairs must be verified** (Hall transitions per rev ÷ 6). Default 7.

## 4. Speed → RPM

```
motor_RPM    = speed_mph × K_cable         (K_cable = motor RPM per mph)
target_rad_s = motor_RPM × 2π / 60
```

Target is slew-rate limited to prevent needle jitter and inrush.

## 5. Behavior

- Serial retained: manual RPM mode, PID tuning, save. Also settable over CAN `0x500`.
- Broadcast state enum: INIT, RUN, FAILSAFE_ZERO, FAULT.

## 6. Bill of materials

| Qty | Item             | Part / spec                                 | Notes        |
| --- | ---------------- | ------------------------------------------- | ------------ |
| 1   | MCU              | ESP32-WROOM-32 (38-pin, DORHEA)             | NODE B       |
| 1   | BLDC motor       | 12 V 8200 RPM sensored, 8-wire (B0FK9PZ6DY) | provided     |
| 1   | 3-phase driver   | L6234 breakout (alt DRV8313)                | motor drive  |
| 1   | CAN transceiver  | SN65HVD230 breakout                         | 3.3 V        |
| 1   | Buck 12→5 V      | ≥1 A                                        | logic power  |
| 1   | Fuse + holder    | 3–5 A (motor)                               | protection   |
| 1   | TVS diode        | bidirectional (SMBJ)                        | load-dump    |
| 1   | Reverse-polarity | P-FET or Schottky                           | protection   |
| 3   | Hall pull-ups    | 10 kΩ to 3V3                                | Hall inputs  |
| 1   | Bulk cap         | 470–1000 µF/25 V + 0.1 µF                   | motor inrush |
| 1   | Coupling         | motor shaft ↔ speedo cable adapter          | mechanical   |
| 1   | Enclosure        | near speedometer                            | mounting     |

## 7. Verification

1. SimpleFOC open-loop then closed-loop; reported Hall RPM matches command (validates pole pairs).
2. Listen `0x100` → motor RPM tracks; slew-limit smooth.
3. `0x400` status on analyzer.
4. Calibration: `0x500` sets K_cable/pole/PID, persists, `0x501` ack.
5. Failsafe: cut `0x100` → needle to 0 within 0.5 s.
