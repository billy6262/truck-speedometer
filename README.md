# Crown Vic Digital Speedometer System

Multi-node ESP32 system for a 2007 Ford Crown Victoria. A round **digital speedometer**
(ESP32-P4 touch display) reads speed from its own **GPS** and a **wheel-speed node**, shows
engine data and warning lights received over a **CAN backbone**, and logs everything to microSD.

## Start here

- **[docs/00-MASTER-PLAN.md](docs/00-MASTER-PLAN.md)** — architecture, phases, project BOM.
- **[docs/protocol-can-v2.md](docs/protocol-can-v2.md)** — CAN IDs, frames, services, descriptors.

## Component docs (each with a BOM)

| #   | Component                    | Doc                                                                                |
| --- | ---------------------------- | ---------------------------------------------------------------------------------- |
| 1   | Wheel-speed node (NODE A)    | [docs/component-01-sensor-hub-node.md](docs/component-01-sensor-hub-node.md)       |
| 3   | Engine sensor node           | [docs/component-03-engine-sensor-node.md](docs/component-03-engine-sensor-node.md) |
| 4   | CAN bus & power distribution | [docs/component-04-can-bus-power.md](docs/component-04-can-bus-power.md)           |
| 5   | Digital speedometer          | [docs/component-05-speedometer.md](docs/component-05-speedometer.md)               |

Component 2 (motor-driven cable speedometer) is retired.

## Firmware

| Path                                                   | Toolchain      | Role                                         |
| ------------------------------------------------------ | -------------- | -------------------------------------------- |
| [shared/bus.h](shared/bus.h)                           | C (canonical)  | CAN protocol v2 definitions                  |
| [shared/node_svc.h](shared/node_svc.h)                 | C / Arduino    | Node-side services, config and data framing  |
| [SensorNode/SensorNode.ino](SensorNode/SensorNode.ino) | Arduino        | NODE A: VR wheel speed → CAN                 |
| [EngineNode/EngineNode.ino](EngineNode/EngineNode.ino) | Arduino        | Engine senders + RPM → CAN (node template)   |
| [FuelNode/FuelNode.ino](FuelNode/FuelNode.ino)         | Arduino        | Fuel / battery node (**stub**)               |
| [display/](display/README.md)                          | ESP-IDF + LVGL | Speedometer: GPS, dash, widgets, meters, logging |

> Each Arduino sketch folder carries a **copy** of the shared headers (Arduino IDE only compiles
> headers inside the sketch folder). Keep them in sync with `shared/`. The display includes
> `shared/` directly via its CMake include path.

## Status

**All firmware is on protocol v2, written but not yet run on hardware.** The protocol, both sensor
nodes and the speedometer's logic pass PC tests (`sh shared/test/run.sh`); the nodes compile for the
Nano ESP32. The speedometer has not been built in full (see [display/README.md](display/README.md)
for what is checked and what is stubbed), and the fuel node is a stub. v1 and v2 devices can't talk
to each other. The pre-rework snapshot is git commit `d413b03`.
