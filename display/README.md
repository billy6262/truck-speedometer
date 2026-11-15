# Display firmware (ESP32-P4) — build notes

ESP-IDF + LVGL project for the Waveshare **ESP32-P4-WIFI6-Touch-LCD-3.4C**. Receives all CAN
frames, renders the gauge cluster, hosts the settings/calibration UI, and logs to microSD.

## Build

```
idf.py set-target esp32p4
idf.py reconfigure     # fetches managed components (LVGL, esp_lvgl_port)
idf.py build flash monitor
```

## What is implemented vs TODO

Implemented:

- `model.[ch]` — thread-safe telemetry model + stale detection + warning thresholds.
- `can_bus.[ch]` — TWAI @ 500 kbps, RX task decodes all frames into the model, feeds the
  logger, and `can_send_config()` broadcasts 0x500 config from the calibration UI.
- `logger.[ch]` — session files (raw `.canlog` + `.bin` + `.csv`), periodic flush, safe close.
- `ui.c` — data path (model → widgets), 20 Hz refresh, calibration action helpers.
- `main.c` — init order.

TODO (board-specific, marked `TODO(BSP)` in code):

1. **CAN pins** `DISPLAY_CAN_TX_GPIO` / `DISPLAY_CAN_RX_GPIO` in `can_bus.h` — confirm free
   GPIO on the 40-pin header from the Waveshare wiki for your revision.
2. **SD mount** in `logger.c::sd_mount()` — wire the SDIO microSD via the BSP.
3. **Panel/touch/LVGL bring-up** in `ui.c::ui_start()` — call the Waveshare BSP display start.
4. **Full pages** — flesh out settings/calibration/logs and the round-cluster layout
   (arcs, gauge positions, warning icons) per `docs/component-05-display-logging.md`.
5. **WiFi offload** — add an `esp_http_server` file browser for `/sdcard` (both offload + SD pull).

`bus.h` is included from the canonical `../../shared/bus.h` (see `main/CMakeLists.txt`).
