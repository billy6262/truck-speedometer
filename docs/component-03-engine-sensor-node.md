# Component 03 — Engine Sensor Node

Reads engine analog senders + a tach signal and **broadcasts** engine data on CAN. This node is
the **reference template** for future sensor nodes — copy it, pick a new node ID, fill in the
channel table. The speedometer discovers its inputs through `CHANNEL_DESC`, so a new node needs
**no speedometer firmware change**.

Board: **Arduino Nano ESP32** (ESP32-S3). Toolchain: Arduino. Node ID **3**.

---

## 1. Responsibilities

- Read **coolant temp**, **oil pressure**, **oil temp** analog senders (via dividers/ADC).
- Measure **engine RPM** from a tach source (coil negative / crank / alternator W).
- Broadcast `0x130` (RPM, coolant) 20 Hz and `0x131` (oil P, oil T) 10 Hz
  (see [protocol-can-v2.md](protocol-can-v2.md)).
- `0x500` config for sender trims, sender curves + tach PPR → persist NVS → `0x583` ack.
- `0x600` services via `node_svc.h`: `STATUS`, `NODE_INFO`, `CHANNEL_DESC`
  (4 channels: RPM, Coolant, Oil Press, Oil Temp), `PARAM_GET`.

## 2. Pinout (Arduino Nano ESP32)

| Signal              | Pin      | Notes                                                |
| ------------------- | -------- | ---------------------------------------------------- |
| Coolant sender      | A0       | divider to sender; RC filter                         |
| Oil pressure sender | A1       | divider; RC filter                                   |
| Oil temp sender     | A2       | divider; RC filter                                   |
| Tach input          | D2       | conditioned square (opto/616-style clamp), interrupt |
| CAN TX / RX         | D10 / D9 | TWAI → SN65HVD230                                    |
| 3V3 / GND / VIN     | —        | node buck; common ground                             |

> ESP32-S3 ADC is 0–3.3 V. Senders are often 0–12 V / variable-resistance to ground — use a
> **divider + pull-up** sized per sender, protect inputs (clamp to 3V3), and RC filter. Sender
> curves are non-linear → calibrate with a lookup/curve stored in NVS.

## 3. Tach conditioning

- Coil/crank signals are noisy and high-voltage → condition with a clamp + comparator (or opto).
- Frequency → RPM using pulses-per-rev (engine dependent; configurable). Measured between edges
  every 100 ms and smoothed; edges closer than 100 µs are ignored (ringing); no edge for 800 ms →
  0 rpm. RPM is "not available" until that is known after boot.

## 4. Sender calibration

- Each channel has a calibrated **ADC mV → value curve** (2–10 points, linear between) plus a
  trim added after it.
- Set over `0x500` from the speedometer Calibration page. Curve points are staged and committed
  together, so a half-sent curve is never used (protocol §4.2).

## 5. Status

Senders are sampled every 10 ms and smoothed (~50 ms). At or below 60 mV, or at or above 3050 mV,
for 300 ms counts as shorted / open; shorter glitches keep the last value.


`STATUS` reply: `OKAY`, or `ERROR` with bits — `0x0001` NVS/config load failed, `0x0002` TWAI
TX errors high, `0x0010` / `0x0020` / `0x0040` coolant / oil P / oil T sender open or shorted
(ADC pinned at a rail). That channel then sends the "not available" value and its frame sets
`FLAG_FAULT`; the other channels stay valid.

## 6. Bill of materials

| Qty | Item             | Part / spec                             | Notes             |
| --- | ---------------- | --------------------------------------- | ----------------- |
| 1   | MCU              | Arduino Nano ESP32 (ESP32-S3)           | engine node       |
| 1   | CAN transceiver  | SN65HVD230 breakout                     | 3.3 V             |
| 3   | Sender inputs    | divider R + pull-up + RC                | coolant/oilP/oilT |
| 3   | Clamp diode      | BAT54S                                  | ADC protection    |
| 1   | Tach conditioner | opto (e.g., 6N137) or clamp+comparator  | RPM               |
| 1   | Buck 12→5 V      | ≥1 A                                    | power             |
| 1   | Fuse + holder    | 1–2 A                                   | protection        |
| 1   | TVS diode        | bidirectional (SMBJ)                    | load-dump         |
| 1   | Reverse-polarity | P-FET or Schottky                       | protection        |
| 1   | Bulk cap         | 470 µF/25 V + 0.1 µF                    | decoupling        |
| —   | Senders          | coolant/oil P/oil T (existing or added) | vehicle           |
| 1   | Enclosure        | engine-bay rated                        | mounting          |

> **Optional (better analog):** add an on-board **ADS1115** (local I2C) for 16-bit, buffered
> inputs instead of the MCU ADC. This is the sanctioned "local I2C inside a node" case.

## 7. Verification

0. Off-target: `shared/test/test_engine.cpp` runs the real sketch against simulated hardware.
1. Bench: apply known resistances/voltages → decoded values match sender curves.
2. Tach: signal generator → correct RPM at known pulses-per-rev.
3. `0x130`/`0x131` on analyzer at correct rates; flags on out-of-range/open-circuit.
4. Services: `STATUS` reports sender faults; `CHANNEL_DESC` matches the table in the protocol doc.
5. Calibration: curve points set via `0x500`, persist, `0x583` ack.
6. Plug-in test: node appears on the speedometer Devices page and is selectable as a widget
   with **no speedometer firmware change**.
