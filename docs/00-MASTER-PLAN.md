# Master Plan — Crown Vic Digital Speedometer System

Canonical entry point. A 2007 Ford Crown Victoria gets a **digital speedometer** on the dash
that reads speed from its own **GPS** and from a **wheel-speed node**, shows engine data and
warnings received over a **CAN backbone**, and logs everything to microSD.

> **Rework (v2):** the old display module and the motor/cable node (NODE B) are replaced by a
> single speedometer unit. GPS moves from NODE A onto the speedometer. CAN protocol v2 is a
> clean break from v1. The pre-rework state is preserved in git commit `d413b03`.

---

## 1. System

```mermaid
flowchart LR
    subgraph A["NODE A — Wheel speed (Nano ESP32)"]
      VR["VR wheel sensor + MAX9926"] --> AT[TWAI]
    end
    subgraph E["Engine node (Nano ESP32)"]
      SEND["coolant / oil P / oil T + tach"] --> ET[TWAI]
    end
    subgraph F["Fuel/Aux node (future)"]
      FS["fuel + battery V"] --> FT[TWAI]
    end
    AT -- 0x110 --> BUS(("CAN 500 kbps"))
    ET -- 0x130/0x131 --> BUS
    FT -- 0x140 --> BUS
    BUS <-- "data in · 0x500/0x600 out · 0x580+n/0x680+n in" --> S
    subgraph S["Speedometer (ESP32-P4 3.4in)"]
      GPS["NEO-F10N GPS (UART)"]
      HB["High-beam 12 V input"]
      SD["microSD log"]
    end
```

GPS data stays inside the speedometer — it is never put on the bus.

## 2. Components

| #   | Component                         | Board                   | Doc                                                                      |
| --- | --------------------------------- | ----------------------- | ------------------------------------------------------------------------ |
| 1   | Wheel-speed node — NODE A         | Arduino Nano ESP32      | [component-01-sensor-hub-node.md](component-01-sensor-hub-node.md)       |
| 3   | Engine sensor node                | Arduino Nano ESP32      | [component-03-engine-sensor-node.md](component-03-engine-sensor-node.md) |
| 4   | CAN bus & power distribution      | (harness)               | [component-04-can-bus-power.md](component-04-can-bus-power.md)           |
| 5   | Digital speedometer               | Waveshare ESP32-P4 3.4" | [component-05-speedometer.md](component-05-speedometer.md)               |
| —   | CAN protocol v2                   | —                       | [protocol-can-v2.md](protocol-can-v2.md)                                 |

Component 2 (motor/cable controller) is retired.

## 3. Bus summary

Classic CAN 2.0A, 500 kbps, broadcast/listen. Data IDs encode the source node
(`0x100 + node×0x10 + n`), so the speedometer learns devices by listening. Config on
`0x500` / `0x580+node`; status checks, discovery and "describe your inputs" on `0x600` / `0x680+node`. Node IDs are fixed in firmware, with a hardware-ID (MAC serial) duplicate check.
Full detail: [protocol-can-v2.md](protocol-can-v2.md).

Node IDs: `NODE_A=1`, _(2 reserved for the motor node)_, `ENGINE=3`, `FUEL=4`, `SPEEDO=5`.

## 4. Firmware layout

| Path           | Toolchain      | Role                                                                 |
| -------------- | -------------- | -------------------------------------------------------------------- |
| `shared/bus.h` | C              | protocol v2: IDs, frames, flags, params, service/descriptor types   |
| `shared/pulse_meter.h` | C        | pulse count → frequency (wheel sensor, tach)                         |
| `shared/test/` | C / C++        | PC tests: protocol, and the real sketches on simulated hardware (`run.sh`) |
| `FuelNode/`    | Arduino        | fuel / aux node **stub** (protocol side only)                        |
| `shared/node_svc.h` | C / Arduino | node-side services + config acks from channel and parameter tables   |
| `SensorNode/`  | Arduino        | NODE A: VR wheel speed → 0x110 + services + config                   |
| `EngineNode/`  | Arduino        | engine senders + RPM → 0x130/0x131 + services + config               |
| `display/`     | ESP-IDF + LVGL | speedometer: GPS, speed source, dash, widgets, meters, logging, UI    |

Arduino sketches carry **copies** of the shared headers (Arduino IDE limitation); the display
includes `shared/` directly.

## 5. Calibration constants

| Constant       | Lives on    | Set from                                       |
| -------------- | ----------- | ---------------------------------------------- |
| K_sensor       | NODE A      | speedometer Calibration (manual or GPS auto-cal) |
| sender curves, tach PPR | Engine | speedometer Calibration                 |
| thresholds, widgets, speed source, meters, oil interval | speedometer | Settings (NVS) |

## 6. Build phases

1. **Protocol v2** _(code done, host-tested)_ — rewrite `shared/bus.h`, add `shared/node_svc.h`,
   check against the protocol doc's worked examples (§12) with `shared/test/test_protocol.c`. Each
   sketch gets its copies when it moves to v2 (phases 2–3), so it keeps building until then.
2. **NODE A** _(code done, simulated; not yet on hardware)_ — remove GPS, 0x110 with `vr_hz`, services, channel table.
3. **Engine node** _(code done, simulated; not yet on hardware)_ — new IDs, services, channel table.
4. **Speedometer bring-up** _(code written; needs the board)_ — BSP (LCD/touch/SD), CAN pins, TWAI v2 RX, device registry + CAN light, service client.
5. **GPS** _(code done, parser tested; needs the module)_ — UART/UBX driver, F10N config (10 Hz, L5), RTC sync.
6. **Core logic** _(code done, tested on a PC)_ — channel registry, speed source + failover, meters + oil change, warnings, high-beam input, settings/NVS.
7. **UI** _(first version; stubs listed in display/README.md)_ — dash, widgets, settings, trips, devices, calibration, logs.
8. **Logging** _(code written, formats tested; needs the card)_ — new sinks (GPS raw/decoded, GPX, meters), power-fail close.
9. **WiFi offload** _(stub)_ — HTTP file browser.
10. **Integration** — bench harness with both nodes, failover/timeout/power-cut tests, in-car GPS test.

## 7. Project BOM summary

| Category | Items                                                                                         |
| -------- | --------------------------------------------------------------------------------------------- |
| Boards   | Nano ESP32 ×2 (NODE A, Engine), Waveshare ESP32-P4 3.4" ×1; +1 Nano ESP32 per future node      |
| GPS      | SparkFun NEO-F10N SMA breakout, active L1/L5 antenna, ground plate                            |
| Bus      | SN65HVD230 per node, 2× 120 Ω, twisted-pair harness, connectors                               |
| Sensing  | MAX9926 VR conditioner, engine senders/dividers, tach conditioner, high-beam divider + zener  |
| Power    | per-node 12→5 V buck, fuses, TVS, reverse-polarity FET, bulk caps, speedometer hold-up cap    |
| Logging  | high-endurance microSD, RTC coin cell                                                         |

## 8. Scope

**In:** firmware for all nodes, CAN protocol v2, speedometer UI/logic/logging, calibration,
per-node power/protection, BOMs.
**Out:** PCB layout, enclosure/bezel design, turn signals (separate vehicle system), vehicle ABS
tap procedure specifics.
