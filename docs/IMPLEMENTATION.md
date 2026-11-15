# Electronic Speedometer Cable Driver — Implementation Document

> ⚠️ **SUPERSEDED.** This early two-node **I2C** design has been replaced by the multi-node
> **CAN** architecture. See [00-MASTER-PLAN.md](00-MASTER-PLAN.md) and the `component-*` docs.
> Kept for reference only (motor/VR front-end details remain valid).

Convert a **2007 Ford Crown Victoria** front ABS wheel-speed signal into a mechanically
correct **old-fashioned speedometer cable** rotation using two ESP32 nodes linked by I2C.

---

## 1. System Overview

```mermaid
flowchart LR
    VR["Front ABS VR sensor<br/>(variable-reluctance AC)"] --> COND["VR conditioner<br/>MAX9926 breakout"]
    COND -->|"3.3V square wave"| A["NODE A<br/>Arduino Nano ESP32<br/>(sensor reader / I2C master)"]
    A -->|"I2C: speed packet"| B["NODE B<br/>ESP32-WROOM-32<br/>(motor controller / I2C slave)"]
    B -->|"3x PWM + EN"| DRV["L6234<br/>3-phase driver"]
    DRV -->|"3 phases"| M["BLDC motor<br/>12V 8200RPM sensored"]
    M -->|"3x Hall feedback"| B
    M --> CPL["coupling / cable"] --> SPD["mechanical speedometer"]
    PWR["12V vehicle<br/>fuse + TVS + buck"] --> A & B & DRV & M
```

**Signal chain:** VR sensor → conditioner → Node A counts pulses → converts to MPH →
sends over I2C → Node B converts MPH to motor RPM → SimpleFOC closed-loop velocity control
using the motor's own Hall sensors → BLDC spins the speedometer cable.

**Roles**
| Node | Board | Chip | Job | I2C role |
|------|-------|------|-----|----------|
| A | Arduino Nano ESP32 | ESP32-S3 | Read VR sensor, compute speed | Master |
| B | DORHEA ESP32-WROOM-32 (38-pin) | ESP32 | Drive BLDC, hold target RPM | Slave (0x28) |

> Both boards are **3.3 V logic**. Keep them in one enclosure — I2C is short-range.

---

## 2. Bill of Materials

### Core (already owned)

| Item         | Spec / Part                                                          | Notes                  |
| ------------ | -------------------------------------------------------------------- | ---------------------- |
| Sensor board | Arduino Nano ESP32 (ESP32-S3, NORA-W106)                             | Node A                 |
| Motor board  | DORHEA ESP32-WROOM-32, 38-pin (B0C8DBN29X)                           | Node B                 |
| Motor        | 16 mm 3-phase **sensored** BLDC, 12 V, 8200 RPM, 8-wire (B0FK9PZ6DY) | 3 phase + 5 Hall wires |

### To buy

| Item                     | Recommended part                                            | Purpose                                                             |
| ------------------------ | ----------------------------------------------------------- | ------------------------------------------------------------------- |
| VR signal conditioner    | **MAX9926/MAX9924** eval/breakout (adaptive peak threshold) | Convert VR AC → clean square wave. Alt: LM1815, or LM393 comparator |
| 3-phase driver           | **L6234** breakout (alt: DRV8313)                           | Drives the BLDC from Node B                                         |
| DC-DC converter          | 12 V → 5 V buck, ≥2 A, wide-Vin (auto margin)               | Powers both ESP32 boards                                            |
| Fuse + holder            | 3–5 A blade fuse inline                                     | Circuit protection                                                  |
| TVS diode                | Bidirectional, e.g. SMBJ series (load-dump)                 | Transient / load-dump protection                                    |
| Reverse-polarity protect | P-channel MOSFET (or Schottky)                              | Protects against reversed 12 V                                      |
| Bulk cap                 | 470–1000 µF / 25 V electrolytic + 0.1 µF ceramics           | Decoupling / motor inrush                                           |
| Clamp diodes             | BAT54S (dual Schottky)                                      | Clamp conditioner output to 3.3 V rails                             |
| Resistors                | 2× 4.7 kΩ (I2C pull-ups), 3× 10 kΩ (Hall pull-ups)          | Bus + Hall pull-ups                                                 |
| Cable                    | Shielded 2-conductor for VR sensor run                      | Noise immunity                                                      |
| Coupling                 | Motor-shaft-to-speedometer-cable adapter                    | Mechanical (out of scope to design)                                 |
| Optional                 | 0.96" I2C OLED per node                                     | On-bench debugging                                                  |
| Enclosure                | Sealed automotive box                                       | Houses both nodes + driver                                          |

---

## 3. Node A — Sensor Reader (Arduino Nano ESP32)

### 3.1 Pinout

| Signal                | Nano ESP32 pin | Direction         | Notes                                           |
| --------------------- | -------------- | ----------------- | ----------------------------------------------- |
| VR conditioner output | **D2**         | input (interrupt) | Clean 3.3 V square wave                         |
| I2C SDA               | **A4**         | I/O               | Default Wire SDA; 4.7 kΩ pull-up to 3.3 V       |
| I2C SCL               | **A5**         | I/O               | Default Wire SCL; 4.7 kΩ pull-up to 3.3 V       |
| 3V3                   | 3V3            | power             | Reference for pull-ups / conditioner logic side |
| GND                   | GND            | power             | **Common ground with Node B and sensor**        |
| 5V (VIN/USB)          | VBUS/VIN       | power             | From 12 V→5 V buck                              |

### 3.2 VR front-end (recommended: MAX9926)

- The 2007 Crown Victoria front ABS sensor is a **passive variable-reluctance** sensor:
  2-wire, outputs an **AC sine wave** whose amplitude grows with speed (~0.1 V at crawl to
  tens of volts fast) and frequency ∝ wheel RPM.
- Tap the sensor **in parallel** with a **high-impedance** conditioner input so the ABS
  module is not disturbed. Reference the conditioner to the sensor's return.
- MAX9926 does adaptive peak-threshold zero-cross detection and outputs a clean digital
  edge per tooth. Power its logic side at 3.3 V so the output is 3.3 V-safe.
- Protect Node A's D2: series ~1 kΩ + **BAT54S** clamp to 3V3/GND.

Discrete alternative (LM393 comparator): AC-couple the sensor, bias to Vcc/2, add hysteresis
(positive feedback), clamp input with diodes, comparator output → level to 3.3 V.

### 3.3 Speed math

```
freq_Hz  = pulses / second               (measured over a 100 ms window)
speed_mph = freq_Hz / K_sensor           (K_sensor = Hz per mph, calibrated)
```

`K_sensor` folds in tone-ring tooth count and tire circumference, so a single calibration
constant removes the need to know either exactly.

---

## 4. Node B — Motor Controller (ESP32-WROOM-32)

### 4.1 Pinout

| Signal                   | WROOM GPIO | Direction | Notes                                                                   |
| ------------------------ | ---------- | --------- | ----------------------------------------------------------------------- |
| PWM phase A → L6234 IN1  | **25**     | output    | LEDC PWM                                                                |
| PWM phase B → L6234 IN2  | **26**     | output    | LEDC PWM                                                                |
| PWM phase C → L6234 IN3  | **27**     | output    | LEDC PWM                                                                |
| Driver enable → L6234 EN | **33**     | output    | High = enable                                                           |
| Hall A                   | **18**     | input     | 10 kΩ pull-up to 3.3 V                                                  |
| Hall B                   | **19**     | input     | 10 kΩ pull-up to 3.3 V                                                  |
| Hall C                   | **23**     | input     | 10 kΩ pull-up to 3.3 V                                                  |
| I2C SDA                  | **21**     | I/O       | 4.7 kΩ pull-up to 3.3 V                                                 |
| I2C SCL                  | **22**     | I/O       | 4.7 kΩ pull-up to 3.3 V                                                 |
| GND                      | GND        | power     | **Common ground** — verify the breakout's ground pin (known flaky unit) |
| 5V                       | 5V         | power     | From buck                                                               |

> **Hall power:** feed the motor's Hall Vcc from **3.3 V** so the Hall outputs are 3.3 V-safe.
> If a specific motor requires 5 V Hall supply, add level shifting / a resistor divider.

### 4.2 L6234 wiring

| L6234               | Connect to                           |
| ------------------- | ------------------------------------ |
| IN1/IN2/IN3         | GPIO 25 / 26 / 27                    |
| EN1/EN2/EN3 (tied)  | GPIO 33                              |
| OUT1/OUT2/OUT3      | Motor phase wires                    |
| VS                  | 12 V (after fuse/TVS)                |
| GND                 | Common ground                        |
| VREF/bootstrap caps | Per L6234 datasheet reference design |

### 4.3 Control

- **Library:** SimpleFOC. Configuration: `BLDCDriver3PWM` + `HallSensor` + velocity
  (closed-loop) `MotionControlType::velocity`.
- **Pole pairs:** unknown for this motor — **must be verified** (count Hall state
  transitions per one mechanical revolution ÷ 6). Configurable at runtime; default 7.
- Convert speed → RPM:

```
cable_RPM  = speed_mph * rev_per_mile / 60
motor_RPM  = cable_RPM * gear_ratio            (folded into K_cable)
target_rad_s = motor_RPM * 2*PI / 60
```

`K_cable` = **motor RPM per mph**, found in calibration.

---

## 5. Power & Protection

```
12V ─[FUSE]─[Reverse-polarity P-FET]─┬─[TVS]─┬─ L6234 VS ── Motor
                                     │        │
                                     └─[Buck 12→5V]─ 5V ─ Node A, Node B
GND common to: battery, buck, both ESP32s, L6234, VR conditioner, sensor return
```

- Fuse close to the 12 V tap. Bidirectional TVS across 12 V for load-dump.
- Bulk electrolytic at the L6234 VS; 0.1 µF ceramics at each IC.
- **Single common ground** is mandatory for I2C and for the VR reference.

---

## 6. I2C Protocol

| Property      | Value                |
| ------------- | -------------------- |
| Master        | Node A (Nano ESP32)  |
| Slave address | `0x28` (Node B)      |
| Bus speed     | 100 kHz (default)    |
| Update rate   | ~20 Hz (every 50 ms) |
| Payload       | 3 bytes              |

**Packet layout**
| Byte | Meaning |
|------|---------|
| 0 | `speedHi` — high byte of speed in **0.1 mph** units (uint16) |
| 1 | `speedLo` — low byte |
| 2 | `checksum` = `speedHi XOR speedLo` |

Example: 55.3 mph → 553 → `0x02 0x29 0x2B`. Node B rejects packets with a bad checksum.

---

## 7. Calibration (persisted to NVS)

Two constants, each stored on its own node via the `Preferences` library.

### K_sensor (Node A) — Hz per mph

1. Drive at a steady known **GPS** speed (e.g., 50 mph).
2. On Node A serial monitor run `cal 50`.
3. Firmware sets `K_sensor = current_freq / 50`, then `save`.

### K_cable (Node B) — motor RPM per mph

1. On Node B serial monitor enter manual mode: `man 1`.
2. Command a motor RPM (`rpm 600`) and watch the mechanical gauge.
3. Adjust RPM until the needle reads a known speed (e.g., 60 mph).
4. `K_cable = commanded_RPM / 60`; set with `kc <value>`, then `save`, then `man 0`.

---

## 8. Failsafe Behavior

| Condition                         | Response (Node B)                                 |
| --------------------------------- | ------------------------------------------------- |
| No valid I2C packet within 500 ms | Ramp target to 0 (needle → zero)                  |
| Bad checksum                      | Packet ignored                                    |
| Boot / power-on                   | Needle starts at 0                                |
| Target changes                    | Slew-rate limited to avoid needle jitter / inrush |

---

## 9. Firmware Setup

**Arduino IDE**

- Boards Manager:
  - _Arduino ESP32 Boards_ (for **Arduino Nano ESP32**) → select board "Arduino Nano ESP32".
  - _esp32 by Espressif_ (for **ESP32-WROOM-32**) → select "ESP32 Dev Module".
- Library Manager: **Simple FOC** (`Simple FOC` by SimpleFOC).
- Built-in: `Wire`, `Preferences`.

**Sketches**

- [`SensorNode/SensorNode.ino`](../SensorNode/SensorNode.ino) → flash to Nano ESP32.
- [`MotorNode/MotorNode.ino`](../MotorNode/MotorNode.ino) → flash to WROOM-32.

Serial command reference is documented at the top of each sketch.

---

## 10. Verification Plan

1. **Front-end:** function generator (few V p-p) → VR conditioner → Node A serial shows
   correct `freq` and computed `speed`.
2. **Motor bench:** Node B in manual mode spins the BLDC; confirm reported Hall RPM matches
   the commanded RPM (validates pole-pair setting).
3. **I2C link:** Node A sends a fixed speed; Node B serial confirms matching value + checksum OK.
4. **End-to-end bench:** generator → Node A → Node B → motor RPM tracks input frequency.
5. **Vehicle calibration:** compare gauge vs GPS; tune `K_sensor` then `K_cable`.
6. **Failsafe:** disconnect sensor / stop I2C → needle returns to 0 within 0.5 s.

---

## 11. Safety & Scope Notes

- Do not disturb the ABS circuit: tap the VR sensor with a high-impedance input only.
- Verify motor **pole-pair count** before trusting RPM readings.
- Confirm the mechanical **coupling / gear ratio** between motor and cable; a BLDC can cog
  at very low RPM — a small gear reduction improves low-speed smoothness (adjust `K_cable`).
- **Out of scope:** PCB layout, mechanical coupling/gearbox design, enclosure waterproofing,
  detailed ABS tap procedure.

```

```
