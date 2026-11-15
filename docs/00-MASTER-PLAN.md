# Master Plan — Crown Vic Digital Gauge & Speedometer System

Canonical entry point. Individual component designs (with their own bills of materials)
are linked below. Older single-node doc [IMPLEMENTATION.md](IMPLEMENTATION.md) is
**superseded** by this set (I2C → CAN migration).

---

## 1. What the system does

Reads a 2007 Ford Crown Victoria's wheel speed (and GPS), plus engine sensors, distributes
everything over a **CAN backbone**, drives an old-fashioned mechanical **speedometer cable**
via a BLDC motor, and shows all data on a round **touch display** that also **logs** to microSD.

```mermaid
flowchart LR
    subgraph HUB["NODE A — Sensor/GPS Hub (Nano ESP32)"]
      VR["VR wheel sensor + conditioner"] --> A
      GPS["GPS (UART)"] --> A[TWAI]
    end
    subgraph ENG["Engine Node (Nano ESP32)"]
      SEND["coolant/oilP/oilT senders + RPM"] --> E[TWAI]
    end
    subgraph FUEL["Fuel/Aux Node (future)"]
      FS["fuel + battery V"] --> F[TWAI]
    end
    A -- 0x100/0x101 --> BUS(("CAN bus 500 kbps"))
    E -- 0x200/0x201 --> BUS
    F -- 0x300 --> BUS
    BUS -- 0x100 --> M["NODE B — Motor Controller (WROOM)"]
    M -- 0x400 --> BUS
    BUS -- all frames --> D["Display + Logger (ESP32-P4)"]
    D -- 0x500 config --> BUS
    M --> CABLE["speedo cable → gauge"]
    D --> SD["microSD log"]
```

---

## 2. Components (each has its own doc + BOM)

| #   | Component                             | Board                   | Doc                                                                      |
| --- | ------------------------------------- | ----------------------- | ------------------------------------------------------------------------ |
| 1   | Sensor/GPS Hub — NODE A               | Arduino Nano ESP32      | [component-01-sensor-hub-node.md](component-01-sensor-hub-node.md)       |
| 2   | Speedometer Motor Controller — NODE B | ESP32-WROOM-32          | [component-02-motor-controller.md](component-02-motor-controller.md)     |
| 3   | Engine Sensor Node                    | Arduino Nano ESP32      | [component-03-engine-sensor-node.md](component-03-engine-sensor-node.md) |
| 4   | CAN Bus & Power Distribution          | (harness)               | [component-04-can-bus-power.md](component-04-can-bus-power.md)           |
| 5   | Display & Data Logging                | Waveshare ESP32-P4 3.4" | [component-05-display-logging.md](component-05-display-logging.md)       |

---

## 3. Bus architecture

- **Physical:** Classic CAN 2.0, **500 kbps**, differential twisted pair, **120 Ω at both ends**.
  One **SN65HVD230** (3.3 V) transceiver per node; every ESP32 uses its native **TWAI** controller.
- **Logical:** broadcast / listen. Each producer sends its frames at its own rate; consumers filter by ID.
  No central master. Config is peer messaging (display → node, node → display ack).
- **Local I2C** is allowed _inside_ a node only (e.g., an on-board ADC) — never as the vehicle bus.

### 3.1 CAN ID map (11-bit)

| ID    | Source   | Payload (Classic, ≤8 B)                     | Rate      |
| ----- | -------- | ------------------------------------------- | --------- |
| 0x100 | NODE A   | wheel_mph(0.1), gps_mph(0.1), flags, seq    | 50 Hz     |
| 0x101 | NODE A   | GPS date/time/fix (RTC sync)                | 1 Hz      |
| 0x200 | Engine   | rpm, coolant_c(0.1), flags, seq             | 20 Hz     |
| 0x201 | Engine   | oilP_kpa, oilT_c(0.1), flags, seq           | 10 Hz     |
| 0x300 | Fuel/Aux | fuel_pct, batt_mv, flags, seq               | 5 Hz      |
| 0x400 | NODE B   | target_rpm, actual_rpm, state, flags, seq   | 20 Hz     |
| 0x500 | Display  | node_id, param_id, int32 value (config cmd) | on demand |
| 0x501 | Any node | src_id, param_id, status, int32 echo (ack)  | on demand |

### 3.2 Node IDs (for config addressing)

`NODE_A=1, NODE_B=2, ENGINE=3, FUEL=4, DISPLAY=5` (see `shared/bus.h`).

---

## 4. Firmware layout

| Path           | Toolchain      | Role                                                            |
| -------------- | -------------- | --------------------------------------------------------------- |
| `shared/bus.h` | C (shared)     | CAN IDs, packed frames, scaling, node/param IDs                 |
| `SensorNode/`  | Arduino        | NODE A: VR speed + GPS + CAN broadcast + config-in              |
| `MotorNode/`   | Arduino        | NODE B: CAN listen → SimpleFOC BLDC + status + config-in        |
| `EngineNode/`  | Arduino        | Engine: analog senders + RPM → CAN broadcast + config-in        |
| `display/`     | ESP-IDF + LVGL | Cluster + settings + calibration UI + SD logging + WiFi offload |

Board packages: _Arduino ESP32 Boards_ (Nano ESP32) and _esp32 by Espressif_ (WROOM);
**Simple FOC** + **TinyGPSPlus** libraries; ESP-IDF 5.x + esp-bsp/LVGL for the display.

> **Requires arduino-esp32 core ≥ 3.0** — the nodes use the built-in TWAI driver
> (`driver/twai.h`) and `digitalPinToGPIONumber()` for the Nano ESP32 pin→GPIO mapping,
> both of which are only present in core 3.x. The GPS library is "TinyGPSPlus" (Mikal Hart);
> its header is included as `#include <TinyGPS++.h>`.

---

## 5. Power

12 V vehicle → each node has its own protection + regulation (see component docs). Common ground /
differential CAN tolerates ground offset. Global rules in
[component-04-can-bus-power.md](component-04-can-bus-power.md).

---

## 6. Calibration constants (persisted per node in NVS)

| Constant                  | Node   | Meaning                   |
| ------------------------- | ------ | ------------------------- |
| K_sensor                  | NODE A | VR Hz per mph             |
| K_cable                   | NODE B | motor RPM per mph         |
| pole_pairs, PID P/I, Vlim | NODE B | motor tuning              |
| sender curves             | Engine | ADC→engineering-unit maps |

All settable from the display **Calibration** page via 0x500/0x501.

---

## 7. Build phases

1. **Protocol** — `shared/bus.h`.
2. **NODE A** — VR + GPS + CAN.
3. **NODE B** — CAN + motor (migrate from I2C).
4. **Engine node** — first sensor node (template for future nodes).
5. **Display** — CAN RX + LVGL cluster.
6. **Display** — settings + calibration pages (0x500/0x501).
7. **Logging** — SD + RTC + logger task + offload.
8. **Integration** — CAN analyzer, 2 m harness, end-to-end + failsafe.

---

## 8. Project-wide BOM summary

Roll-up of the per-component BOMs (see each doc for detail & part numbers).

| Category | Items                                                                                                                                                                |
| -------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Boards   | 1× Arduino Nano ESP32 (NODE A), 1× ESP32-WROOM-32 (NODE B), 1× Arduino Nano ESP32 (Engine), 1× Waveshare ESP32-P4 3.4" display; +1 Nano ESP32 per future sensor node |
| Bus      | 1× SN65HVD230 per node, 2× 120 Ω terminators, twisted-pair harness, connectors                                                                                       |
| Motor    | BLDC motor (B0FK9PZ6DY), L6234 driver, motor-to-cable coupling                                                                                                       |
| Sensing  | MAX9926 VR conditioner, GPS module, engine senders/dividers, tach conditioner                                                                                        |
| Power    | Per-node 12→5 V buck, fuses, TVS, reverse-polarity FET, bulk caps                                                                                                    |
| Logging  | High-endurance microSD, RTC coin cell, hold-up cap                                                                                                                   |
| Misc     | Enclosures, shielded cable, pull-ups/resistors, clamp diodes                                                                                                         |

---

## 9. Scope

**In:** firmware for all nodes, CAN protocol, display UI (cluster/settings/calibration),
logging, calibration, failsafe, per-node power/protection, BOMs.
**Out:** PCB layout, mechanical coupling/gearbox design, enclosure/waterproofing detail,
vehicle ABS tap procedure specifics.
