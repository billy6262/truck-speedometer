# Crown Vic Digital Gauge & Speedometer System

Multi-node ESP32 system for a 2007 Ford Crown Victoria: reads wheel speed + GPS + engine
sensors over a **CAN backbone**, drives an old-fashioned mechanical **speedometer cable** via a
BLDC motor, and shows everything on a round **touch display** that logs to microSD.

## Start here

- **[docs/00-MASTER-PLAN.md](docs/00-MASTER-PLAN.md)** — architecture, CAN map, phases, project BOM.

## Component docs (each with a BOM)

| #   | Component                             | Doc                                                                                |
| --- | ------------------------------------- | ---------------------------------------------------------------------------------- |
| 1   | Sensor/GPS hub (NODE A)               | [docs/component-01-sensor-hub-node.md](docs/component-01-sensor-hub-node.md)       |
| 2   | Speedometer motor controller (NODE B) | [docs/component-02-motor-controller.md](docs/component-02-motor-controller.md)     |
| 3   | Engine sensor node                    | [docs/component-03-engine-sensor-node.md](docs/component-03-engine-sensor-node.md) |
| 4   | CAN bus & power distribution          | [docs/component-04-can-bus-power.md](docs/component-04-can-bus-power.md)           |
| 5   | Display & data logging                | [docs/component-05-display-logging.md](docs/component-05-display-logging.md)       |

## Firmware

| Path                                                   | Toolchain      | Role                                              |
| ------------------------------------------------------ | -------------- | ------------------------------------------------- |
| [shared/bus.h](shared/bus.h)                           | C (canonical)  | CAN IDs, packed frames, scaling, node/param IDs   |
| [SensorNode/SensorNode.ino](SensorNode/SensorNode.ino) | Arduino        | NODE A: VR speed + GPS + CAN                      |
| [MotorNode/MotorNode.ino](MotorNode/MotorNode.ino)     | Arduino        | NODE B: CAN → SimpleFOC BLDC                      |
| [EngineNode/EngineNode.ino](EngineNode/EngineNode.ino) | Arduino        | Engine senders + RPM → CAN (sensor-node template) |
| [display/README.md](display/README.md)                 | ESP-IDF + LVGL | Cluster + settings + calibration + SD logging     |

> Each Arduino sketch folder carries a **copy** of `bus.h` (Arduino IDE only compiles headers
> inside the sketch folder). Keep them in sync with the canonical `shared/bus.h`. The display
> includes `shared/bus.h` directly via its CMake include path.

## Bus

Classic CAN 2.0, **500 kbps**, one SN65HVD230 transceiver per node, 120 Ω at both ends.
Nodes broadcast; consumers listen; config is peer messaging (0x500 cmd / 0x501 ack).

## Libraries

Arduino: **Simple FOC**, **TinyGPSPlus**, built-in TWAI (`driver/twai.h`), Preferences.
Display: ESP-IDF 5.x, LVGL 9, esp_lvgl_port, + Waveshare P4 BSP.

## Status

Firmware for all four nodes is implemented; the display is a working core (CAN RX + model +
logger) with board-specific BSP/LVGL bring-up marked `TODO(BSP)` — see [display/README.md](display/README.md).
The older I2C design in [docs/IMPLEMENTATION.md](docs/IMPLEMENTATION.md) is **superseded**.
