# CAN Protocol v2

Clean break from v1. Every node and the speedometer must run v2; v1 frames are not decoded.
Canonical definitions will live in `shared/bus.h` (`BUS_PROTO_VERSION 2`).

---

## 1. Physical / framing

- Classic CAN 2.0A, **500 kbps**, 11-bit IDs, SN65HVD230 per node, 120 Ω at both ends.
- Payloads are packed, little-endian, ≤ 8 bytes. Scaled integers on the wire.
- Lower ID wins arbitration → **data frames outrank config/service traffic**.

## 2. Node IDs

| ID  | Node                         | Status                                   |
| --- | ---------------------------- | ---------------------------------------- |
| 1   | NODE A — wheel speed         | active (GPS removed)                     |
| 2   | Motor node                   | **reserved** — not in use; do not assign to another node |
| 3   | Engine sensor node           | active                                   |
| 4   | Fuel / aux node              | future                                   |
| 5   | Speedometer (display/logger) | active — transmits config + service only |
| 6+  | future nodes                 | up to 47                                 |

## 3. ID map

| Range / ID      | Purpose                                                              |
| --------------- | -------------------------------------------------------------------- |
| `0x100 + node×0x10 + n` | **Data frames.** Node owns 16 IDs (`n` = 0..15). Source node = `(id − 0x100) >> 4`. |
| `0x500`         | `CFG_SET` speedometer → node                                         |
| `0x580 + node`  | `CFG_ACK` node → speedometer (one ID per node)                       |
| `0x600`         | `SVC_REQ` speedometer → node, or broadcast (`node_id = 0xFF`)        |
| `0x680 + node`  | `SVC_RESP` node → speedometer (one ID per node)                      |

Because the source node is encoded in every data-frame ID, the speedometer can learn which
devices exist just by listening — no registration step.

**Every node transmits only IDs it owns.** Two nodes must never send the same ID: identical
IDs with different data collide past arbitration, cause error frames and repeat. Per-node reply
IDs make broadcast requests safe.

### 3.1 Defined data frames

| ID    | Node   | Payload                                                         | Rate  |
| ----- | ------ | --------------------------------------------------------------- | ----- |
| 0x110 | NODE A | `wheel_mph_x10 u16`, `vr_hz_x10 u16`, `flags u8`, `seq u8`      | 50 Hz |
| 0x130 | Engine | `rpm u16`, `coolant_c_x10 i16`, `flags u8`, `seq u8`            | 20 Hz |
| 0x131 | Engine | `oil_kpa u16`, `oil_c_x10 i16`, `flags u8`, `seq u8`            | 10 Hz |
| 0x140 | Fuel   | `fuel_pct u8`, `batt_mv u16`, `flags u8`, `seq u8` _(future)_   | 5 Hz  |

`vr_hz_x10` is new: the raw sensor frequency lets the speedometer compute `K_sensor` from GPS
speed during auto-calibration.

Node 2's IDs (`0x120`–`0x12F`, `0x582`, `0x682`) stay reserved for the motor node.

### 3.2 Flag bits (per data frame)

| Bit  | Name               | Meaning                       |
| ---- | ------------------ | ----------------------------- |
| 0x01 | `FLAG_VALID`       | payload valid / in range      |
| 0x02 | `FLAG_SIGNAL_LOST` | sensor input absent           |
| 0x04 | `FLAG_FAULT`       | node-detected fault           |

## 4. Config (0x500 / 0x580 + node)

```
CFG_SET (0x500,        7 B): node_id u8 | param_id u8 | value i32 | seq u8
CFG_ACK (0x580 + node, 8 B): src_id u8  | param_id u8 | echo i32  | status u8 | seq u8
```

| Param  | Node   | Meaning                                       |
| ------ | ------ | --------------------------------------------- |
| 0x10   | NODE A | `K_sensor` Hz per mph (milli-units)           |
| 0x30   | Engine | coolant trim / curve point                    |
| 0x31   | Engine | oil-pressure trim / curve point               |
| 0x32   | Engine | oil-temp trim / curve point                   |
| 0x33   | Engine | tach pulses per revolution                    |
| 0x20–0x24 | Motor (2) | **reserved** with node ID 2             |

## 5. Service channel (0x600 / 0x680 + node)

```
SVC_REQ  (0x600,        8 B): node_id u8 | service u8 | arg0 u8 | arg1 u8 | reserved[3] | seq u8
SVC_RESP (0x680 + node, 8 B): src_id u8  | service u8 | index u8 | part u8 | data[4]
```

A node answers requests addressed to its own `node_id` or to **`0xFF` (broadcast)**, and
ignores the rest. Multi-part replies are sent back-to-back; the speedometer reassembles by
`(src_id, service, index, part)`, times out at **200 ms**, and retries up to 3×.

**Reply jitter:** before answering `NODE_INFO` (addressed or broadcast), a node waits a random
**0–50 ms**. Normal nodes don't need it (they have unique IDs), but two nodes accidentally
flashed with the same ID then reply at different moments instead of colliding, so the
speedometer receives both serials and can flag the duplicate (§6.1).

### 5.1 `0x01 STATUS` — status check

Request: no args. Reply: one frame, `part 0`:

| Bytes | Field               | Notes                                  |
| ----- | ------------------- | -------------------------------------- |
| 0     | `status`            | `0 = OKAY`, `1 = ERROR`                |
| 1–2   | `err_code u16`      | node-specific bitmask (0 when OKAY)    |
| 3     | reserved            |                                        |

No reply within the timeout → speedometer shows **NO RESPONSE**.

### 5.2 `0x02 NODE_INFO`

| Part | Data[4]                                              |
| ---- | ---------------------------------------------------- |
| 0    | `proto_ver u8`, `fw_ver u8`, `n_channels u8`, rsvd   |
| 1    | `desc_crc u16` (CRC-16/CCITT over all descriptors), rsvd u16 |
| 2    | `serial u32` — hardware ID, low 32 bits of the chip's factory MAC |
| 3–4  | `name[8]` ASCII, zero-padded (e.g. `"ENGINE"`)       |

The speedometer caches descriptors in NVS keyed by `(node, desc_crc)`. On boot it asks only
`NODE_INFO`; it re-fetches channel descriptors only when the CRC changes.

### 5.3 `0x03 CHANNEL_DESC` — "describe your inputs"

Request: `arg0 = channel index` (0 … n_channels−1). Reply (`index` = channel index, 12 parts):

| Part | Data[4]                                                       |
| ---- | ------------------------------------------------------------- |
| 0    | `can_id u16`, `byte_offset u8`, `type u8`                     |
| 1    | `scale f32`   → value = raw × scale + offset                  |
| 2    | `offset f32`                                                  |
| 3    | `min f32` (default display min)                               |
| 4    | `max f32` (default display max)                               |
| 5    | `period_ms u16` (nominal tx period), `style u8`, `unit_type u8` |
| 6–8  | `name[12]` ASCII                                              |
| 9–10 | `unit_label[8]` ASCII                                         |
| 11   | `channel_id u8`, rsvd[3]                                      |

- **`channel_id` is permanent** for that input on that node — it never changes or gets
  reused, even if a firmware update reorders, adds or removes channels. The index is only for
  enumeration. The speedometer binds widgets and warnings to `(node_id, channel_id)` and also
  stores the channel name; if the ID is missing or the name no longer matches, the widget shows
  **"?"** and asks the user to re-select rather than showing the wrong value.
- `type`: low nibble = `U8, I8, U16, I16, U32, I32, BIT`; for `BIT` the high nibble is the bit index.
- `style` (default): `NUMBER, ARC_GAUGE, BAR, SYMBOL`.
- `unit_type`: `NONE, SPEED, DISTANCE, TEMP, PRESSURE, VOLTAGE, PERCENT, RPM, FREQ, TIME`
  — lets the speedometer apply metric/imperial conversion; `unit_label` is the default text.

This makes the speedometer able to decode and display inputs from a **new node with no
speedometer firmware change**.

## 6. Discovery, presence & the CAN light

Node IDs are **fixed in each node's firmware**. Discovery runs two ways:

1. **Passive:** any data frame identifies its source node from its ID. Unknown node →
   `NODE_INFO` → `CHANNEL_DESC` × n → added automatically with a notification.
2. **Active scan:** when the startup grace ends (IGN on + 8 s), the speedometer broadcasts one
   `NODE_INFO` request (`node_id = 0xFF`). This also finds a node that is powered but sending
   no data (e.g. all its sensors failed).

On every `NODE_INFO` reply the speedometer compares `desc_crc` (re-fetch descriptors if it
changed) and `serial` (§6.1).

### 6.1 Hardware-ID checks

| Seen                                                     | Result                                                                 |
| -------------------------------------------------------- | ---------------------------------------------------------------------- |
| Same node ID, same serial as stored                      | normal                                                                 |
| Same node ID, **one** new serial (old one gone)          | **"ENGINE (3) replaced"** notification; stored serial updated; descriptors re-fetched; widgets keep their bindings (channel IDs + name check) |
| Same node ID, **two different serials** in one power-up  | **Duplicate node ID** → CAN light + Devices page shows both serials. Must be fixed by re-flashing one node; acknowledging hides it until the next power-up |

Duplicate IDs also show up as raised TWAI error counters, because both nodes send the same data
IDs; the Devices page shows the error counters next to the duplicate warning.

### 6.2 Presence

- Each node's timeout defaults to `3 × fastest channel period_ms`, clamped to 250 ms … 5 s;
  user-overridable per device on the speedometer's **Devices** page.
- A device seen once is stored in NVS (survives power loss) until the user taps **Forget**.
- New devices are added automatically with a notification on the speedometer.
- Device-missing errors only while the speedometer's **IGN** input is on (nodes may be powered
  from ACC or IGN). Timeouts arm after a grace period (default 8 s) from IGN on.
- **CAN** warning light = any stored device past its timeout (IGN on), **or** TWAI bus-off /
  error-passive, **or** an unacknowledged non-compliant source (data-range traffic that doesn't
  answer `NODE_INFO`, or IDs outside this map). Non-compliant sources can be acknowledged; the
  acknowledgement persists.
- `STATUS` is sent **only** when a device's signal is lost, or when the user requests it.

## 7. Channel tables for existing nodes

**NODE A (1)**

| # | Name         | Frame | Off | Type   | Scale | Unit | Min | Max  | Style  | Period |
| - | ------------ | ----- | --- | ------ | ----- | ---- | --- | ---- | ------ | ------ |
| 0 | Wheel Speed  | 0x110 | 0   | U16    | 0.1   | mph  | 0   | 160  | NUMBER | 20     |
| 1 | VR Freq      | 0x110 | 2   | U16    | 0.1   | Hz   | 0   | 2000 | NUMBER | 20     |
| 2 | Wheel Signal | 0x110 | 4   | BIT(1) | —     | —    | 0   | 1    | SYMBOL | 20     |

**Engine (3)**

| # | Name      | Frame | Off | Type | Scale | Unit | Min | Max  | Style     | Period |
| - | --------- | ----- | --- | ---- | ----- | ---- | --- | ---- | --------- | ------ |
| 0 | RPM       | 0x130 | 0   | U16  | 1     | rpm  | 0   | 6000 | ARC_GAUGE | 50     |
| 1 | Coolant   | 0x130 | 2   | I16  | 0.1   | °C   | 40  | 130  | ARC_GAUGE | 50     |
| 2 | Oil Press | 0x131 | 0   | U16  | 1     | kPa  | 0   | 700  | ARC_GAUGE | 100    |
| 3 | Oil Temp  | 0x131 | 2   | I16  | 0.1   | °C   | 40  | 150  | ARC_GAUGE | 100    |

## 8. Shared node-side helper

Arduino nodes share a header-only `shared/node_svc.h` (copied into each sketch folder, like
`bus.h`) that implements `STATUS`, `NODE_INFO` (incl. MAC serial and reply jitter) and
`CHANNEL_DESC` from a const channel table + a status callback, and sends replies on the node's
own `0x580 + node` / `0x680 + node` IDs. Adding a node = set its node ID and fill in a table
with permanent channel IDs.
