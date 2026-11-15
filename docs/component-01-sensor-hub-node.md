# Component 01 — Sensor / GPS Hub Node (NODE A)

Reads the Crown Victoria front ABS **variable-reluctance (VR)** wheel-speed signal and a
**GPS** receiver, then **broadcasts** speed and time on the CAN bus. Accepts calibration
commands for `K_sensor`.

Board: **Arduino Nano ESP32** (ESP32-S3). Toolchain: Arduino.

---

## 1. Responsibilities

- Count conditioned VR pulses → frequency → `speed_mph = freq / K_sensor`.
- Parse GPS NMEA (speed, date/time, fix) over UART.
- Broadcast `0x100` (wheel+GPS speed, 50 Hz) and `0x101` (date/time/fix, 1 Hz).
- Receive `0x500` config (param `K_sensor`), persist to NVS, reply `0x501`.

## 2. Pinout (Arduino Nano ESP32)

| Signal                | Pin     | Notes                                                 |
| --------------------- | ------- | ----------------------------------------------------- |
| VR conditioner output | D2      | interrupt/pulse count; series R + BAT54S clamp to 3V3 |
| GPS TX → MCU RX       | D7      | UART1 RX                                              |
| MCU TX → GPS RX       | D6      | UART1 TX                                              |
| CAN TX → transceiver  | D10     | TWAI TX                                               |
| CAN RX ← transceiver  | D9      | TWAI RX                                               |
| 3V3 / GND             | 3V3/GND | GPS + conditioner logic ref; common ground            |
| VIN (5 V)             | VIN     | from node buck                                        |

## 3. VR front-end

- 2007 Crown Vic front ABS sensor = passive VR (2-wire AC, amplitude grows with speed).
- **MAX9926** adaptive VR conditioner → clean 3.3 V square wave. Tap in **parallel**,
  high-impedance, so ABS is undisturbed. (Alt: LM1815 or LM393 + hysteresis.)
- Protect D2: ~1 kΩ series + BAT54S clamp to 3V3/GND.

## 4. GPS

- u-blox NEO-6M / NEO-M8N, 9600–38400 baud NMEA, 3.3 V.
- Library: **TinyGPSPlus** (Mikal Hart) — include as `#include <TinyGPS++.h>`.
  Use `speed.mph()`, `date`, `time`, `location.isValid()`.
- Wired to **UART1** via `Serial1.begin(9600, SERIAL_8N1, D7, D6)`. The `Dx` pins are Arduino
  pin numbers on the Nano ESP32; confirm the two UART pins are free on your unit.
- GPS supplies UTC for the display's RTC (via `0x101`).

## 5. Behavior

- Frequency window 100 ms; EMA smoothing; zero-speed timeout ~600 ms.
- Broadcast `flags` bit for GPS-fix-valid and VR-signal-present.
- On `0x500` (node_id == NODE_A, param K_SENSOR): update, save NVS, ack `0x501`.
- Serial console retained for bench debug (`f?`, `s?`, `k?`, `cal <mph>`, `save`).

## 6. Bill of materials

| Qty | Item             | Part / spec                       | Notes                  |
| --- | ---------------- | --------------------------------- | ---------------------- |
| 1   | MCU              | Arduino Nano ESP32 (ESP32-S3)     | NODE A                 |
| 1   | VR conditioner   | MAX9926UAEE+ breakout             | VR→square (alt LM1815) |
| 1   | GPS module       | u-blox NEO-M8N (UART, w/ antenna) | speed + UTC            |
| 1   | CAN transceiver  | SN65HVD230 breakout               | 3.3 V                  |
| 1   | Buck 12→5 V      | ≥1 A, wide-Vin                    | node power             |
| 1   | Fuse + holder    | 1–2 A inline                      | protection             |
| 1   | TVS diode        | bidirectional (SMBJ)              | load-dump              |
| 1   | Reverse-polarity | P-FET or Schottky                 | protection             |
| 2   | Clamp diode      | BAT54S                            | VR input clamp         |
| —   | Resistors        | 1 kΩ series, dividers             | VR/GPS                 |
| 1   | Bulk cap         | 470 µF/25 V + 0.1 µF              | decoupling             |
| 1   | Shielded cable   | 2-cond for VR run                 | noise                  |
| 1   | Enclosure        | small sealed box                  | mounting               |

## 7. Verification

1. Function generator → conditioner → serial shows correct `freq`/`speed`.
2. GPS cold-start fix; speed & UTC valid; `0x101` populated.
3. `0x100` on CAN analyzer at 50 Hz; flags correct when signal absent.
4. Calibration: `0x500` sets `K_sensor`, persists across reboot, `0x501` ack seen.
