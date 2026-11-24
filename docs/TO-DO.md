# Project TODO / Roadmap

The v2 rework itself is tracked by the build phases in
[00-MASTER-PLAN.md](00-MASTER-PLAN.md). This file holds open decisions, hardware checks and
ideas beyond the rework.

## Open decisions

- [x] Night mode from an ambient light sensor (VEML7700); optional automatic headlights via a
      trigger output to the headlight relay, switching with the dash.
- [x] Controls are touch only — no physical buttons, no CAN button box.
- [x] Headlight kill: separate hard-wired switch, owner-installed; not on the bus.
- [x] CAN protocol v2 specified in full, with test vectors ([spec](protocol-can-v2.md)).
- [x] No overspeed alert.
- [x] Warnings: dark until lit; tap = dismiss for this power-up; long-press + confirm (with
      description) or Notifications page = acknowledge until the condition recurs.
- [x] Critical warnings sound on the board speaker; pattern/duration/repeat configurable.
- [x] Oil-pressure start-up inhibit after engine start (default 10 s, ends early once pressure
      is up; configurable).
- [x] Configurable tach arc; no speed arc; extra pages (All Sensors, Notifications, System,
      GPS, Trips); no driving lockouts.

- [x] Per-node reply IDs, MAC-derived node serial, permanent channel IDs, startup broadcast scan.
- [x] Node IDs fixed in firmware, with hardware-ID duplicate / replacement check.
- [ ] CAN analyzer for bench work (see discussion) + DBC file for protocol v2.
- [x] Nodes on ACC or IGN; speedometer has ACC + IGN sense; device errors only with IGN on.
- [x] New devices auto-added with a notification; non-compliant sources light CAN, acknowledgeable.
- [x] Run time = engine running only.
- [x] Speedometer on battery + ACC wake, power latch, power-loss sense.
- [x] Status checks only on signal loss or user request; startup grace for node boot.

## Hardware to verify

- [ ] Waveshare P4 header: check the proposed pins (`display/main/hw/board.h`) and find 5 V / 3V3 /
      GND with a meter.
- [ ] First full ESP-IDF build of `display/`.
- [ ] Node flash-write pause (assumed ≤ 150 ms) on the bench.
- [ ] Dismissed critical warnings stay off for the whole power-up even if they clear and return:
      confirm that is wanted.
- [ ] NEO-F10N antenna bias voltage (schematic) → pick a 3.3 V-capable active L1/L5 antenna.
- [ ] Antenna location with sky view (dash top / roof) + ground plate.
- [ ] High-beam divider values on the bench across 11–15 V and load-dump.
- [ ] Real sender curves for coolant/oil P/oil T (replace placeholder linear fits in EngineNode).
- [ ] Tach pulses-per-rev for the 4.6 L.
- [ ] Headlight relay: trigger polarity (12 V-fed vs ground-switched coil) and where to tie in.
- [ ] Headlight kill switch position: trigger line only (recommended) or the whole coil feed.
- [x] P4 TWAI bit timing: same 500 kbit/s preset values as the Nano (20 quanta, 80 %); confirm on
      the analyzer during bring-up.
- [ ] Light sensor mounting spot and cable run; tune night/day lux thresholds in the truck.

## Already covered by the v2 plan (from the old backlog)

Odometer + trips, speed-source failover, GPS auto-calibration, diagnostics/bus-health page,
GPS track logging, RTC from GPS + time zone/DST + 12/24 h, settings persistence.

## Later / nice to have

- [ ] Fuel/aux node (fuel %, battery V) — template from the engine node, ID 4.
- [ ] Shift light / RPM redline indicator; warning buzzer.
- [ ] Min/max peak recording (max speed, max coolant, min oil pressure).
- [ ] OTA updates over WiFi (USB flashing stays as fallback).
- [ ] Startup splash/self-test showing each known node answering.
- [ ] Settings backup/restore to SD; graceful "no SD card" handling.
