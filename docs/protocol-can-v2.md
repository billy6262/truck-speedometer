# CAN Protocol v2

Clean break from v1. Every node and the speedometer must run v2; v1 frames are not decoded.
Canonical definitions are in [shared/bus.h](../shared/bus.h) (`BUS_PROTO_VERSION 2`; its names
carry a `BUS_` prefix), the node side in [shared/node_svc.h](../shared/node_svc.h).

"Must" marks a rule every device has to follow. All numbers here are the values to implement.

| §  | Topic                          | §   | Topic                         |
| -- | ------------------------------ | --- | ----------------------------- |
| 1  | Physical layer and framing     | 8   | Node rules and shared helper  |
| 2  | Node IDs                       | 9   | Timing summary                |
| 3  | ID map, data frames, validity  | 10  | Bus load                      |
| 4  | Config                         | 11  | Versions and compatibility    |
| 5  | Service channel                | 12  | Worked examples               |
| 6  | Discovery, presence, CAN light | 13  | Conformance tests             |
| 7  | Channel and parameter tables   |     |                               |

---

## 1. Physical layer and framing

- Classic CAN 2.0A, **500 kbps**, 11-bit IDs, SN65HVD230 per node, 120 Ω at both ends.
- **Bit timing:** 20 time quanta per bit (10 MHz quanta): sync 1 + seg1 15 + seg2 4, SJW 3 →
  sample point **80 %**. This is the stock ESP-IDF 500 kbit/s preset. Same on every device (the Nano's
  ESP32-S3 and the P4 use the same preset values).
- Standard data frames only. Extended (29-bit) and remote frames are never sent. A received one is
  logged and counts as a non-compliant source (§6.4).
- Lower ID wins arbitration → **data frames outrank config/service traffic**.

### 1.1 Payload encoding

- Packed, **little-endian**, ≤ 8 bytes, no padding. Floats are IEEE-754 `f32`.
- Values are scaled integers: `value = raw × scale + offset`.
- Signed types are two's complement. Out-of-range values **saturate** to the nearest valid raw
  value; they never wrap.
- Names are ASCII (0x20–0x7E). Unit labels are UTF-8 (`°C` is 3 bytes) and never split a
  character. Both are zero-padded; a full-length string has no terminator.
- Reserved bytes are sent as 0 and ignored on receipt.

### 1.2 "Not available" values

A channel with no usable reading (sensor open/shorted, not yet measured) sends a reserved value:

| Type | U8     | I8     | U16      | I16      | U32          | I32          |
| ---- | ------ | ------ | -------- | -------- | ------------ | ------------ |
| Raw  | `0xFF` | `0x80` | `0xFFFF` | `0x8000` | `0xFFFFFFFF` | `0x80000000` |

- Validity is therefore **per channel**: a failed coolant sender doesn't invalidate the RPM that
  shares its frame.
- Real readings saturate one step inside the reserved value (U16 max 0xFFFE, I16 min 0x8001).
- `BIT` channels have no reserved value; they are valid whenever the frame is (§3.2).

## 2. Node IDs

| ID    | Node                         | Status                                   |
| ----- | ---------------------------- | ---------------------------------------- |
| 0     | —                            | never used                               |
| 1     | NODE A — wheel speed         | active (GPS removed)                     |
| 2     | Motor node                   | **reserved** — not in use; do not assign to another node |
| 3     | Engine sensor node           | active                                   |
| 4     | Fuel / aux node              | future                                   |
| 5     | Speedometer (display/logger) | active — transmits config + service only |
| 6–47  | future nodes                 | free                                     |

Node IDs are **fixed in each node's firmware**. `0xFF` is the broadcast address, used only for
`NODE_INFO` requests.

## 3. ID map

| Range / ID      | Purpose                                                              |
| --------------- | -------------------------------------------------------------------- |
| `0x000`–`0x10F` | unused (reserved)                                                    |
| `0x100 + node×0x10 + n` | **Data frames**, `0x110`–`0x3FF`. A node owns 16 IDs (`n` = 0–15). Source node = `(id − 0x100) >> 4`. |
| `0x400`–`0x4FF` | unused (reserved)                                                    |
| `0x500`         | `CFG_SET` speedometer → node                                         |
| `0x580 + node`  | `CFG_ACK` node → speedometer (one ID per node), `0x581`–`0x5AF`      |
| `0x600`         | `SVC_REQ` speedometer → node, or broadcast                           |
| `0x680 + node`  | `SVC_RESP` node → speedometer (one ID per node), `0x681`–`0x6AF`     |
| everything else | unused; traffic there is non-compliant (§6.4)                        |

Because the source node is encoded in every data-frame ID, the speedometer can learn which
devices exist just by listening — no registration step.

**Every node transmits only IDs it owns.** Two nodes must never send the same ID: identical
IDs with different data collide past arbitration, cause error frames and repeat. Per-node reply
IDs make broadcast requests safe.

Only the speedometer sends `0x500` and `0x600`. If it **receives** either of those, another
controller (or an analyzer) is on the bus: non-compliant source. If it receives
`0x150`–`0x15F`, `0x585` or `0x685`, another device is using ID 5: duplicate node ID (§6.3).

Node 2's IDs (`0x120`–`0x12F`, `0x582`, `0x682`) stay reserved for the motor node.

### 3.1 Data-frame layout

Every data frame is `channel bytes (1–6) | flags u8 | seq u8`: the last two bytes are always
`flags` and `seq`, so frames from unknown nodes can be validated too.

| ID    | Node   | DLC | Payload                                                       | Period (rate) | Start offset |
| ----- | ------ | --- | ------------------------------------------------------------- | ------------- | ------------ |
| 0x110 | NODE A | 6   | `wheel_mph_x10 u16`, `vr_hz_x10 u16`, `flags`, `seq`          | 20 ms (50 Hz)  | 0 ms  |
| 0x130 | Engine | 6   | `rpm u16`, `coolant_c_x10 i16`, `flags`, `seq`                | 50 ms (20 Hz)  | 5 ms  |
| 0x131 | Engine | 6   | `oil_kpa u16`, `oil_c_x10 i16`, `flags`, `seq`                | 100 ms (10 Hz) | 15 ms |
| 0x140 | Fuel   | 5   | `fuel_pct u8`, `batt_mv u16`, `flags`, `seq` _(future)_       | 200 ms (5 Hz)  | 25 ms |

- `vr_hz_x10` is the raw sensor frequency; the speedometer uses it to compute `K_sensor` from GPS
  speed during auto-calibration.
- Periodic only, jitter ≤ ±10 %. The start offset is from the node's own boot and only keeps one
  node's frames from bunching up.
- `seq` counts per **frame ID**, +1 per transmission, wrapping at 255. The speedometer counts gaps
  as lost frames (Devices page) and treats a frame whose `seq` stops changing for its timeout
  (§6.2) as stale.

### 3.2 Flag bits (per data frame)

| Bit  | Name               | Meaning                                                           |
| ---- | ------------------ | ----------------------------------------------------------------- |
| 0x01 | `FLAG_VALID`       | node has initialized and measured; clear = ignore the whole frame |
| 0x02 | `FLAG_SIGNAL_LOST` | a pulse input has no signal (normal at a standstill)              |
| 0x04 | `FLAG_FAULT`       | at least one channel in this frame has a sensor fault             |
| others | —                | reserved, sent as 0                                               |

`SIGNAL_LOST` does not invalidate a channel: wheel speed still reads 0.

### 3.3 When a channel is valid

A channel is **valid** only if all of these hold; otherwise its value shows `--`:

1. Its frame arrived within the frame's timeout (§6.2) and `seq` is changing.
2. `FLAG_VALID` is set.
3. The frame is long enough: `byte_offset + size ≤ DLC − 2` (a `BIT` channel may also read the
   flags byte).
4. The raw value is not the "not available" value (§1.2).

## 4. Config (0x500 / 0x580 + node)

```
CFG_SET (0x500,        7 B): node_id u8 | param_id u8 | value i32 | seq u8
CFG_ACK (0x580 + node, 8 B): src_id u8  | param_id u8 | echo i32  | status u8 | seq u8
```

| Status | Name          | Meaning                                                    | `echo`        |
| ------ | ------------- | ---------------------------------------------------------- | ------------- |
| 0      | `OK`          | applied **and saved to NVS**                               | applied value |
| 1      | `BAD_PARAM`   | this node has no such parameter                            | 0             |
| 2      | `BAD_VALUE`   | out of range or invalid; nothing changed                   | current value |
| 3      | `SAVE_FAILED` | in use now, but not saved (lost at power-off)              | applied value |
| 4      | `BUSY`        | can't accept it right now; try again                       | current value |

- A node acts only on its own `node_id`. Config is **never** broadcast; `0xFF` is ignored.
- The node acks every `CFG_SET` addressed to it within **500 ms** (NVS write included), copying
  `seq` from the request.
- One config request outstanding on the whole bus. No ack in 500 ms → resend with the **same**
  `seq`, up to 2 resends, then report failure. `BUSY` → wait 500 ms and resend, same limit.
- A `CFG_SET` or `SVC_REQ` with any length other than 7 / 8 bytes is ignored. (v1's `0x500` frame
  was 8 bytes, so it can't be mistaken for a v2 one.)
- A repeat with the same parameter, value and `seq` as the last request is re-acked without
  writing NVS again, unless the last answer was `SAVE_FAILED`: then the save is tried again (for a
  curve, send the whole curve again). Writing the value already stored is acked `OK` without an NVS write.
- Ack accepted only if the ID, `src_id`, `param_id` and `seq` all match the request.

### 4.1 Parameter IDs

Parameter IDs belong to the node. By convention nodes 1–14 use `node×0x10 + n`.

| Param | Node   | Meaning                          | Value encoding           | Range       | Default |
| ----- | ------ | -------------------------------- | ------------------------ | ----------- | ------- |
| 0x10  | NODE A | `K_sensor`, Hz per mph           | milli-units              | 500–50 000  | 5 000 † |
| 0x20–0x24 | Motor | **reserved** with node ID 2   | —                        | —           | —       |
| 0x30  | Engine | coolant trim                     | 0.1 °C                   | ±500        | 0       |
| 0x31  | Engine | oil-pressure trim                | kPa                      | ±200        | 0       |
| 0x32  | Engine | oil-temp trim                    | 0.1 °C                   | ±500        | 0       |
| 0x33  | Engine | tach pulses per revolution       | integer                  | 1–60        | 2 †     |
| 0x34  | Engine | coolant curve                    | curve point (§4.2)       | —           | †       |
| 0x35  | Engine | oil-pressure curve               | curve point (§4.2)       | —           | †       |
| 0x36  | Engine | oil-temp curve                   | curve point (§4.2)       | —           | †       |

† Placeholder until calibrated on the vehicle.

The trim is added after the curve.

### 4.2 Sender curves

A curve is 2–10 points of (ADC millivolts → channel raw value), linear between points and held at
the end points outside them. One `CFG_SET` carries one point, packed into the 32-bit value:

```
bits 31–28: point index 0–9   |  bits 27–16: mV 0–4095  |  bits 15–0: y, i16, channel raw units
```

- Points go into a **staging** copy; the curve in use doesn't change while they arrive.
- **Commit:** index `0xF` with `y` = number of points (mV bits 0). The node checks that it has
  points 0 … n−1 with strictly increasing mV, then swaps and saves the whole curve at once. Any
  problem → `BAD_VALUE`, and the old curve stays.
- Staging is dropped 30 s after the last point, on commit (accepted or not), on a point for a
  different curve, and on reboot.
- Ack `echo`: the request's value, or on `BAD_VALUE` the count form (index `0xF`) of the curve in
  use.
- `y` units match the channel: 0.1 °C for temperatures, kPa for pressure.

## 5. Service channel (0x600 / 0x680 + node)

```
SVC_REQ  (0x600,        8 B): node_id u8 | service u8 | arg0 u8 | arg1 u8 | reserved[3] | seq u8
SVC_RESP (0x680 + node, 8 B): src_id u8  | service u8 | index u8 | part u8 | data[4]
```

| Service | Name           | Args                             | Reply parts | Broadcast |
| ------- | -------------- | -------------------------------- | ----------- | --------- |
| 0x01    | `STATUS`       | —                                | 1           | no        |
| 0x02    | `NODE_INFO`    | —                                | 5           | **yes**   |
| 0x03    | `CHANNEL_DESC` | `arg0` = channel index           | 12          | no        |
| 0x04    | `PARAM_GET`    | `arg0` = param, `arg1` = point   | 1           | no        |

- A node answers requests addressed to its own `node_id`, and broadcast `NODE_INFO`. It ignores
  everything else. First reply part within **50 ms** (plus the `NODE_INFO` jitter below).
- Multi-part replies are sent back-to-back, in order. The speedometer reassembles by
  `(src_id, service, index, part)` in any order.
- **One request outstanding on the whole bus.** Timeout **200 ms** after the request or the last
  part received; on timeout the whole request is resent, 3 attempts in total.
- Replies don't carry `seq` except `STATUS` and `NAK`; the other replies are the same every time
  they are asked for, so a late one is harmless. A `PARAM_GET` is not sent while a config request
  is outstanding.

**Reply jitter:** before answering `NODE_INFO` (addressed or broadcast), a node waits a random
**0–50 ms**. Normal nodes don't need it (they have unique IDs), but two nodes accidentally
flashed with the same ID then usually reply at different moments instead of colliding, so the
speedometer receives both serials and can flag the duplicate (§6.3). The speedometer always
listens for the **full 200 ms** after a `NODE_INFO` request, even once a complete reply is in.

### 5.0 NAK — negative reply

A request a node can't answer gets one frame with `service | 0x80`, `index` = `arg0`, `part` 0:

| Byte | Field      | Values                                                       |
| ---- | ---------- | ------------------------------------------------------------ |
| 0    | `reason`   | 1 = unknown service, 2 = bad argument, 3 = not ready         |
| 1    | `seq`      | copied from the request                                      |
| 2–3  | reserved   |                                                              |

This separates "the node is there but can't do that" from "no reply". Broadcasts are never NAKed.
"Not ready" → the speedometer retries after 500 ms, within the same 3 attempts.

### 5.1 `0x01 STATUS` — status check

Request: no args. Reply: one frame, `part 0`:

| Bytes | Field               | Notes                                  |
| ----- | ------------------- | -------------------------------------- |
| 0     | `status`            | `0 = OKAY`, `1 = ERROR`                |
| 1–2   | `err_code u16`      | bitmask, 0 when OKAY                   |
| 3     | `seq`               | copied from the request                |

| `err_code` bit | Meaning                                                                      |
| -------------- | ---------------------------------------------------------------------------- |
| 0x0001         | all nodes: NVS load failed, defaults in use                                  |
| 0x0002         | all nodes: CAN transmit error counter ≥ 96 now, or bus-off in the last 60 s  |
| 0x0004         | all nodes: a stored parameter is outside its range                           |
| 0x0008         | all nodes: reserved                                                          |
| 0x0010–0x8000  | node-specific (§7)                                                           |

`status` reflects conditions **at the time of the request**. `status` is `ERROR` exactly when
`err_code` ≠ 0. No reply after 3 attempts → speedometer shows **NO RESPONSE**.

### 5.2 `0x02 NODE_INFO`

`index` = 0.

| Part | Data[4]                                              |
| ---- | ---------------------------------------------------- |
| 0    | `proto_ver u8`, `fw_ver u8`, `n_channels u8` (1–32), rsvd |
| 1    | `desc_crc u16`, rsvd u16                             |
| 2    | `serial u32`                                         |
| 3–4  | `name[8]` ASCII, zero-padded (e.g. `"ENGINE"`)       |

- **`desc_crc`:** CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflection, no final XOR;
  `"123456789"` → 0x29B1) over all descriptors in channel-index order, 48 bytes each, exactly as
  sent (§5.3).
- **`serial`:** the last 4 bytes of the chip's factory base MAC, first byte most significant:
  MAC `AA:BB:CC:DD:EE:FF` → `0xCCDDEEFF`. On the wire it is little-endian like every `u32`.

The speedometer caches descriptors in NVS keyed by `(node, desc_crc)`. On boot it asks only
`NODE_INFO`; it re-fetches channel descriptors only when the CRC changes. After a fetch it checks
the CRC itself: a mismatch → fetch once more, then treat the node as non-compliant.

### 5.3 `0x03 CHANNEL_DESC` — "describe your inputs"

Request: `arg0 = channel index` (0 … n_channels−1). Reply: `index` = channel index, 12 parts =
**48 bytes**:

| Part | Bytes | Data[4]                                                       |
| ---- | ----- | ------------------------------------------------------------- |
| 0    | 0–3   | `can_id u16`, `byte_offset u8`, `type u8`                     |
| 1    | 4–7   | `scale f32`                                                   |
| 2    | 8–11  | `offset f32`   → value = raw × scale + offset                 |
| 3    | 12–15 | `min f32` (default display min)                               |
| 4    | 16–19 | `max f32` (default display max)                               |
| 5    | 20–23 | `period_ms u16` (nominal tx period), `style u8`, `unit_type u8` |
| 6–8  | 24–35 | `name[12]` ASCII                                              |
| 9–10 | 36–43 | `unit_label[8]` UTF-8                                         |
| 11   | 44–47 | `channel_id u8`, rsvd[3]                                      |

- **`channel_id` is permanent** for that input on that node — it never changes or gets
  reused, even if a firmware update reorders, adds or removes channels. The index is only for
  enumeration. The speedometer binds widgets and warnings to `(node_id, channel_id)` and also
  stores the channel name; if the ID is missing or the name no longer matches, the widget shows
  **"?"** and asks the user to re-select rather than showing the wrong value.
- `can_id` must be one of the node's own data IDs. All channels on one frame must give the same
  `period_ms` (≥ 10 ms).
- Unknown `type` → channel skipped. Unknown `style` → NUMBER. Unknown `unit_type` → NONE (value
  shown unconverted, with its label).

| Code | `type` (low nibble) | `style`   | `unit_type` | Base unit on the wire |
| ---- | ------------------- | --------- | ----------- | --------------------- |
| 0    | U8                  | NUMBER    | NONE        | —                     |
| 1    | I8                  | ARC_GAUGE | SPEED       | mph                   |
| 2    | U16                 | BAR       | DISTANCE    | mi                    |
| 3    | I16                 | SYMBOL    | TEMP        | °C                    |
| 4    | U32                 |           | PRESSURE    | kPa                   |
| 5    | I32                 |           | VOLTAGE     | V                     |
| 6    | BIT                 |           | PERCENT     | %                     |
| 7    | —                   |           | RPM         | rpm                   |
| 8    | —                   |           | FREQ        | Hz                    |
| 9    | —                   |           | TIME        | s                     |

- For `BIT` the high nibble of `type` is the bit index (0–7) within the byte at `byte_offset`;
  raw is 0 or 1 and scale/offset still apply (scale −1, offset 1 inverts it).
- After scaling, the value is in the base unit for its `unit_type`; `min`/`max` too. The
  speedometer converts from there to the user's units. `unit_label` is the default text.

This makes the speedometer able to decode and display inputs from a **new node with no
speedometer firmware change**.

### 5.4 `0x04 PARAM_GET` — read a setting back

Request: `arg0` = param ID; `arg1` = point index for a curve (`0xF` = number of points), else 0.
Reply: one frame, `index` = `arg0`, `part` = `arg1`, data = `value i32` in the `CFG_SET` encoding
(§4.1, §4.2; the count comes back as index `0xF` with `y` = n). Unknown parameter or point → NAK
"bad argument".

The Calibration page shows what the node **really** uses. The speedometer also keeps the last
acked value of every parameter in NVS, so a replaced or re-flashed node can have its calibration
restored from the Devices page (user confirms; never automatic).

## 6. Discovery, presence & the CAN light

### 6.1 Discovery

1. **Passive:** any data frame identifies its source node from its ID. Unknown node →
   `NODE_INFO` → `CHANNEL_DESC` × n → added automatically with a notification.
2. **Active scan:** when the startup grace ends (IGN on + 8 s), the speedometer broadcasts one
   `NODE_INFO` request. This also finds a node that is powered but sending no data (e.g. stuck
   in setup).
3. **Return:** a known device that comes back after being offline is asked for `NODE_INFO` again,
   since it may have been replaced or re-flashed.

On every `NODE_INFO` reply the speedometer checks `proto_ver` (§11), `desc_crc` (re-fetch
descriptors if it changed) and `serial` (§6.3).

```mermaid
sequenceDiagram
    participant S as Speedometer
    participant E as Engine (3)
    E->>S: 0x130 data (unknown node 3)
    S->>E: 0x600 NODE_INFO
    E->>S: 0x683 parts 0–4 (after 0–50 ms)
    Note over S: check version, serial, desc_crc
    loop each channel (CRC not cached)
        S->>E: 0x600 CHANNEL_DESC i
        E->>S: 0x683 parts 0–11
    end
    Note over S: verify CRC, store, notify "New device: ENGINE (3)"
```

### 6.2 Presence

- **Frame timeout** = `3 × period_ms`, clamped to 250 ms … 5 s. The user can override it per
  device on the **Devices** page; the override then applies to all that device's frames.
- **Offline:** every data frame of the device has timed out. **Partial:** some have. Only data
  frames count; service replies don't keep a device online.
- **Online again** as soon as one valid-length frame with a new `seq` arrives; the CAN light
  clears after **1 s** of normal traffic so a flapping node doesn't flicker it.
- A device seen once is stored in NVS (survives power loss) until the user taps **Forget**.
- Device errors only while the speedometer's **IGN** input is on (nodes may be powered from ACC
  or IGN). Timeouts arm after a grace period (default 8 s) from IGN on.
- **Cranking:** ACC drops while the engine cranks, so ACC-powered nodes reboot with IGN on.
  Timeouts pause while ACC is off and re-arm one grace period after it returns. (Values still go
  stale and show `--` meanwhile.)

| On loss (offline or partial) | Result                                                              |
| ---------------------------- | ------------------------------------------------------------------- |
| Always                       | CAN light, notification naming the device (and frame), log entry    |
| Then one automatic `STATUS`  | OKAY / ERROR = alive but not sending; NO RESPONSE = gone            |

`STATUS` is sent **only** when a device's signal is lost, or when the user requests it. Once per
loss, not repeated while it stays lost.

### 6.3 Hardware-ID checks

| Seen                                                     | Result                                                                 |
| -------------------------------------------------------- | ---------------------------------------------------------------------- |
| Same node ID, same serial as stored                      | normal                                                                 |
| Same node ID, **one** new serial (old one gone)          | **"ENGINE (3) replaced"** notification; stored serial updated; descriptors re-fetched; widgets keep their bindings (channel IDs + name check); calibration restore offered (§5.4) |
| Same node ID, **two different serials** in one power-up  | **Duplicate node ID** → CAN light + Devices page shows both serials. Must be fixed by re-flashing one node; acknowledging hides it until the next power-up |
| One part received twice with **different** data in one listening window | possible duplicate: ask `NODE_INFO` again, up to 3 times, to capture both serials; still mixed → Duplicate node ID |

Duplicate IDs also show up as raised TWAI error counters, because both nodes send the same data
IDs; the Devices page shows the error counters next to the duplicate warning. The check can't
tell which of the two values is right, so a duplicated device's channels show `--`.

### 6.4 Non-compliant sources

A source is non-compliant if it:

- sends data-range frames but doesn't answer `NODE_INFO` (3 attempts), or fails the descriptor
  checks in §5.2–5.3;
- sends IDs outside the map in §3, extended or remote frames, or `0x500` / `0x600`;
- reports a different `proto_ver` (§11).

It is listed on the Devices page by node ID or by frame ID, its frames are logged but not
decoded, and it lights **CAN**. It can be acknowledged; the acknowledgement persists. It is asked
again at the next power-up, or if it returns after 5 s of silence.

### 6.5 What lights CAN

- A stored device offline or partial (§6.2).
- A channel bound to an **enabled warning** that is valid-framed but "not available" (sensor
  fault), since that warning can't fire.
- Duplicate node ID.
- TWAI bus-off or error-passive on the speedometer.
- An unacknowledged non-compliant source.

All only while IGN is on and after the grace period, except that bus-off/error-passive also needs
at least one stored device (a speedometer alone on the bench has nobody to acknowledge its
frames).

## 7. Channel and parameter tables

Index and `channel_id` are the same number in these first versions.

**NODE A (1)** — name `"NODE A"`, parameter 0x10. No node-specific status bits.

| # | Name         | Frame | Off | Type   | Scale | Offset | Unit type | Label | Min | Max  | Style  | Period |
| - | ------------ | ----- | --- | ------ | ----- | ------ | --------- | ----- | --- | ---- | ------ | ------ |
| 0 | Wheel Speed  | 0x110 | 0   | U16    | 0.1   | 0      | SPEED     | mph   | 0   | 160  | NUMBER | 20     |
| 1 | VR Freq      | 0x110 | 2   | U16    | 0.1   | 0      | FREQ      | Hz    | 0   | 2000 | NUMBER | 20     |
| 2 | Wheel Signal | 0x110 | 4   | BIT(1) | −1    | 1      | NONE      |       | 0   | 1    | SYMBOL | 20     |

Wheel Signal reads `FLAG_SIGNAL_LOST` inverted: **1 = signal present**.

**Engine (3)** — name `"ENGINE"`, parameters 0x30–0x36.

| # | Name      | Frame | Off | Type | Scale | Offset | Unit type | Label | Min | Max  | Style     | Period |
| - | --------- | ----- | --- | ---- | ----- | ------ | --------- | ----- | --- | ---- | --------- | ------ |
| 0 | RPM       | 0x130 | 0   | U16  | 1     | 0      | RPM       | rpm   | 0   | 6000 | ARC_GAUGE | 50     |
| 1 | Coolant   | 0x130 | 2   | I16  | 0.1   | 0      | TEMP      | °C    | 40  | 130  | ARC_GAUGE | 50     |
| 2 | Oil Press | 0x131 | 0   | U16  | 1     | 0      | PRESSURE  | kPa   | 0   | 700  | ARC_GAUGE | 100    |
| 3 | Oil Temp  | 0x131 | 2   | I16  | 0.1   | 0      | TEMP      | °C    | 40  | 150  | ARC_GAUGE | 100    |

Status bits: 0x0010 coolant, 0x0020 oil pressure, 0x0040 oil temp sender open or shorted. The
same channel then sends "not available" and its frame sets `FLAG_FAULT`.

**Fuel / aux (4)** — future; name `"FUEL"`.

| # | Name    | Frame | Off | Type | Scale | Offset | Unit type | Label | Min | Max | Style  | Period |
| - | ------- | ----- | --- | ---- | ----- | ------ | --------- | ----- | --- | --- | ------ | ------ |
| 0 | Fuel    | 0x140 | 0   | U8   | 1     | 0      | PERCENT   | %     | 0   | 100 | BAR    | 200    |
| 1 | Battery | 0x140 | 1   | U16  | 0.001 | 0      | VOLTAGE   | V     | 10  | 16  | NUMBER | 200    |

## 8. Node rules and shared helper

Arduino nodes share a header-only `shared/node_svc.h` (copied into each sketch folder, like
`bus.h`) that implements `STATUS`, `NODE_INFO` (incl. MAC serial and reply jitter),
`CHANNEL_DESC`, `PARAM_GET`, NAKs and the config request/ack rules from a const channel table, a
const parameter table and a status callback. Adding a node = set its node ID and fill in the
tables with permanent channel IDs.

Every node must:

- **Boot:** load NVS → start TWAI → send data frames within **2 s** of power-on, with
  `FLAG_VALID` clear and "not available" values until the first real measurement.
- **Answer services** from the moment it sends data, whatever state its sensors are in.
- **Queues:** TX queue ≥ **16** frames (a descriptor reply is 12; the ESP-IDF default of 5 is too
  small), RX queue ≥ 16 on nodes and ≥ 64 on the speedometer.
- **Send the latest value:** data frames are built at send time and never queued up. If the
  previous one is still waiting (bus busy or nobody acknowledging), skip this period.
- **Never block:** service and config handling must not delay data frames by more than 10 ms,
  except while a config change is being written to NVS (≤ 150 ms: a flash page erase stops the
  whole chip; still inside the shortest frame timeout).
- **Filter (optional):** hardware filter passing only `0x500` and `0x600` (code 0x400, don't-care
  0x300; software drops the other two matches).
- **Bus-off:** wait 100 ms, start recovery, restart; repeat forever, doubling the wait up to 1 s.
  The speedometer does the same and counts it.

## 9. Timing summary

| What                                      | Value                                         |
| ----------------------------------------- | --------------------------------------------- |
| Data frame period / jitter                | per frame, ±10 %                              |
| Frame timeout                             | 3 × period, 250 ms … 5 s                      |
| CAN light clear delay                     | 1 s of normal traffic                         |
| Node power-on → first data frame          | ≤ 2 s                                         |
| Startup grace (IGN on, or ACC returns)    | 8 s (configurable)                            |
| `NODE_INFO` reply jitter / listen window  | 0–50 ms / 200 ms                              |
| Service first reply / timeout / attempts  | ≤ 50 ms / 200 ms / 3                          |
| NAK "not ready" retry                     | after 500 ms                                  |
| Config ack / resends                      | ≤ 500 ms / 2                                  |
| Config or service requests outstanding    | 1 of each on the whole bus                    |
| Curve staging lifetime                    | 30 s                                          |
| Non-compliant source re-check             | power-up, or after 5 s of silence             |
| Bus-off recovery wait                     | 100 ms, doubling to 1 s                       |

## 10. Bus load

Worst-case stuffed frame lengths at 500 kbps:

| Frame | Bits | Rate  | Load       |
| ----- | ---- | ----- | ---------- |
| 0x110 | 115  | 50 Hz | 1.15 %     |
| 0x130 | 115  | 20 Hz | 0.46 %     |
| 0x131 | 115  | 10 Hz | 0.23 %     |
| 0x140 | 105  | 5 Hz  | 0.10 %     |
| **Total** |  |       | **1.95 %** |

- An 8-byte frame is at most 135 bits = 0.27 ms, the longest any frame can hold up another.
- A full channel descriptor reply (12 frames) is 3.24 ms of bus time, at the lowest priority.
- Design limit: **30 %** periodic load, roughly 15 times today's.

## 11. Versions and compatibility

- `BUS_PROTO_VERSION` is **2** and changes only for a breaking change: a frame layout, an ID
  range, or the meaning of an existing field.
- These don't change it: new nodes, frames, channels, parameters, services, status bits, enum
  values. Receivers must ignore what they don't know (§5.0, §5.3).
- A node with another `proto_ver` is listed as "incompatible (v3)", not decoded, lights CAN and
  can be acknowledged.
- v1 nodes don't answer `NODE_INFO` and use IDs outside the map, so they appear as non-compliant.
- `fw_ver` is the node's own version, shown on the Devices page; nothing depends on it.

## 12. Worked examples

Computed from the rules above, for checking an implementation. All bytes in hex.

| Frame                                                        | ID  | Bytes                     |
| ------------------------------------------------------------ | --- | ------------------------- |
| NODE A: 62.5 mph, 625.0 Hz, valid, seq 7                     | 110 | `71 02 6A 18 01 07`       |
| NODE A: standstill, signal lost, seq 8                       | 110 | `00 00 00 00 03 08`       |
| Engine: 1850 rpm, 91.5 °C, seq 0x2A                          | 130 | `3A 07 93 03 01 2A`       |
| Engine: 1850 rpm, coolant sender open, seq 0x2B              | 130 | `3A 07 00 80 05 2B`       |
| Engine: 310 kPa, −5.2 °C, seq 0                              | 131 | `36 01 CC FF 01 00`       |
| Set NODE A `K_sensor` = 10.250, seq 0x11                     | 500 | `01 10 0A 28 00 00 11`    |
| … its ack, OK                                                | 581 | `01 10 0A 28 00 00 00 11` |
| Coolant curve point 2: 1450 mV → 87.5 °C, seq 0x12           | 500 | `03 34 6B 03 AA 25 12`    |
| Coolant curve point 3: 2500 mV → −10.0 °C (value bytes only) | —   | `9C FF C4 39`             |
| Coolant curve commit, 5 points, seq 0x13                     | 500 | `03 34 05 00 00 F0 13`    |
| Status check to engine, seq 0x21                             | 600 | `03 01 00 00 00 00 00 21` |
| … reply: ERROR, 0x0010 coolant sender                        | 683 | `03 01 00 00 01 10 00 21` |

Coolant channel descriptor (engine, index 1), data bytes of parts 0–11:

```
 0: 30 01 02 03    3: 00 00 20 42    6: 43 6F 6F 6C     9: C2 B0 43 00
 1: CD CC CC 3D    4: 00 00 02 43    7: 61 6E 74 00    10: 00 00 00 00
 2: 00 00 00 00    5: 32 00 01 03    8: 00 00 00 00    11: 01 00 00 00
```

Descriptor CRCs for the tables in §7: **NODE A `0xFBF9`**, **Engine `0xF903`**.

## 13. Conformance tests

Run against each node with a CAN analyzer, and against the speedometer with a simulated node.

1. Every example in §12 encodes and decodes exactly; both CRCs match.
2. Data periods within ±10 %, `seq` +1 per frame ID; load matches §10.
3. Power-on: first data within 2 s, `FLAG_VALID` clear until measured.
4. Disconnect one engine sender → only that channel "not available", `FLAG_FAULT` set, RPM still
   valid, `STATUS` bit set, CAN light on if a warning uses it.
5. Each service answers when addressed; only `NODE_INFO` answers broadcast; unknown service or
   bad index → NAK; other nodes' requests → silence.
6. Config: in range → applied, saved, acked; out of range → `BAD_VALUE` and unchanged; repeated
   request → one NVS write, two acks; broadcast `CFG_SET` → ignored.
7. Curve: incomplete or non-increasing points → commit refused, old curve in use; power cut
   mid-upload → old curve after reboot.
8. `PARAM_GET` returns what was set, also after a reboot.
9. Full descriptor fetch while data frames flow: no missing parts, no data gap > 10 ms over
   period.
10. Unplug a node → CAN light within its timeout, one automatic `STATUS`; stop only `0x131` →
    device "partial", CAN light; plug back → clears after 1 s.
11. Crank (ACC drops, IGN on) → no CAN light.
12. Two nodes with one ID → duplicate shown with both serials. Swapped board → "replaced",
    bindings kept, calibration restore offered.
13. Inject: unknown data-range source, ID outside the map, extended frame, `0x500`, wrong
    `proto_ver` → each listed as non-compliant, acknowledgeable, remembered.
14. Short CAN_H to CAN_L, then remove → every device recovers without a power cycle.
15. No stray transmissions: with the speedometer unplugged, nodes send only their own data IDs.
