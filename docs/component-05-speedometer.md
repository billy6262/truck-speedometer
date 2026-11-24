# Component 05 — Digital Speedometer (display + GPS + logger)

Replaces the old display module **and** the motor/cable node (NODE B). One unit that shows
speed, warning lights, a high-beam indicator and three configurable widgets; owns the GPS; reads
every CAN device; logs everything to microSD.

Board: **Waveshare ESP32-P4-WIFI6-Touch-LCD-3.4C** (800×800 round IPS, cap touch, SDIO TF slot,
RTC battery header, ESP32-C6 WiFi). Toolchain: **ESP-IDF 5.x + LVGL 9**. Firmware lives in
`display/`. Protocol: [protocol-can-v2.md](protocol-can-v2.md).

---

## 1. Responsibilities

- **Speed:** local GPS + NODE A wheel speed → configurable primary/fallback → big readout.
- **CAN:** receive all data frames; learn & persist the device list; per-device timeouts →
  **CAN** light; on-demand status checks; query channel descriptors; send calibration config.
- **Inputs:** high-beam 12 V input, ambient light sensor (local).
- **Night mode + automatic headlights:** light sensor switches the dash to night; optionally
  drives a trigger output to the headlight relay at the same moment (§8.6).
- **Meters:** Trip A, Trip B, Oil Change, Current Trip, Total (odometer); run time (session +
  total); oil-change interval by distance and/or time.
- **UI:** dash, settings, widgets, trips, calibration, devices/diagnostics, logs.
- **Logging:** raw CAN, raw GPS (UBX), decoded binary + CSV, GPX track, meters, high beam.
- **Time:** sets the P4 RTC from GPS UTC; logs in UTC, displays local time.
- GPS data is **never** transmitted on CAN.

## 2. Hardware

### 2.1 GPS — SparkFun GNSS L1/L5 Breakout NEO-F10N, SMA (GPS-24114)

- u-blox **NEO-F10N**, dual-band **L1/L5** (GPS, Galileo, BeiDou) — better multipath
  rejection near metal than L1-only M10. UART only (UBX + NMEA), default **38400 8N1**.
- Up to 20 Hz single-constellation; plan **10 Hz multi-constellation** using `UBX-NAV-PVT`.
- Board prep: **cut `USB-TX` and `USB-RX` jumpers** (on-board CH340 shares the UART). Keep the
  USB-C port for u-center configuration/firmware on the bench.
- Power from the speedometer's **5 V** rail into the board's 5 V pin (on-board 3.3 V LDO; ≤ 6 V).
  Logic is 3.3 V — direct to P4 GPIO.
- Optional wires: `RST` (to a GPIO, lets firmware hard-reset the module), `PPS` (to a GPIO for
  precise time stamping — nice to have).
- Firmware configures at boot (RAM + BBR, idempotent): 115200 baud, UBX-only output,
  `NAV-PVT` + `NAV-SAT` at 10 Hz, **automotive dynamic model**, **L5 enabled + L5 health
  override** (L5 is disabled by default on the F10N).

### 2.2 Antenna

- **Active L1/L5** multi-band antenna, SMA. A unit mounted **under** the metal dash needs the
  antenna **remote**, with sky view: top of dash under the windshield, or roof/rear deck.
- Multi-band patch antennas need a **ground plane** — use a ground plate (SparkFun GPS-17519)
  or mount on a flat steel surface.
- ⚠ The SparkFun docs don't state the antenna bias voltage. Verify on the schematic before
  buying, and pick an antenna rated to run at **3.3 V**.

### 2.3 High-beam input (12 V protected)

```
HB 12V ──[1 kΩ]──┬──[33 kΩ]──┬──────────── GPIO (HB_IN)
  (series        │           │
   limiter)     TVS        [10 kΩ]  [3.3 V zener]  [100 nF]
                 │           │         │              │
GND ─────────────┴───────────┴─────────┴──────────────┘
```

- 33 k / 10 k: 12.0 V → 2.79 V, 14.4 V → 3.35 V (zener clamps), load dump clamped by zener +
  TVS. 100 nF + firmware debounce (~50 ms). Values are starting points — verify on the bench.
- Shown as a **blue high-beam indicator** and logged.

### 2.4 Power: constant battery + ACC wake

The speedometer is fed **constant battery 12 V**; **ACC 12 V** is the wake signal.

```
BATT 12V ─[FUSE]─[Rev-Pol]─[TVS]─┬─[load switch / latch]─[Buck 12→5V, low Iq]─ 5V ─ P4, GPS, CAN xcvr
                                 └─[divider + zener]─ GPIO BATT_SENSE   (power-loss sense)
ACC 12V  ─[divider + zener]──────┬─ GPIO ACC_SENSE
                                 └─[diode]─ latch ON input
IGN 12V  ─[divider + zener]──────┬─ GPIO IGN_SENSE    (gates CAN device errors)
                                 └─[diode]─ latch ON input
P4 GPIO PWR_HOLD ────────────────── latch HOLD input
```

- **Power latch (recommended over deep sleep):** ACC rising turns the load switch on; firmware
  asserts `PWR_HOLD` to keep itself powered; after shutdown it releases `PWR_HOLD` and the unit
  draws ~0 (switch leakage only). The P4 board (C6, LCD, LDOs) would draw too much in deep sleep
  to sit on the battery for weeks.
- **ACC off → shutdown sequence:** debounce **5 s** (Ford drops ACC while cranking, so a short
  ACC loss must not shut down), then: save meters → flush/close logs → backlight off → release
  `PWR_HOLD`. ACC returning during the sequence aborts it.
- **Power-loss sense (`BATT_SENSE`):** battery input falling below ~9 V (battery disconnect,
  severe dip) triggers an **emergency save** — meters + flush — riding on the **hold-up cap**.
- The GPS backup cell keeps hot starts (< 2 s) across shutdowns; the P4 RTC cell keeps time.
- SN65HVD230 CAN transceiver on two free header GPIO.
- 12 → 5 V buck ≥ 2 A with low quiescent current, fuse, TVS, reverse-polarity FET.

### 2.5 Ambient light sensor

- **VEML7700** (I2C, 0.0036–120 000 lux, 3.3 V) on a small breakout (e.g. Adafruit 4162),
  read at 10 Hz with auto gain/integration time.
- **Location:** the unit sits under the metal dash, so the sensor is **remote**: top of the
  dash facing up through the windshield, where it sees sky light but not the dash's own glow
  or direct headlight glare from behind. Can share the mounting area with the GPS antenna.
- **Wiring:** own I2C port on two header GPIO (not the on-board touch/codec bus), 4-core
  shielded cable ≤ 1 m, 4.7 kΩ pull-ups at the P4 end. A longer run needs an I2C bus extender
  (e.g. P82B715) or an analog sensor into an ADC pin instead.
- Sensor missing or not answering → notification + System Status shows the fault (see §8.6
  for what lighting does then).

### 2.6 Headlight relay trigger output

```
                      ┌────────── headlight switch (stock) ──[diode]──┐
12 V (fused) ─────────┤                                               ├── relay coil (86) ── coil (85) ── GND
                      └── P4 GPIO HL_OUT → protected high-side switch ─[diode]──┘
```

- A **protected high-side switch** (e.g. Infineon BTS4140N or ST VN5E160, logic-level input,
  built-in current limit, thermal shutdown and inductive clamp) supplies 12 V to the
  headlight relay coil, **diode-OR'd** with the stock headlight switch feed. The dash can turn
  the lights on, but the stock switch always works on its own and the dash can never turn off
  lights the switch turned on.
- If the relay is **ground-triggered** instead, use a protected low-side switch (e.g. BSP75N
  or VNLD5090) sinking the coil's ground side. ⚠ Confirm the relay trigger polarity on the
  truck before building.
- Add a flyback diode across the coil if the relay doesn't have one.
- GPIO idles low at boot → output off until firmware decides (§8.6).
- **Headlight kill switch:** a separate hard-wired switch, installed by the owner and not part of
  this unit. To kill only the automatic lights, put it in the trigger line between the high-side
  switch and its OR diode: it then works even if the dash has failed, and the stock switch is
  unaffected. (In the shared coil feed it would kill the stock switch's headlights too.) The dash
  can't see it, so its displayed and logged headlight state is what it **commanded**.

### 2.7 Pin plan (to confirm against the Waveshare wiki for the board revision)

| Function        | Pins           | Notes                             |
| --------------- | -------------- | --------------------------------- |
| CAN TX / RX     | header GPIO ×2 | TWAI                              |
| GPS UART TX/RX  | header GPIO ×2 | dedicated UART                    |
| GPS RST         | header GPIO    | optional                          |
| GPS PPS         | header GPIO    | optional                          |
| High-beam in    | header GPIO    | divider + zener                   |
| ACC sense       | header GPIO    | divider + zener                   |
| IGN sense       | header GPIO    | divider + zener                   |
| BATT sense      | header GPIO    | divider + zener (power loss)      |
| PWR_HOLD        | header GPIO    | power latch hold output           |
| Light sensor    | header GPIO ×2 | I2C SDA/SCL, own port (VEML7700)  |
| HL_OUT          | header GPIO    | headlight relay trigger (via high-side switch) |
| SD, LCD, touch  | on-board       | via Waveshare BSP                 |

## 3. Speed source

Settings: **Primary** = GPS | Wheel. **Fallback** = the other | None.

| Source | Considered **valid** when                                                                                  |
| ------ | --------------------------------------------------------------------------------------------------------- |
| GPS    | 3D fix, sats ≥ N (default 6), speed accuracy `sAcc` ≤ threshold (default 1 mph), PVT age < 300 ms          |
| Wheel  | 0x110 age < NODE A timeout **and** not (`SIGNAL_LOST` while GPS says > 5 mph)                               |

- A VR sensor produces no pulses at a standstill, so "signal lost at 0 mph" is **not** a fault
  unless GPS shows the vehicle moving.
- Primary invalid → switch to fallback (notification + log, §8.1). Primary valid again for
  **2 s** continuously → switch back automatically (hysteresis prevents flapping).
- Both invalid → `--` and a source warning.
- Units: mph / km/h (setting).

## 4. Meters (persisted)

| Meter        | Reset           | Notes                                    |
| ------------ | --------------- | ---------------------------------------- |
| Trip A       | manual          |                                          |
| Trip B       | manual          |                                          |
| Oil Change   | manual          | distance + run time since last change    |
| Current Trip | each power-on   | distance + run time this session         |
| Total        | never (settable once to match the vehicle odometer, with confirm) | odometer |
| Run time     | session + total | **engine running only**                  |

- Distance integrates the **active** speed source.
- **Run time** counts only while the engine runs: engine-node RPM > 400 for ≥ 2 s. No engine
  node (or its data stale) → run time does not accrue. Oil-change "time" uses this run time.
- Stored in a dedicated NVS partition; written every **0.1 mi or 60 s** (whichever first), at
  ACC-off shutdown, and on power loss. Wear is well within flash life with a 24 KB+ partition.

### 4.1 Oil-change reminder

- Mode: **Distance**, **Time**, or **Both**; each interval configurable (e.g. 5,000 mi / 150 h).
- Light comes on when **any enabled** interval is reached.
- Dash/oil widget shows only the enabled counters ("1,240 mi left", "38 h left", or both).

## 5. Warnings (bottom row) + high beam

| Light       | Level    | Source                                                    | Alarm default |
| ----------- | -------- | --------------------------------------------------------- | ------------- |
| OIL PRESS   | critical | oil pressure < threshold **while engine running**, after the start-up inhibit (§5.0) | on |
| COOLANT     | critical | coolant > threshold                                       | on            |
| OIL TEMP    | critical | oil temp > threshold                                      | on            |
| BATT        | caution  | battery < threshold (when a fuel/aux node exists)         | off           |
| FUEL        | caution  | fuel < threshold (when a fuel/aux node exists)            | off           |
| OIL CHANGE  | caution  | §4.1                                                      | off           |
| **CAN**     | caution  | device or frame missing (IGN on), failed sensor on an enabled warning, bus-off, duplicate ID, non-compliant source | off |
| High beam   | info     | local input — blue telltale at the top, not in the row    | —             |

- Colors follow standard telltale convention: critical **red**, caution **amber**, high beam
  **blue**. Lights are **dark until illuminated** — nothing is drawn while off.
- Warnings bind to `(node, channel_id)` with editable thresholds, defaulting to the engine
  node channels. A warning whose channel is stale or reports "not available" doesn't fire; the
  CAN light covers both (protocol §6.5).
- Oil pressure is gated on engine running (RPM > 400 for ≥ 2 s) so key-on/engine-off doesn't
  alarm. Lights for devices never seen are not shown.

### 5.0 Oil-pressure start-up inhibit

Right after the engine starts, oil pressure takes a few seconds to build. To stop that from
setting off a false alarm, the OIL PRESS warning is held off for a short window after each
engine start.

- **Starts** when the engine-running condition first becomes true (RPM > 400 for ≥ 2 s).
- **Ends** when the inhibit time runs out, or early as soon as oil pressure rises above the
  threshold (if "end early" is on), whichever comes first. From then on the warning works
  normally.
- **During the window** neither the light nor the alarm fires; nothing is logged as a warning.
- **Stall / restart:** if the engine stops (RPM ≤ 400 for ≥ 2 s), the inhibit re-arms and runs
  again on the next start.
- **Safety net:** if pressure never rises above the threshold by the end of the window, the
  warning fires immediately at the end of it (no further delay).
- Only affects OIL PRESS; coolant / oil temp are not inhibited.

| Setting (Settings → Warnings → Oil Press) | Options / default                    |
| ----------------------------------------- | ------------------------------------ |
| Start-up inhibit                          | on / off — default **on**            |
| Inhibit time                              | 0–30 s, 1 s steps — default **10 s** |
| End early when pressure is up             | on / off — default **on**            |

The start of the window and how it ended (timed out / pressure up) are logged as events, so the
real pressure build-up time can be read from the log and the inhibit time tuned to suit.

### 5.1 Dismiss vs acknowledge

| Action | How | Effect |
| ------ | --- | ------ |
| **Dismiss** | tap the light | Light hidden and alarm silenced **for this power-up only**. Still listed as active on the Notifications page. Returns at next power-on if the condition is still true. |
| **Acknowledge** | long-press the light → confirmation dialog, or the Notifications page | Light stays off **across power cycles for this occurrence**. If the condition clears and later comes back, it lights again. |

- The confirmation dialog shows the warning's **full text description**, e.g. *"Low oil
  pressure — ENGINE (3) Oil Press reads 48 kPa, threshold 70 kPa. Acknowledge? This light stays
  off until the condition clears and returns."*
- Every lit / dismissed / acknowledged / cleared event is logged with a timestamp.

### 5.2 Audible alarm

Uses the board's own audio: **ES8311 codec + amplifier → PH2.0 speaker header, 8 Ω 2 W
speaker (included with the board)**. Tones are generated in firmware — no audio files needed.

Configurable **per warning** (Settings → Warnings):

| Setting  | Options                                                                   |
| -------- | ------------------------------------------------------------------------- |
| Alarm    | on / off (default on for critical)                                        |
| Pattern  | single beep, double beep, triple beep, continuous tone, pulsing, rising sweep |
| Duration | once, N seconds, until dismissed                                          |
| Repeat   | none, or re-sound every N minutes while active and not dismissed          |

Global: master volume, alarm test button. Dismissing or acknowledging silences it.

## 6. Widgets (3 slots)

Configured on the **Widgets** settings page:

| Field        | Options                                                                            |
| ------------ | ---------------------------------------------------------------------------------- |
| Output       | any CAN channel (from descriptors) or local channel (below)                         |
| Style        | Number, Arc gauge, Bar, Symbol (on/off icon)                                       |
| Name         | text                                                                               |
| Min / Max    | numbers                                                                            |
| Unit         | type (for metric/imperial conversion) + label text                                 |

**Local channels:** GPS speed, sats, fix, lat, lon, altitude, heading, HDOP; wheel speed;
active speed source; high beam; Trip A/B/Oil/Current/Total; run time (session/total);
oil-change remaining (distance/time).

**Defaults vs overrides:** CAN-channel widget fields default to the parent node's descriptor
(`CHANNEL_DESC`). Any field the user edits is stored as an **override** in NVS (per-field
override mask). **Restore device defaults** clears the overrides and re-queries the node.

**Binding:** a widget stores `(node_id, channel_id)` plus the channel name. If the node no
longer reports that channel ID, or the name changed, the widget shows **"?"** and asks the user
to re-select. Replacing a node with the same firmware keeps all widget bindings.

## 7. CAN devices & diagnostics

- Device list in NVS: node id, name, hardware serial (MAC), last `desc_crc`, timeout (default
  from descriptors, override per device), cached descriptors, last acked value of each parameter.
- **Calibration restore:** a replaced or re-flashed node can be sent its stored parameters from
  the Devices page (user confirms; never automatic).
- **Discovery:** passive (any data frame) plus one broadcast `NODE_INFO` scan when the startup
  grace ends — see [protocol-can-v2.md](protocol-can-v2.md) §6.
- **Hardware-ID check:** new serial on a known node ID → "ENGINE (3) replaced" notification.
  Two serials on one node ID → **Duplicate node ID** → CAN light, both serials on the Devices
  page (fix by re-flashing; acknowledging hides it until the next power-up).
- **Nodes may run on ACC or IGN.** Device-missing errors are shown **only while IGN is on**.
  With key in ACC, missing nodes are expected and nothing lights.
- **Startup grace:** after IGN turns on, device timeouts are not armed for **8 s**
  (configurable) so nodes can boot. A device that hasn't appeared by then → CAN light.
- **Cranking:** ACC drops while the engine cranks, so ACC-powered nodes reboot with IGN on. Device
  timeouts pause while ACC is off and re-arm one startup grace after it returns.
- **Partial loss:** one frame of a device missing while others still arrive also lights CAN, so a
  lost oil-pressure frame can't go unnoticed.
- **New devices are added automatically** and announced with a notification
  ("New device: ENGINE (3)"), shown on the dash and logged.
- **Non-compliant device:** traffic in a node's data-ID range from a source that doesn't answer
  `NODE_INFO` (after retries), or traffic on IDs outside the protocol map → **CAN light**, and
  the source appears on the Devices page as "Unknown (0x1A3)". The user can **Acknowledge** it:
  the light clears and the acknowledgement is saved, so it stays clear across power cycles. A
  different unknown source lights it again. Raw frames are always logged.
- **Status checks run only** (a) automatically when a device's signal is lost, and (b) when the
  user taps **Status check**. Never polled otherwise. On signal loss the result tells the user
  whether the node is alive but not sending (OKAY/ERROR) or gone (NO RESPONSE).
- **Devices** page: per device — name, node ID, serial, online/offline, last seen, frame rate,
  timeout (editable), last status-check result, **Status check** button, lost-frame
  count, firmware version, **Restore calibration**, **Forget**.
- Bus health: TWAI error counters, bus-off count, frames/s.

## 8. UI (800×800 round)

### 8.1 Dash (home page)

```
               ╭─ ─ ─ tach arc (outer ring, configurable) ─ ─ ─╮
            ╭─                    ≡D                          ─╮   high-beam (small, only when on)
          ╭      12:41     ◉ 14 sats     ● REC    🔔             ╮   status strip
         │                                                        │
        │                       1 2 3                              │  speed digits (~300 px)
        │                        MPH                               │  unit
        │                    ┌──────────┐                          │
        │                    │ WIDGET 3 │                          │  centre widget (smaller)
         │   ┌────────────┐  └──────────┘  ┌────────────┐         │
          │  │  WIDGET 1  │                │  WIDGET 2  │        │   side widgets
           ╰ └────────────┘                └────────────┘       ╯
              ╰─  OILP  COOL  OILT  BATT  FUEL  OIL·CHG  CAN  ─╯     warnings (dark until lit)
```

- **Speed:** largest element, whole numbers, max 3 digits, 10 Hz with light smoothing.
- **No speed-source text on the dash.** Failover still raises a notification banner and an
  event in the log; the active source is shown on the System Status and GPS pages. If no
  source is valid the digits show `--`.
- **Widgets:** three, all programmable (any channel, trip or run-time meter). Widget 3 sits
  under MPH and is slightly smaller than widgets 1 and 2.
- **High beam:** a small indicator at top centre, drawn only while the 12 V high-beam input
  is on (not part of the warning row). Modern styles use the classic high-beam symbol in
  blue; the Retro 60s style uses a small white pill-shaped lamp.
- **Styles:** candidates are mocked up in [mockups/display-styles.html](mockups/display-styles.html).
- **Status strip:** clock, GPS fix + sats, logging/SD state, notification badge.
- **Notifications** (new device, node replaced, failover, …) show as a 4 s banner over the
  status strip and are kept on the Notifications page.
- No speed arc.

### 8.2 Tachometer arc (fully configurable)

Outer ring around the top of the dial; the warning row sits in the gap at the bottom.

| Setting            | Options / default                                              |
| ------------------ | -------------------------------------------------------------- |
| Show               | on / off                                                       |
| Source channel     | any channel (default ENGINE RPM)                               |
| Min / Max          | default 0 / 6000                                               |
| Sweep              | start angle + sweep degrees (default 240°, open at the bottom) |
| Caution zone       | start value + color (default amber from 5000)                  |
| Redline zone       | start value + color (default red from 5500)                    |
| Shift light        | threshold + effect (whole arc flashes / color change / off)    |
| Ticks & labels     | major/minor tick interval, label scale (e.g. ×1000), on/off    |
| Appearance         | ring thickness, fill color, background track color             |
| Smoothing          | none / light / heavy                                           |
| Peak marker        | off / hold N seconds                                           |

Stale source → arc greys out.

### 8.3 Pages (swipe left/right; dash is home)

| Page              | Content                                                                                  |
| ----------------- | ---------------------------------------------------------------------------------------- |
| **Dash**          | §8.1                                                                                     |
| **All Sensors**   | auto-generated grid of every channel from every device + local inputs (GPS, high beam, ACC/IGN/BATT): value, unit, stale state. Built from descriptors, so new nodes appear automatically |
| **Notifications** | active warnings (lit / dismissed / acknowledged) with dismiss + acknowledge, event history (new/replaced devices, failovers, status-check results), clear history |
| **System Status** | device summary (online/offline), CAN bus health, GPS fix/sats/accuracy/L5, power (ACC, IGN, battery V), SD free + logging state, uptime, firmware version |
| **GPS**           | satellites, signal levels, position, altitude, heading, accuracies                      |
| **Trips**         | all meters at a glance with reset buttons (confirm)                                      |

- Idle on a non-dash page for N s (default 30) → return to dash. A new **critical** warning
  jumps straight to the dash.
- **No driving lockouts** — every page and setting is usable at any speed.

### 8.4 Controls (touch)

| Where         | Gesture    | Action                                                         |
| ------------- | ---------- | -------------------------------------------------------------- |
| Warning light | tap        | **dismiss** (§5.1)                                             |
| Warning light | long-press | **acknowledge**, after a confirmation showing the description  |
| Widget        | tap        | if showing a trip meter, cycle trips                           |
| Widget        | long-press | reset the shown trip (confirm)                                 |
| Notification  | tap        | dismiss banner                                                 |
| Speed area    | long-press | open the menu                                                  |
| Anywhere      | swipe L/R  | change page                                                    |

Touch targets ≥ 120 px. Long-press = 0.8 s.

### 8.5 Menu

```
Menu
├─ Settings
│  ├─ Display     day/night style + brightness, units, 12/24 h, time zone/DST
│  ├─ Lighting    night mode (auto/day/night), lux thresholds + delays, auto headlights (§8.6)
│  ├─ Speed       primary/fallback source, GPS sats/accuracy limits, smoothing
│  ├─ Tach arc    §8.2
│  ├─ Widgets     slots 1–3: output, style, name, min/max, unit (+ restore defaults)
│  ├─ Warnings    thresholds, bindings, alarm pattern/duration/repeat, volume, test
│  ├─ Oil change  mode (distance / time / both), intervals
│  ├─ Logging     formats, rates, rotation
│  ├─ Network     WiFi mode, credentials, file offload
│  └─ System      startup grace, ACC-off delay, page idle timeout, odometer set, about
├─ Devices        list, status check, forget, acknowledge
├─ Calibration    NODE A K_sensor (manual / GPS auto-cal), engine senders, tach PPR
└─ Logs           sessions, delete, safe-eject
```

- **Brightness / night mode:** see §8.6.
- **Calibration:** NODE A `K_sensor` — manual entry, or **GPS auto-cal** (steady cruise ≥ 10 s,
  computes `vr_hz / gps_mph`, confirm → `CFG_SET`). Engine sender curves (2–10 points) + trims +
  tach PPR. Current values are read back from the node (`PARAM_GET`).
- **Logs:** sessions list, size, delete, safe-eject, WiFi offload toggle.

### 8.6 Night mode + automatic headlights

**Night mode (light sensor)**

- Lux is smoothed over 1 s. The dash switches to **night** when light stays below the night
  threshold for the to-night delay, and back to **day** when it stays above the day threshold
  for the to-day delay. The gap between the two thresholds plus the delays stops flicker under
  bridges, trees and street lights.
- **At power-up** the first reading decides the mode immediately (no delay), so the dash and
  the lights are right from key-on.
- Switching fades over ~2 s to the night style + night brightness (each display style has a
  night palette; or pick a different style for night, e.g. Retro 60s by day, Retro VFD by night).
- Optional: within each mode, brightness follows the light level between that mode's min and
  max.

**Automatic headlights (optional, off by default)**

- When enabled, `HL_OUT` turns on **at the same moment the dash goes to night** and off when it
  goes back to day — one decision, so the dash and the lights never disagree.
- Only while **IGN is on**; IGN off → output off.
- The trigger follows the **light sensor** even if the display mode is forced to Day or Night
  manually, so forcing a bright dash at night doesn't turn the headlights off.
- The stock headlight switch always works (hardware OR, §2.6); auto lights can only add.
- **Sensor fault** with auto lights on → output forced **on** (fail-safe) + notification. The
  display stays in its current mode.
- **Reboot / watchdog reset:** output is off for the ~1–2 s boot, then restored from the first
  reading. The stock switch remains the fallback.

| Setting (Settings → Lighting)   | Options / default                                      |
| ------------------------------- | ------------------------------------------------------ |
| Night mode                      | Auto (sensor) / Day / Night — default **Auto**         |
| Night threshold                 | lux — default **40 lx** ("set from current light" button) |
| Day threshold                   | lux — default **150 lx**                               |
| To-night delay                  | 0–60 s — default **5 s**                               |
| To-day delay                    | 0–120 s — default **30 s**                             |
| Day / night brightness          | % each, + "follow light level" on/off                  |
| Day / night style               | any display style + its palette                        |
| Automatic headlights            | on / off — default **off**                             |

The settings page shows the live lux reading so thresholds can be set from real conditions
(defaults are a starting point; the windshield and sensor angle change the readings).

## 9. Logging (microSD, one directory per session, UTC names)

| File          | Content                                                                    | Rate      |
| ------------- | -------------------------------------------------------------------------- | --------- |
| `bus.canlog`  | raw `{ts_us, id, dlc, data[8]}`, received and transmitted                  | bus rate  |
| `gps.ubx`     | raw UBX byte stream (replayable in u-center)                               | as received |
| `log.bin`     | packed snapshot: speeds + source, all channels, GPS PVT, meters, flags     | 100 Hz    |
| `log.csv`     | decoded columns of the above                                               | 10 Hz     |
| `track.gpx`   | lat/lon/alt/time/speed track points                                        | 1 Hz      |

- **GPS (all):** UTC time, fix type, sats, lat, lon, alt MSL, ground speed, heading, hAcc,
  vAcc, sAcc, pDOP, plus per-satellite `NAV-SAT` in the raw UBX file.
- **Also logged:** active speed source + failover events, high beam, ambient lux, day/night
  mode + switch events, headlight trigger output, warning flags, CAN light
  + per-device online flags, Trip A/B/Oil/Current/Total, run time session/total, oil-change
  remaining.
- Power-loss safety: 1 s flush, append mode, power-fail/bus-quiet → close + flush, hold-up cap,
  rotation/delete-oldest, "safe to remove" indicator.
- Offload: WiFi HTTP file browser (C6) + SD pull fallback.

## 10. Open questions

None open. Decided: **touch only** (no physical buttons, no button box); **no overspeed alert**; night mode
from an **ambient light sensor**, with optional automatic headlights (§8.6) and a separate
hard-wired headlight kill switch (§2.6).

## 11. Firmware structure (`display/main/`)

```
main.c                 init order, task creation
board/                 pins, BSP bring-up (LCD, touch, SD), GPIO inputs (high beam, power-fail),
       light_sensor.c  VEML7700 driver (own I2C port), HL_OUT output
can/   can_bus.c       TWAI RX/TX, frame → channel decode
       devices.c       device registry (NVS), timeouts, CAN light
       svc_client.c    STATUS / NODE_INFO / CHANNEL_DESC / PARAM_GET requests + reassembly
       cfg_client.c    CFG_SET / CFG_ACK, curve upload, stored parameter values (NVS)
gps/   gps_ubx.c       UART, UBX parser, F10N config, RTC sync
core/  channels.c      unified channel registry (CAN + local)
       speed_src.c     primary/fallback logic
       meters.c        trips, odometer, run time, oil change (NVS)
       warnings.c      threshold bindings, dismiss/acknowledge state (NVS)
       notify.c        notification queue + history
       lighting.c      day/night decision (hysteresis + delays), brightness, auto headlights
       settings.c      NVS-backed settings + widget overrides
audio/ alarm.c         ES8311 init, tone patterns, per-warning alarm scheduling
log/   logger.c        session files, sinks, flush/close, GPX
ui/    dash.c, tach_arc.c, widgets.c, nav.c (paging, idle return, gestures),
       page_sensors.c, page_notifications.c, page_system.c, page_gps.c, page_trips.c,
       menu_settings.c, menu_devices.c, menu_calibration.c, menu_logs.c, dialogs.c
net/   httpd_files.c   WiFi offload
```

Kept and adapted from the current code: TWAI setup, model mutex/snapshot pattern, stale
detection, logger task/queue/flush structure, calibration helpers.

## 12. Bill of materials

| Qty | Item                 | Part / spec                                         | Notes               |
| --- | -------------------- | --------------------------------------------------- | ------------------- |
| 1   | Display board        | Waveshare ESP32-P4-WIFI6-Touch-LCD-3.4C             | speedometer         |
| 1   | GPS                  | SparkFun GNSS L1/L5 Breakout NEO-F10N, SMA (GPS-24114) | UART             |
| 1   | GPS antenna          | active L1/L5 multi-band, SMA, 3.3 V-capable         | e.g. SparkFun GPS-23814 |
| 1   | Antenna ground plate | SparkFun GPS-17519 (or flat steel mount)            | multi-band patch    |
| 1   | CAN transceiver      | SN65HVD230 breakout                                 |                     |
| 1   | microSD              | high-endurance, ≥ 32 GB                             | logging             |
| 1   | RTC coin cell        | per board header                                    | timekeeping         |
| 1   | Hold-up cap          | supercap / large cap on 5 V                         | safe SD close       |
| 1   | Buck 12 → 5 V        | ≥ 2 A, low quiescent current                        | power               |
| 1   | Load switch / latch  | high-side P-FET or smart switch + diode-OR (ACC, PWR_HOLD) | ~0 A when off |
| 1   | Fuse + TVS + rev-pol | per power rules                                     | protection          |
| 4   | Input dividers       | 1 k + 33 k + 10 k, 3.3 V zener, 100 nF, TVS         | high beam, ACC, IGN, BATT |
| 1   | Speaker              | 8 Ω 2 W, PH2.0 2-pin (included with the board)      | alarms              |
| 1   | Light sensor         | VEML7700 breakout (e.g. Adafruit 4162) + 4-core shielded cable ≤ 1 m | night mode |
| 1   | Headlight trigger    | protected high-side switch (BTS4140N / VN5E160) or low-side (BSP75N), 2 × diode (OR), flyback diode | auto headlights |
| 1   | Enclosure / bezel    | round dash mount, speaker grille                    |                     |
| —   | WiFi antenna         | if offload used                                     | optional            |

## 13. Verification

1. GPS: fix under the real antenna location; 10 Hz `NAV-PVT`; L5 signals present; RTC set.
2. Speed source: unplug NODE A → falls back to GPS (notification + log); reconnect → returns after 2 s.
   Cover antenna with GPS primary → falls back to wheel.
3. CAN light: unplug a node → light within its timeout; reboot with node absent → light still
   on (list persisted); **Forget** clears it.
4. Status check: OKAY from healthy node; induced fault → ERROR; unplugged → NO RESPONSE.
5. Widgets: defaults match descriptors; override persists across reboot; **Restore** reverts.
6. Meters: survive power cut mid-drive; oil-change light at configured distance / time; run
   time only accrues with the engine running.
7. Power: ACC on → boots; cranking ACC dropout doesn't shut down; ACC off → clean shutdown and
   ~0 A draw; battery disconnect → meters saved, logs intact.
8. Startup: nodes booting within the grace period don't trigger the CAN light; key in ACC
   with IGN-powered nodes off → no CAN light.
   New node plugged in → notification + appears on Devices page. Analyzer injecting frames
   without answering `NODE_INFO` → CAN light → Acknowledge clears it, survives reboot.
9. High beam: indicator follows 12 V input 11–15 V; logged.
10. Logging: all files grow; power cut → files intact; GPX opens in a map tool.
11. Calibration: GPS auto-cal sets `K_sensor` on NODE A; `CFG_ACK` shown.
12. Warnings: lights dark until lit; tap dismisses (returns next power-on if still active);
    long-press shows description + confirm → stays off across reboot until the condition
    clears and recurs. Oil pressure doesn't fire with engine off.
    Start-up inhibit: cold start → no OIL PRESS light/alarm while pressure builds; with the
    sender unplugged (or threshold set high) the warning fires at the end of the inhibit time;
    a stall and restart re-runs the inhibit; changing the inhibit time takes effect next start.
13. Alarm: critical warnings sound with the configured pattern/duration/repeat; dismiss and
    acknowledge silence it; audible over road noise at the chosen volume.
14. Tach arc: every setting in §8.2 takes effect live and persists; stale source greys out.
15. Pages: All Sensors lists a newly plugged-in node without a firmware change; idle return
    to dash; critical warning jumps to dash.
16. Night mode: covering the sensor → night after the to-night delay; uncovering → day after
    the to-day delay; a brief shadow (shorter than the delay) changes nothing; power-up in the
    dark starts straight in night.
17. Auto headlights: enabled + night + IGN on → relay clicks on with the dash dimming; day or
    IGN off → off; stock switch still works with the dash unpowered; forcing the display to Day
    at night leaves the lights on; unplugging the sensor → lights on + notification.
