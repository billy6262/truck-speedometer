# Project TODO / Roadmap

Backlog of enhancements beyond the current build. Grouped by priority.

## GPS time refinements (on the existing 0x101 frame)

The GPS→0x101→display path already works (NODE A `broadcastTime()` → `can_bus.c` → `model.utc`).

- [ ] Set the P4 hardware RTC from 0x101 (`settimeofday()`), not just the model — survives GPS dropouts via the coin-cell.
- [ ] Timezone / DST + 12/24h setting: GPS time is UTC; convert for the cluster, keep logs in UTC.
- [ ] Key RTC set on `time_valid` (date/time) rather than position fix, so the clock appears sooner.

## High value

- [ ] Odometer + trip meters. Integrate wheel speed → persist total miles to NVS; resettable Trip A/B.
- [ ] Speed-source failover. On `FLAG_SIGNAL_LOST` (VR lost), fall back to GPS speed for the needle + flag it.
- [ ] GPS auto-calibration. Cross-check wheel vs GPS at steady cruise to refine `K_sensor` / warn on divergence.
- [ ] Diagnostics / bus-health page. Per-node last-seen, TWAI error counters, bus-off events, frame rates.

## Medium value

- [ ] GPS position on the bus — new frame 0x102 (lat/lon/heading/alt) so the logger can produce a GPX track.
- [ ] Shift light / RPM redline indicator + configurable warning buzzer/haptic.
- [ ] Night dimming — auto-dim backlight from headlight/illumination input or ambient sensor.
- [ ] Engine-hour meter + min/max peak recording (max speed, max coolant, min oil pressure).
- [ ] Indicator inputs — turn signals, high-beam, brake, check-engine (wired to a node or indicator node).

## Nice to have

- [ ] OTA updates over WiFi (note P4/C6 WiFi quirks; keep USB flashing as fallback).
- [ ] Startup self-test / splash verifying each node answered on the bus.
- [ ] Settings backup/restore to SD + graceful "no SD card" handling.

## Display firmware TODO(BSP)

- [ ] Confirm CAN GPIO pins (`DISPLAY_CAN_TX_GPIO` / `DISPLAY_CAN_RX_GPIO`) from the Waveshare wiki.
- [ ] Implement `logger.c::sd_mount()` (SDIO) via the Waveshare BSP.
- [ ] Panel/touch/LVGL bring-up in `ui.c::ui_start()`.
- [ ] Flesh out Settings / Calibration / Logs pages + round-cluster layout.
- [ ] WiFi HTTP file-browser for log offload.

## Hardware to verify

- [ ] Motor pole-pair count (Hall transitions/rev ÷ 6).
- [ ] Mechanical coupling / gear ratio motor ↔ speedometer cable.
- [ ] Real sender curves for coolant/oil P/oil T (replace placeholder linear fits in EngineNode).
