# Plan Item 1097 — Review of Polarity Labels on Fine-Pitch Connectors

- **Date:** 2027-01-02
- **Base commit:** `cc7cdce8` (`origin/main`)
- **Rule under review:** `SemanticSilkscreenOptions::polarity_tie_margin_um = 500.0` (`0.500 mm`, inclusive `d2 - d1 <= 0.500 mm`), **kept unchanged**.
- **Real boards inspected on disk:**
  - `bench/corpus/krt/esp_prog.kicad_pcb` (`USB1`, `OLIMEX_Connectors-FP:USB-MICRO_MISB-SWMM-5B_LF`, real `0.65 mm` inner / `0.7375 mm` outer pitch USB Micro-B receptacle — both the `0.131 mm` `VBUS` and `0.182 mm` `GND` cases are present on disk).
  - `bench/corpus/krt/lvds_converter_dualclk.kicad_pcb` (`J1` and `J2`, `PinHeader_1x08_P2.54mm_Vertical`, real `2.54 mm` pitch control with 6 polarity labels).
- **Controlled synthetic matrix:** `0.40 mm`, `0.50 mm`, `0.65 mm`, `0.80 mm`, `1.00 mm`, `1.27 mm`, and `2.54 mm` (including the existing `2.54 mm` `0.182 mm` `TB1` control, exact `0.49 / 0.50 / 0.51 mm` boundaries, same-net vs different-net adjacent pads, `90° / 180° / 270°` rotations, and mirrored `B.SilkS` / `B.Cu` markings).

## 1. Root-Cause Findings and Code Changes

While reviewing `src/semantic_silkscreen.cpp` against `esp_prog` (`USB1`) and the multi-pitch matrix (preserving `polarity_tie_margin_um = 500.0` unchanged), two concrete defects were found and fixed:

1. **Ambiguous connector labels recorded settled rail polarity in `polarity_decisions`.**
   - In `check_connector_label`, `record_polarity()` ran before the `(d2 - d1) <= 0.500 mm` ambiguity check and was never downgraded when the label proved ambiguous.
   - On `esp_prog` `USB1` (`GND`, `delta = 0.182 mm <= 0.500 mm`) and on `TB1` (`+`, `delta = 0.182 mm <= 0.500 mm`), `findings` reported `PolarityLabelMismatch` ("ambiguous"), while `polarity_decisions` simultaneously claimed `polarity: "ground"` or `"positive"` ("The connector net identifies the rail."), disagreeing with `docs/AUDIT_COVERAGE.md` ("A label at almost equal distances from two pads stays unassessed.").
   - **Fix:** When `p2 && (d2 - d1) <= options_.polarity_tie_margin_um + kEpsUm`, `report.polarity_decisions.back()` is explicitly set to `polarity = "unassessed"` with the margin and both competing pad numbers in `reason`, while still emitting the `PolarityLabelMismatch` finding. Clear matches, clear contradictions, and ambiguous labels are now cleanly separated in both `findings` and `polarity_decisions`.
2. **`USB<N>` connectors without `"Connector"` in `library_id` were skipped.**
   - `footprint_is_connector()` checked reference prefixes `J`, `P`, `CN`, `TB`, `CON`, `PWR` and library substrings `CONNECTOR`, `TERMINALBLOCK`, `BARRELJACK`. A USB receptacle named `USB1` with a library ID such as `USB_Micro:USB-MICRO-B_5P` or `USB_C:USB_C_Receptacle_16P` was neither checked as a connector nor as an IC, creating a silent pass for swapped polarity labels.
   - **Fix:** Added `ref_has_prefix_digit(ref_up, "USB")` to `footprint_is_connector()`.

No change was made to `polarity_tie_margin_um = 500.0`, to rotation/mirror transforms (verified exact across `0° / 90° / 180° / 270°` and `B.SilkS` `(justify left mirror)`), or to same-net skipping (verified for adjacent same-net vs different-net pads).

## 2. Geometry of the `0.500 mm` Limit Across Pitches

For two adjacent pads on different nets separated by pitch $P$, the triangle inequality bounds the distance difference everywhere on the board:

$$\Delta = |d_2 - d_1| \le P$$

Because the tie check is inclusive ($\Delta \le 0.500\text{ mm}$), no label placement anywhere on the board can resolve two adjacent different-net pads at $P \le 0.50\text{ mm}$.

For a silkscreen label centered directly over pad 1 at perpendicular offset $y > 0$ from the pad row, $d_1 = y$ and $d_2 = \sqrt{P^2 + y^2}$, so $\Delta > 0.500\text{ mm}$ requires:

$$y < \frac{P^2 - 0.50^2}{2 \times 0.50} = P^2 - 0.25 \quad (\text{in mm})$$

| Pitch $P$ (mm) | Max possible $\Delta$ ($\Delta = P$, collinear) | Max perpendicular offset $y$ for $\Delta > 0.500$ mm | $\Delta$ at typical $y = 1.50$ mm |
|---:|---:|---:|---:|
| 0.40 | 0.400 mm | impossible | 0.0524 mm |
| 0.50 | 0.500 mm | impossible (inclusive $\le 0.500$ mm) | 0.0811 mm |
| 0.65 | 0.650 mm | 0.1725 mm (inside pad courtyard) | 0.1348 mm |
| 0.80 | 0.800 mm | 0.3900 mm (inside pad courtyard) | 0.2000 mm |
| 1.00 | 1.000 mm | 0.7500 mm | 0.3028 mm |
| 1.27 | 1.270 mm | 1.3629 mm | 0.4654 mm |
| 2.54 | 2.540 mm | 6.2016 mm | 1.4498 mm |

## 3. Independent Reference Analysis: `esp_prog` `USB1`

`bench/corpus/krt/esp_prog.kicad_pcb` contains `USB1` (`OLIMEX_Connectors-FP:USB-MICRO_MISB-SWMM-5B_LF`) placed at `(117.5, 100.0)` rotated `180°` on `F.Cu`, with 6 shield pads (`"0"`, net `GND`) and 5 electrical signal/power pads along local $x = -3.15\text{ mm}$:

| Pad | Local $(x, y)$ mm | Board Net | Independent Circuit / Pinout Determination |
|---|---|---|---|
| `1` | `(-3.15, +1.3875)` | `Net-(C1-Pad1)` | USB Micro-B pin 1 = **VBUS (+5V)**; confirmed by copper connectivity to `C1:1` (`2.2uF` decoupling cap to `GND`), `U2:2` (`ME6210-SOT89` 3.3V LDO `VIN`), and `CON2:7`. |
| `2` | `(-3.15, +0.6500)` | `/D_N` | USB Micro-B pin 2 = **D-** (`U1` `CH340H/T` pin 7). |
| `3` | `(-3.15, 0.0000)` | `/D_P` | USB Micro-B pin 3 = **D+** (`U1` `CH340H/T` pin 6). |
| `4` | `(-3.15, -0.6500)` | `Net-(USB1-Pad4)` | USB Micro-B pin 4 = **ID** (unconnected). |
| `5` | `(-3.15, -1.3875)` | `GND` | USB Micro-B pin 5 = **GND** (confirmed by board net `GND`). |

Five `F.SilkS` `fp_text user` labels form an ordered vertical legend to the right of the pads (`VBUS` at `(-0.5, +1.5)`, `D-` at `(-1.0, +0.75)`, `D+` at `(-1.0, 0.0)`, `ID` at `(-1.25, -0.75)`, `GND` at `(-0.9, -1.6)`):

- **`USB1` `"VBUS"`**: Visually aligned with pad 1 (`+1.50` vs `+1.3875`), matching the USB Micro-B pinout and the LDO input rail (`Net-(C1-Pad1)`). Independent verdict: **Clear match** (with caveat that the KiCad net name `Net-(C1-Pad1)` is auto-generated and `pinfunction` is absent). Audit computes `d1 = 2.6524 mm` (pad 1) vs `d2 = 2.7830 mm` (pad 2, `/D_N`), `delta = 0.1306 mm` (`0.131 mm <= 0.500 mm`), and emits `PolarityLabelMismatch` (ambiguous) with `polarity_decisions = unassessed`.
- **`USB1` `"GND"`**: Visually aligned with pad 5 (`-1.60` vs `-1.3875`), matching both USB Micro-B pinout and net `GND`. Independent verdict: **Clear match**. Audit computes `d1 = 2.2600 mm` (pad 5, `GND`) vs `d2 = 2.4423 mm` (pad 4, `Net-(USB1-Pad4)`), `delta = 0.1823 mm` (`0.182 mm <= 0.500 mm`), and emits `PolarityLabelMismatch` (ambiguous) with `polarity_decisions = unassessed`.

Both `USB1` findings are therefore **distance-threshold false alarms** on visually clear, correctly oriented markings caused by the `2.26–2.65 mm` legend offset across a `0.65 / 0.7375 mm` pitch connector under the `0.500 mm` tie margin. The `0.500 mm` limit is intentionally preserved unchanged per Item 1097; if the same `USB1` labels are swapped (`GND` at pin 1, `VBUS` at pin 5), the audit still fails closed (`PolarityLabelMismatch`, `unassessed`), never yielding a silent pass.

## 4. Structured Review Table (Every Tested Case)

### 4.1 Real Corpus Boards

| Case | Label | Pitch | Independent Reference Decision | `d1` (mm) | `d2` (mm) | `delta` (mm) | Audit Verdict | `polarity_decisions` | Comparison |
|---|---|---|---|---:|---:|---:|---|---|---|
| `esp_prog` `USB1` pin 1 (`F.SilkS`) | `VBUS` | 0.65 / 0.74 mm | Clear match (pin 1 VBUS -> `U2` VIN / `C1:1`; auto-named net `Net-(C1-Pad1)`) | 2.6524 | 2.7830 | 0.1306 | Fail: `PolarityLabelMismatch` (ambiguous) | `unassessed` | Disagreement (false alarm under 0.5 mm limit) |
| `esp_prog` `USB1` pin 5 (`F.SilkS`) | `GND` | 0.65 / 0.74 mm | Clear match (pin 5 `GND`) | 2.2600 | 2.4423 | 0.1823 | Fail: `PolarityLabelMismatch` (ambiguous) | `unassessed` | Disagreement (false alarm under 0.5 mm limit) |
| `esp_prog` `USB1` swapped fixture (`USB_Micro` lib) | `GND` (at pin 1) | 0.65 / 0.74 mm | Clear contradiction (`GND` label on `VBUS` pin 1) | 2.6524 | 2.7830 | 0.1306 | Fail: `PolarityLabelMismatch` (ambiguous, fail-closed) | `unassessed` | Caught (fail-closed; no silent pass) |
| `esp_prog` `USB1` swapped fixture (`USB_Micro` lib) | `VBUS` (at pin 5) | 0.65 / 0.74 mm | Clear contradiction (`VBUS` label on `GND` pin 5) | 2.2600 | 2.4423 | 0.1823 | Fail: `PolarityLabelMismatch` (ambiguous, fail-closed) | `unassessed` | Caught (fail-closed; no silent pass) |
| `lvds_converter_dualclk` `J1` pin 3 (`F.SilkS`) | `GND` | 2.54 mm | Clear match (pin 3 `/GND`, `(justify left bottom)`) | — | — | >0.500 | Pass (`0` findings) | `ground` | Agreement |
| `lvds_converter_dualclk` `J1` pin 6 (`F.SilkS`) | `GND` | 2.54 mm | Clear match (pin 6 `/GND`) | — | — | >0.500 | Pass (`0` findings) | `ground` | Agreement |
| `lvds_converter_dualclk` `J1` pin 7 (`F.SilkS`) | `3V3` | 2.54 mm | Clear match (pin 7 `/VCC`) | — | — | >0.500 | Pass (`0` findings) | `positive` | Agreement |
| `lvds_converter_dualclk` `J1` pin 8 (`F.SilkS`) | `GND` | 2.54 mm | Clear match (pin 8 `/GND`) | — | — | >0.500 | Pass (`0` findings) | `ground` | Agreement |
| `lvds_converter_dualclk` `J2` pin 2 (`F.SilkS`) | `3V3` | 2.54 mm | Clear match (pin 2 `/VCC`) | — | — | >0.500 | Pass (`0` findings) | `positive` | Agreement |
| `lvds_converter_dualclk` `J2` pin 1 (`F.SilkS`) | `GND` | 2.54 mm | Clear match (pin 1 `/GND`) | — | — | >0.500 | Pass (`0` findings) | `ground` | Agreement |

### 4.2 Multi-Pitch Controlled Matrix (Perpendicular `y = 1.50 mm` and End-Aligned `y = 0`)

| Case | Label | Pitch | Independent Reference Decision | `d1` (mm) | `d2` (mm) | `delta` (mm) | Audit Verdict | `polarity_decisions` | Comparison |
|---|---|---|---|---:|---:|---:|---|---|---|
| `0.40 mm` aligned (`y=1.5`) | `+` | 0.40 mm | Clear match (pin 1 `VIN`) | 1.5000 | 1.5524 | 0.0524 | Fail: ambiguous | `unassessed` | False alarm (0.5 mm limit) |
| `0.40 mm` swapped (`y=1.5`) | `+` | 0.40 mm | Clear contradiction (pin 2 `GND`) | 1.5000 | 1.5524 | 0.0524 | Fail: ambiguous | `unassessed` | Caught (fail-closed) |
| `0.40 mm` equidistant (`y=1.5`) | `+` | 0.40 mm | Ambiguous (midpoint) | 1.5133 | 1.5133 | 0.0000 | Fail: ambiguous | `unassessed` | Agreement |
| `0.40 mm` end-aligned (`y=0`) | `+` | 0.40 mm | Clear match (pin 1 `VIN`) | 1.5000 | 1.9000 | 0.4000 | Fail: ambiguous | `unassessed` | False alarm (0.5 mm limit) |
| `0.40 mm` end-swapped (`y=0`) | `GND` | 0.40 mm | Clear contradiction (pin 1 `VIN`) | 1.5000 | 1.9000 | 0.4000 | Fail: ambiguous | `unassessed` | Caught (fail-closed) |
| `0.50 mm` aligned (`y=1.5`) | `+` | 0.50 mm | Clear match (pin 1 `VIN`) | 1.5000 | 1.5811 | 0.0811 | Fail: ambiguous | `unassessed` | False alarm (0.5 mm limit) |
| `0.50 mm` swapped (`y=1.5`) | `+` | 0.50 mm | Clear contradiction (pin 2 `GND`) | 1.5000 | 1.5811 | 0.0811 | Fail: ambiguous | `unassessed` | Caught (fail-closed) |
| `0.50 mm` equidistant (`y=1.5`) | `+` | 0.50 mm | Ambiguous (midpoint) | 1.5207 | 1.5207 | 0.0000 | Fail: ambiguous | `unassessed` | Agreement |
| `0.50 mm` end-aligned (`y=0`) | `+` | 0.50 mm | Clear match (pin 1 `VIN`) | 1.5000 | 2.0000 | 0.5000 | Fail: ambiguous | `unassessed` | False alarm (inclusive `<= 0.500 mm`) |
| `0.50 mm` end-swapped (`y=0`) | `GND` | 0.50 mm | Clear contradiction (pin 1 `VIN`) | 1.5000 | 2.0000 | 0.5000 | Fail: ambiguous | `unassessed` | Caught (fail-closed) |
| `0.65 mm` aligned (`y=1.5`) | `+` | 0.65 mm | Clear match (pin 1 `VIN`) | 1.5000 | 1.6348 | 0.1348 | Fail: ambiguous | `unassessed` | False alarm (0.5 mm limit) |
| `0.65 mm` swapped (`y=1.5`) | `+` | 0.65 mm | Clear contradiction (pin 2 `GND`) | 1.5000 | 1.6348 | 0.1348 | Fail: ambiguous | `unassessed` | Caught (fail-closed) |
| `0.65 mm` equidistant (`y=1.5`) | `+` | 0.65 mm | Ambiguous (midpoint) | 1.5348 | 1.5348 | 0.0000 | Fail: ambiguous | `unassessed` | Agreement |
| `0.65 mm` end-aligned (`y=0`) | `+` | 0.65 mm | Clear match (pin 1 `VIN`) | 1.5000 | 2.1500 | 0.6500 | Pass | `positive` | Agreement |
| `0.65 mm` end-swapped (`y=0`) | `GND` | 0.65 mm | Clear contradiction (pin 1 `VIN`) | 1.5000 | 2.1500 | 0.6500 | Fail: contradictory | `positive` | Agreement |
| `0.80 mm` aligned (`y=1.5`) | `+` | 0.80 mm | Clear match (pin 1 `VIN`) | 1.5000 | 1.7000 | 0.2000 | Fail: ambiguous | `unassessed` | False alarm (0.5 mm limit) |
| `0.80 mm` swapped (`y=1.5`) | `+` | 0.80 mm | Clear contradiction (pin 2 `GND`) | 1.5000 | 1.7000 | 0.2000 | Fail: ambiguous | `unassessed` | Caught (fail-closed) |
| `0.80 mm` equidistant (`y=1.5`) | `+` | 0.80 mm | Ambiguous (midpoint) | 1.5524 | 1.5524 | 0.0000 | Fail: ambiguous | `unassessed` | Agreement |
| `0.80 mm` end-aligned (`y=0`) | `+` | 0.80 mm | Clear match (pin 1 `VIN`) | 1.5000 | 2.3000 | 0.8000 | Pass | `positive` | Agreement |
| `0.80 mm` end-swapped (`y=0`) | `GND` | 0.80 mm | Clear contradiction (pin 1 `VIN`) | 1.5000 | 2.3000 | 0.8000 | Fail: contradictory | `positive` | Agreement |
| `1.00 mm` aligned (`y=1.5`) | `+` | 1.00 mm | Clear match (pin 1 `VIN`) | 1.5000 | 1.8028 | 0.3028 | Fail: ambiguous | `unassessed` | False alarm (0.5 mm limit) |
| `1.00 mm` swapped (`y=1.5`) | `+` | 1.00 mm | Clear contradiction (pin 2 `GND`) | 1.5000 | 1.8028 | 0.3028 | Fail: ambiguous | `unassessed` | Caught (fail-closed) |
| `1.00 mm` equidistant (`y=1.5`) | `+` | 1.00 mm | Ambiguous (midpoint) | 1.5811 | 1.5811 | 0.0000 | Fail: ambiguous | `unassessed` | Agreement |
| `1.00 mm` end-aligned (`y=0`) | `+` | 1.00 mm | Clear match (pin 1 `VIN`) | 1.5000 | 2.5000 | 1.0000 | Pass | `positive` | Agreement |
| `1.00 mm` end-swapped (`y=0`) | `GND` | 1.00 mm | Clear contradiction (pin 1 `VIN`) | 1.5000 | 2.5000 | 1.0000 | Fail: contradictory | `positive` | Agreement |
| `1.27 mm` aligned (`y=1.5`) | `+` | 1.27 mm | Clear match (pin 1 `VIN`) | 1.5000 | 1.9654 | 0.4654 | Fail: ambiguous | `unassessed` | False alarm (0.5 mm limit) |
| `1.27 mm` swapped (`y=1.5`) | `+` | 1.27 mm | Clear contradiction (pin 2 `GND`) | 1.5000 | 1.9654 | 0.4654 | Fail: ambiguous | `unassessed` | Caught (fail-closed) |
| `1.27 mm` equidistant (`y=1.5`) | `+` | 1.27 mm | Ambiguous (midpoint) | 1.6289 | 1.6289 | 0.0000 | Fail: ambiguous | `unassessed` | Agreement |
| `1.27 mm` end-aligned (`y=0`) | `+` | 1.27 mm | Clear match (pin 1 `VIN`) | 1.5000 | 2.7700 | 1.2700 | Pass | `positive` | Agreement |
| `1.27 mm` end-swapped (`y=0`) | `GND` | 1.27 mm | Clear contradiction (pin 1 `VIN`) | 1.5000 | 2.7700 | 1.2700 | Fail: contradictory | `positive` | Agreement |
| `2.54 mm` aligned (`y=1.5`, control) | `+` | 2.54 mm | Clear match (pin 1 `VIN`) | 1.5000 | 2.9498 | 1.4498 | Pass | `positive` | Agreement |
| `2.54 mm` swapped (`y=1.5`, control) | `+` | 2.54 mm | Clear contradiction (pin 2 `GND`) | 1.5000 | 2.9498 | 1.4498 | Fail: contradictory | `ground` | Agreement |
| `2.54 mm` equidistant (`y=1.5`, control) | `+` | 2.54 mm | Ambiguous (midpoint) | 1.9654 | 1.9654 | 0.0000 | Fail: ambiguous | `unassessed` | Agreement |
| `2.54 mm` `TB1` control (`0.182 mm` diff) | `+` | 2.54 mm | Ambiguous (shifted near midpoint) | 2.2825 | 2.4645 | 0.1820 | Fail: ambiguous | `unassessed` | Agreement |

### 4.3 Boundary, Same-Net vs Different-Net, Rotation, and Back-Side Mirror Cases

| Case | Label | Pitch | Independent Reference Decision | `d1` (mm) | `d2` (mm) | `delta` (mm) | Audit Verdict | `polarity_decisions` | Comparison |
|---|---|---|---|---:|---:|---:|---|---|---|
| Boundary collinear (`0.49 mm`) | `+` | 2.00 mm | Below 0.50 mm limit (ambiguous by rule) | 0.7550 | 1.2450 | 0.4900 | Fail: ambiguous | `unassessed` | Agreement |
| Boundary collinear (`0.50 mm`) | `+` | 2.00 mm | At 0.50 mm limit (inclusive fail-closed) | 0.7500 | 1.2500 | 0.5000 | Fail: ambiguous | `unassessed` | Agreement |
| Boundary collinear (`0.51 mm`) | `+` | 2.00 mm | Above 0.50 mm limit (clear match) | 0.7450 | 1.2550 | 0.5100 | Pass | `positive` | Agreement |
| Boundary collinear swapped (`0.51 mm`) | `GND` | 2.00 mm | Clear contradiction (`GND` on `VIN`) | 0.7450 | 1.2550 | 0.5100 | Fail: contradictory | `positive` | Agreement |
| Boundary off-axis `1.27 mm` (`0.49 mm`) | `+` | 1.27 mm | Below 0.50 mm limit | 1.4008 | 1.8908 | 0.4900 | Fail: ambiguous | `unassessed` | Agreement |
| Boundary off-axis `1.27 mm` (`0.50 mm`) | `+` | 1.27 mm | At 0.50 mm limit (inclusive fail-closed) | 1.3629 | 1.8629 | 0.5000 | Fail: ambiguous | `unassessed` | Agreement |
| Boundary off-axis `1.27 mm` (`0.51 mm`) | `+` | 1.27 mm | Above 0.50 mm limit (clear match) | 1.3263 | 1.8363 | 0.5100 | Pass | `positive` | Agreement |
| `1.27 mm` 4-pin same-net (`+5V,+5V,GND,GND`) | `+5V` | 1.27 mm | Clear match (adjacent pad 2 same net `+5V`) | 1.5000 | 2.9498 | 1.4498 | Pass | `positive` | Agreement |
| `1.27 mm` 4-pin same-net swapped | `GND` | 1.27 mm | Clear contradiction (`GND` over `+5V` pair) | 1.5000 | 2.9498 | 1.4498 | Fail: contradictory | `positive` | Agreement |
| `1.27 mm` 4-pin diff-net (`+5V,SIG1,GND,GND`) | `+5V` | 1.27 mm | Clear match (pad 2 different net `SIG1`) | 1.5000 | 1.9654 | 0.4654 | Fail: ambiguous | `unassessed` | False alarm (0.5 mm limit) |
| `0.65 mm` 4-pin same-net (`+5V,+5V,GND,GND`, `y=1.2`) | `+5V` | 0.65 mm | Clear match (pad 2 skipped, `p2` = pad 3) | 1.2000 | 1.7692 | 0.5692 | Pass | `positive` | Agreement |
| `0.65 mm` 4-pin diff-net (`+5V,SIG1,GND,GND`, `y=1.2`) | `+5V` | 0.65 mm | Clear match (pad 2 `SIG1` at 0.65 mm) | 1.2000 | 1.3647 | 0.1647 | Fail: ambiguous | `unassessed` | False alarm (0.5 mm limit) |
| `0.50 mm` 2-pin all-same-net (`GND,GND`) | `GND` | 0.50 mm | Clear match (all pads `GND`) | 1.5207 | — | — | Pass | `ground` | Agreement |
| `0.50 mm` 2-pin all-same-net swapped (`GND,GND`) | `+` | 0.50 mm | Clear contradiction (`+` on `GND` connector) | 1.5207 | — | — | Fail: contradictory | `ground` | Agreement |
| `0.80 mm` 2-pin distinct ground nets (`GND,PGND`) | `GND` | 0.80 mm | Distinct nets (`GND` vs `PGND`) | 1.5000 | 1.7000 | 0.2000 | Fail: ambiguous | `unassessed` | Fail-closed (distinct net names) |
| `1.27 mm` rotated `90° / 180° / 270°` (`F.Cu`/`F.SilkS`, `y=1.0`) | `+` / `GND` | 1.27 mm | Clear match (aligned) / contradiction (swapped) | 1.0000 | 1.6164 | 0.6164 | Pass (aligned) / Fail: contradictory (swapped) | `positive` / `ground` | Agreement across all 3 rotations |
| `1.27 mm` rotated `90° / 180° / 270°` (`B.Cu`/`B.SilkS`, `justify left mirror`) | `V+` | 1.27 mm | Clear match (mirrored onto `VIN`) | 1.0000 | 1.6164 | 0.6164 | Pass | `positive` | Agreement across all 3 rotations |
| `1.27 mm` rotated `90° / 180° / 270°` (`B.Cu`/`B.SilkS`, unmirrored `justify left`) | `V+` | 1.27 mm | Clear contradiction (centroid lands on `GND`) | 1.0040 | 1.6881 | 0.6841 | Fail: contradictory | `ground` | Agreement across all 3 rotations |
| `0.50 / 0.80 mm` rotated `0° / 90° / 180° / 270°` (`B.Cu`/`B.SilkS`, `y=1.5`) | `+` | 0.50 / 0.80 mm | Clear match (`y=1.5`, rotationally invariant) | 1.5000 | 1.5811 / 1.7000 | 0.0811 / 0.2000 | Fail: ambiguous | `unassessed` | Rotationally invariant (<1e-6 um); false alarm under 0.5 mm limit |

## 5. Summary of False Alarms and Missed Contradictions by Pitch

All counts below preserve the unchanged `0.500 mm` ambiguity limit (`polarity_tie_margin_um = 500.0`). "False alarms" count clear-match labels that the audit flags as ambiguous (`PolarityLabelMismatch`, `unassessed`); "Missed contradictions" count clear-contradiction (swapped) labels that silently pass.

| Pitch | Clear-Match Cases Tested | False Alarms (Flagged Ambiguous) | Clear-Contradiction Cases Tested | Missed Contradictions (Silent Passes) | Ambiguous Reference Cases Tested | Ambiguous Cases Caught |
|---|---:|---:|---:|---:|---:|---:|
| `0.40 mm` | 2 | 2 (100% — impossible for `delta > 0.50 mm`) | 2 | **0** (both fail-closed) | 1 | 1 (100%) |
| `0.50 mm` | 3 | 2 (67% — only all-same-net passes; different-net always `<= 0.50 mm`) | 3 | **0** (1 contradictory, 2 fail-closed) | 1 | 1 (100%) |
| `0.65 mm` (incl. `esp_prog` `USB1`) | 6 | 4 (67% — perpendicular/legend offsets fail; end-aligned & same-net pair pass) | 4 | **0** (1 contradictory, 3 fail-closed) | 1 | 1 (100%) |
| `0.80 mm` | 3 | 2 (67% — `y=1.5` fails; end-aligned passes) | 2 | **0** (1 contradictory, 1 fail-closed) | 1 | 1 (100%) |
| `1.00 mm` | 2 | 1 (50% — `y=1.5` fails; end-aligned passes) | 2 | **0** (1 contradictory, 1 fail-closed) | 1 | 1 (100%) |
| `1.27 mm` | 8 | 2 (25% — `y=1.5` diff-net fails; `y <= 1.326 mm`, end-aligned, same-net pair, and rotated `B.SilkS` pass) | 6 | **0** (5 contradictory, 1 fail-closed) | 3 (midpoint + 0.49/0.50) | 3 (100%) |
| `2.00 mm` (boundary) | 1 | 0 (0%) | 1 | **0** (contradictory) | 2 (0.49 / 0.50) | 2 (100%) |
| `2.54 mm` (incl. `lvds_converter_dualclk` & `TB1`) | 7 | **0 (0%)** | 1 | **0** (contradictory) | 2 (midpoint + `TB1` 0.182 mm) | 2 (100%) |
| **Total** | **32** | **13** | **21** | **0** | **12** | **12 (100%)** |

### Key Conclusions

1. **Zero missed contradictions (`0 / 21`) and zero silent passes on ambiguous evidence (`12 / 12` caught):** Keeping the `0.500 mm` limit guarantees fail-closed safety across every pitch from `0.40 mm` through `2.54 mm`, all rotations (`0° / 90° / 180° / 270°`), and mirrored `B.SilkS` / `B.Cu` markings.
2. **Documented disagreement without changing the `0.500 mm` limit:** Under the fixed `0.500 mm` Euclidean tie margin, visually unambiguous silkscreen labels on fine-pitch connectors (`<= 1.27 mm` at standard `1.5 mm` perpendicular offset, and `<= 0.50 mm` at any placement — including both `VBUS` at `0.131 mm` and `GND` at `0.182 mm` on `esp_prog` `USB1`) are flagged as ambiguous (`13 / 32` clear-match cases, `0 / 7` at `2.54 mm`). Any future reduction of these false alarms would require evidence beyond Euclidean pad-center distance (such as ordered pinout-row matching or leader lines) rather than lowering the `0.500 mm` distance threshold.
