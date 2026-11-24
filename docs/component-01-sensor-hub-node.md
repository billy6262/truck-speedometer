# Component 01 — Wheel-Speed Node (NODE A)

Reads the Crown Victoria front ABS **variable-reluctance (VR)** wheel-speed signal and
**broadcasts** wheel speed + raw sensor frequency on CAN. Accepts `K_sensor` calibration and
answers the v2 service queries. **GPS has been removed** — it now lives on the speedometer.

Board: **Arduino Nano ESP32** (ESP32-S3). Toolchain: Arduino. Node ID **1**.

---

## 1. Responsibilities

- Count conditioned VR pulses → frequency → `speed_mph = freq / K_sensor`.
- Broadcast `0x110` at 50 Hz: `wheel_mph_x10`, `vr_hz_x10`, `flags`, `seq`
  (see [protocol-can-v2.md](protocol-can-v2.md)).
- `0x500` config: `PARAM_K_SENSOR` → persist NVS → `0x581` ack.
- `0x600` services via `node_svc.h`: `STATUS`, `NODE_INFO`, `CHANNEL_DESC` (3 channels:
  Wheel Speed, VR Freq, Wheel Signal), `PARAM_GET`.

## 2. Pinout (Arduino Nano ESP32)

| Signal                | Pin     | Notes                                                 |
| --------------------- | ------- | ----------------------------------------------------- |
| VR conditioner output | D2      | interrupt/pulse count; series R + BAT54S clamp to 3V3 |
| CAN TX → transceiver  | D10     | TWAI TX                                               |
| CAN RX ← transceiver  | D9      | TWAI RX                                               |
| 3V3 / GND             | 3V3/GND | conditioner logic ref; common ground                  |
| VIN (5 V)             | VIN     | from node buck                                        |

D6/D7 (old GPS UART) are now free.

## 3. VR front-end

- 2007 Crown Vic front ABS sensor = passive VR (2-wire AC, amplitude grows with speed).
- **MAX9926** adaptive VR conditioner → clean 3.3 V square wave. Tap in **parallel**,
  high-impedance, so ABS is undisturbed. (Alt: LM1815 or LM393 + hysteresis.)
- Protect D2: ~1 kΩ series + BAT54S clamp to 3V3/GND.

## 4. Behavior

- Sampled every 100 ms. Frequency is measured **between edges**, not by counting edges per window
  (a 100 ms count would only resolve 10 Hz, about 1 mph). EMA smoothing on the speed;
  `vr_hz_x10` is unsmoothed.
- No edge for 600 ms → stopped: speed and frequency go to 0 at once and stay there until two new
  edges arrive. While edges are overdue the frequency already falls.
- After boot `FLAG_VALID` stays clear (values "not available") until the first measured speed, or
  600 ms without an edge.
- `FLAG_SIGNAL_LOST` when no edges. At a standstill this is normal — the speedometer treats it
  as a fault only when GPS shows the vehicle moving.
- `STATUS` reply: `OKAY`, or `ERROR` with bits — `0x0001` NVS/config load failed (defaults in
  use), `0x0002` TWAI TX errors high, `0x0004` `K_sensor` outside its range (0.5–50 Hz per mph).
- Serial console for bench debug: `f?`, `s?`, `k?`, `st?` (status), `k <value>`, `cal <mph>`.
  `k` and `cal` store at once (no `save`); `cal` takes a typed reference speed.
- A `K_sensor` stored by v1 firmware is not carried over: re-enter or recalibrate it.

## 5. Bill of materials

| Qty | Item             | Part / spec                   | Notes                  |
| --- | ---------------- | ----------------------------- | ---------------------- |
| 1   | MCU              | Arduino Nano ESP32 (ESP32-S3) | NODE A                 |
| 1   | VR conditioner   | MAX9926UAEE+ breakout         | VR→square (alt LM1815) |
| 1   | CAN transceiver  | SN65HVD230 breakout           | 3.3 V                  |
| 1   | Buck 12→5 V      | ≥1 A, wide-Vin                | node power             |
| 1   | Fuse + holder    | 1–2 A inline                  | protection             |
| 1   | TVS diode        | bidirectional (SMBJ)          | load-dump              |
| 1   | Reverse-polarity | P-FET or Schottky             | protection             |
| 2   | Clamp diode      | BAT54S                        | VR input clamp         |
| —   | Resistors        | 1 kΩ series                   | VR                     |
| 1   | Bulk cap         | 470 µF/25 V + 0.1 µF          | decoupling             |
| 1   | Shielded cable   | 2-cond for VR run             | noise                  |
| 1   | Enclosure        | small sealed box              | mounting               |

## 6. Verification

0. Off-target: `shared/test/test_node_a.cpp` runs the real sketch against simulated hardware.
1. Function generator → conditioner → serial shows correct `freq`/`speed`.
2. `0x110` on a CAN analyzer at 50 Hz; `vr_hz_x10` matches the generator; flags correct when absent.
3. `STATUS` / `NODE_INFO` / `CHANNEL_DESC` replies decode correctly; `desc_crc` stable.
4. Calibration: `0x500` sets `K_sensor`, persists across reboot, `0x581` ack seen.
