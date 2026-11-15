# Component 04 — CAN Bus & Power Distribution

The shared backbone and power rules for every node. Not a board — this is the harness spec.

---

## 1. CAN physical layer

- **Standard:** Classic CAN 2.0A, **500 kbps**, 11-bit identifiers.
- **Transceiver:** one **SN65HVD230** (3.3 V) per node, TWAI TX/RX to two free GPIO.
- **Topology:** linear bus (daisy-chain), **not** a star. Short stubs to each node.
- **Termination:** **120 Ω** across CAN_H/CAN_L at the **two physical ends only**.
- **Wiring:** twisted pair for CAN_H/CAN_L + a shared ground reference wire; shielded if routed
  near ignition. Keep stubs < 30 cm.
- **Bit timing:** identical on all nodes (500 kbps, sample point ~75–87.5%).

```mermaid
flowchart LR
    T1[120Ω]---NA["NODE A"]---NB["NODE B"]---EN["Engine"]---DP["Display"]---T2[120Ω]
```

## 2. Node CAN wiring

| Node           | CAN TX        | CAN RX        | Transceiver |
| -------------- | ------------- | ------------- | ----------- |
| NODE A (Nano)  | D10           | D9            | SN65HVD230  |
| NODE B (WROOM) | GPIO4         | GPIO5         | SN65HVD230  |
| Engine (Nano)  | D10           | D9            | SN65HVD230  |
| Display (P4)   | header GPIO\* | header GPIO\* | SN65HVD230  |

\* Confirm free TWAI-capable pins from the Waveshare BSP for the board revision.

> On the Nano ESP32, `D10`/`D9` are Arduino pin numbers; firmware converts them to the true GPIO
> with `digitalPinToGPIONumber()` before handing them to the TWAI driver (requires
> arduino-esp32 core ≥ 3.0). The WROOM values (`4`/`5`) are already raw GPIO numbers. On the
> display, the placeholder GPIOs in `can_bus.h` (`DISPLAY_CAN_TX_GPIO` / `DISPLAY_CAN_RX_GPIO`)
> must be set to real free header pins for your board revision.

## 3. Power distribution

- Each node is **independently powered** from switched 12 V (ignition), with **its own**:
  fuse → reverse-polarity (P-FET/Schottky) → TVS (load-dump) → 12→5 V buck → local 3.3 V (on-board LDO).
- **Grounds:** star-ground back to battery negative where practical; differential CAN tolerates
  small ground offsets between nodes.
- Motor node gets a **larger fuse** and bulk capacitance (inrush); display gets a **hold-up cap**
  for safe SD close on power loss.

```
Ign 12V ─[FUSE]─[Rev-Pol]─[TVS]─┬─[Buck 12→5V]─ node 5V ─ (on-board 3V3)
                                └─ (motor node also: 12V → L6234 VS)
GND: node → common chassis/battery negative
```

## 4. Bill of materials (harness)

| Qty    | Item             | Part / spec                                       | Notes             |
| ------ | ---------------- | ------------------------------------------------- | ----------------- |
| 1/node | CAN transceiver  | SN65HVD230 breakout                               | 3.3 V             |
| 2      | Terminator       | 120 Ω 1/4 W                                       | bus ends          |
| —      | Bus cable        | twisted pair + ground, shielded                   | backbone          |
| —      | Connectors       | keyed 3–4 pin (CAN_H/L/GND/optional 12V) per node | serviceable       |
| 1/node | Buck 12→5 V      | ≥1 A (motor ≥2 A)                                 | regulation        |
| 1/node | Fuse + holder    | sized per node                                    | protection        |
| 1/node | TVS diode        | bidirectional (SMBJ)                              | load-dump         |
| 1/node | Reverse-polarity | P-FET or Schottky                                 | protection        |
| 1      | Main fuse block  | blade fuse block                                  | distribution      |
| —      | Bulk caps        | per node                                          | decoupling/inrush |

## 5. Verification

1. Bus idle: recessive ~2.5 V; measured 60 Ω across H/L (two 120 Ω in parallel).
2. All nodes ACK; no error frames on a CAN analyzer at 500 kbps over the full 2 m harness.
3. Pull one node's power → bus keeps running; node returns to bus cleanly (bus-off recovery).
4. Load-dump/transient injection (bench) → protection holds; nodes survive.
