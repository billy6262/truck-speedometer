# Component 05 — Display & Data Logging

The dash HMI and central logger. Receives all CAN frames, renders a gauge cluster, provides
settings + calibration touch pages, and logs everything to microSD.

Board: **Waveshare ESP32-P4-WIFI6-Touch-LCD-3.4C** (800×800 round IPS, cap touch, SDIO TF slot,
RTC battery header, dual mic, ESP32-P4 + ESP32-C6 WiFi6/BLE). Toolchain: **ESP-IDF 5.x + LVGL**.

---

## 1. Responsibilities

- CAN RX (TWAI) of all frames → in-memory model; per-source stale detection.
- LVGL UI: **Cluster**, **Settings**, **Calibration**, **Logs** pages.
- Broadcast `0x500` config from Calibration; consume `0x501` acks.
- Sync RTC from `0x101` GPS time; log to microSD in 3 formats; WiFi + SD offload.

## 2. UI pages

- **Cluster:** central speed arc (wheel; GPS readout), RPM arc, digital coolant/oil P/oil T/volts,
  fuel bar, perimeter warning icons (oil, temp, charge, check-engine), REC + free-space indicators.
  Stale channels greyed.
- **Settings:** units (mph/km/h, °F/°C), brightness, warning thresholds, speed source (wheel/GPS),
  node visibility, log per-format enable + rate, rotation policy, WiFi mode/creds.
- **Calibration:** per-node wizards → broadcast `0x500`, confirm on `0x501`:
  - NODE A: "drive at GPS X → set K_sensor".
  - NODE B: manual-RPM spin → set K_cable; set pole_pairs, PID.
  - Engine: sender-curve point capture.
- **Logs:** list sessions (date/size), delete, **safe-eject** (flush+close), WiFi/AP toggle.

## 3. Data logging

| File       | Content                      | Rate     | Purpose         |
| ---------- | ---------------------------- | -------- | --------------- |
| `*.canlog` | raw `{ts_us,id,dlc,data[8]}` | bus rate | debug/fidelity  |
| `*.bin`    | packed model + timestamp     | ~100 Hz  | compact primary |
| `*.csv`    | decoded columns              | ~10 Hz   | Excel/human     |

- **Logger task** (FreeRTOS) consumes a queue fed by CAN-RX; double-buffered in PSRAM;
  periodic flush by time/size; auto new file-set per power-on session (dir per date).
- **Timestamps:** RTC synced to GPS UTC (`0x101`) + monotonic `uptime_us` per record.
- **Offload:** HTTP file browser via C6 WiFi (SoftAP/station) + FAT32/exFAT SD pull.
- **Power-loss safety:** frequent fsync, append mode, ignition-off/bus-quiet → close+flush,
  hold-up cap for graceful close, "safe to remove" indicator, rotation/delete-oldest.

## 4. Firmware structure (`display/`)

```
display/
  CMakeLists.txt, sdkconfig.defaults
  main/
    main.c              app init, tasks
    can_rx.c/.h         TWAI init + RX → model + log queue
    model.c/.h          shared telemetry model + stale logic
    logger.c/.h         SD/RTC + 3-sink logger task
    httpd_files.c/.h    WiFi file browser/offload
    ui/                 LVGL: cluster, settings, calibration, logs pages
  components/           esp-bsp / lvgl_port (Waveshare BSP)
```

Config frames + `paramId`s come from `shared/bus.h` (mirrored C struct).

## 5. Bill of materials

| Qty | Item                 | Part / spec                                         | Notes               |
| --- | -------------------- | --------------------------------------------------- | ------------------- |
| 1   | Display board        | Waveshare ESP32-P4-WIFI6-Touch-LCD-3.4C             | HMI + logger        |
| 1   | CAN transceiver      | SN65HVD230 breakout                                 | to free header GPIO |
| 1   | microSD              | high-endurance/industrial, ≥32 GB (exFAT if >32 GB) | logging             |
| 1   | RTC coin cell        | CR1220/CR2032 per header                            | timekeeping         |
| 1   | Hold-up cap          | supercap / large cap on 5 V                         | safe SD close       |
| 1   | Buck 12→5 V          | ≥2 A (display draw)                                 | power               |
| 1   | Fuse + TVS + rev-pol | per power rules                                     | protection          |
| 1   | Enclosure/bezel      | dash-mount, round                                   | mounting            |
| —   | Antenna              | WiFi (if offload used)                              | optional            |

## 6. Verification

1. CAN RX renders live values; unplug a node → its fields grey/`--`.
2. Calibration round-trip: `0x500` write reflected on target node + persisted; `0x501` ack shown.
3. Logging: three files grow; timestamps sane after GPS sync; storage indicator correct.
4. Power-loss: cut power mid-log → files intact after remount (hold-up + fsync).
5. Offload: WiFi download works; SD reads on PC; `.bin` converts to CSV.

## 7. Risks / notes

- P4 40-pin header labeling varies by revision; confirm free GPIO from Waveshare wiki.
- C6 WiFi has quirks (boot/OTA) — SD pull is the reliable offload fallback.
- Arduino support for P4 immature → ESP-IDF + LVGL is the path.
