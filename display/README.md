# Speedometer firmware (ESP32-P4)

ESP-IDF + LVGL project for the Waveshare **ESP32-P4-WIFI6-Touch-LCD-3.4C**. What it should do is in
[component-05-speedometer.md](../docs/component-05-speedometer.md).

> **State:** complete enough to build and bring up, **not yet built in full or run on hardware.**
> The logic (`main/core`) is tested on a PC. Everything else was compile-checked against the ESP-IDF
> 5.5 headers for the P4, with stand-ins for LVGL, the board package and the codec driver.

## Build

Needs ESP-IDF 5.5. The old TWAI driver it uses is deprecated in later versions.

```
idf.py set-target esp32p4
idf.py build flash monitor
```

PC tests (gcc/g++), from the repository root: `sh shared/test/run.sh`

## Layout

| Folder | Content |
| ------ | ------- |
| `main/core` | all logic, no hardware: `devices` (CAN devices, services, config, CAN light), `app` (speed, meters, warnings, alarm, lighting, widgets, calibration, power), `gps` (UBX), `settings`, `log_format`, `veml7700.h` |
| `main/hw` | pins (`board.h`), CAN, GPS UART, inputs/outputs, light sensor, NVS |
| `main/log` | SD logger |
| `main/audio` | alarm tones through the ES8311 |
| `main/ui` | LVGL: dash, pages, menu |
| `main/net` | WiFi offload (stub) |
| `test` | PC tests of `main/core` |

`main.c` runs the core every 10 ms under one lock. Meters have their own NVS partition
(`partitions.csv`), which is never erased automatically.

## Before the first power-up

1. **Pins (`main/hw/board.h`) are unverified.** They come from a third-party reading of the board's
   schematic. Check them against Waveshare's schematic and find the 5 V / 3V3 / GND header pins with a
   meter. The header is **not** Raspberry Pi compatible (pin 4 is a GPIO).
2. `PIN_PWR_HOLD` and `PIN_HL_OUT` need external pull-downs.
3. On the bench, set `PIN_IGN` and `PIN_ACC` to `GPIO_NUM_NC`: they then read as on.

## Stubs (marked `TODO` in the code)

| Feature | Where |
| ------- | ----- |
| Large speed font (drawn as segments meanwhile) | `ui.c` |
| The five styles share one layout and differ only in color; high-beam symbol is "HI" text | `ui.c`, `dash.c` |
| Widget name, min/max and unit editing | `menu.c` (the stored overrides work) |
| Warning source rebinding, alarm duration, alarm test | `menu.c` |
| Manual `K_sensor`, engine sender curves/trims, tach pulses on the Calibration page | `menu.c` (the CAN side works) |
| Odometer match on the System page | `menu.c` (`app_set_odometer` works) |
| GPS satellite list | `pages.c` |
| Session list, delete, oldest-first cleanup | `menu.c`, `logger.c` |
| WiFi offload and its settings | `net/offload.c` |
| GPS PPS | pin reserved |
