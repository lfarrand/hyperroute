# Plan Item 1087: Converter Topology and Supply Evidence Record

- **Date:** 2027-01-02
- **Base commit:** `cc7cdce8` (`origin/main`)
- **Scope:** Reproducible pin, net, topology, and decoupling-supply evidence for Plan Item 1087 (no wall-clock speed claims; deterministic functional and audit outputs only).

## Summary of Findings and Changes

1. **Separate assertions for topology, loop terminals, and input-capacitor state (`src/region_infer.cpp`, `src/commutation_loop.cpp`):**
   - `infer_commutation_loops()` now verifies converter topology (single-winding vs multi-winding magnetic part, external step-up boost diode, synchronous boost output pin, inverting inductor-to-ground, SEPIC/Ćuk coupling capacitor, or inductor-free switching driver) before choosing the loop label and loop terminals.
   - For `boost_external_diode`, `check_input_capacitor()` reports the converter IC as `converter_ref` and the external diode as `external_diode_ref` (instead of swapping them).
2. **Coupled-winding / multi-winding Ćuk guard (`src/region_infer.cpp`):**
   - Previously (`item 380`), `inductor_other_nets` pooled every non-switch net on every inductor pin, so `coupling_capacitor()` skipped nets belonging to the *other winding* of a 4-pin coupled inductor (`L1`). When the converter's `VIN` pin sat off the inductor net (for example behind a filter bead `FB1` on `VIN_F`), a coupled-inductor Ćuk stage could false-pass or false-warn as `buck_monolithic`.
   - `infer_commutation_loops()` now separates single-winding inductors (`single_winding_other_nets`, excluding unconnected and explicit mechanical/shield pads such as `SHIELD`/`MP`/`MTG`) from multi-winding inductors and transformers (`multi_winding_inductors`, any `L*` with `> 2` electrical nets or transformer `T*`).
   - `find_coupling_capacitor()` only skips `single_winding_other_nets`, so nets on secondary windings of a shared magnetic part are always inspected. Multi-winding stages classify as `cuk_coupled`, `sepic_coupled`, or `coupled_inductor_uncertain`, and always report `input_capacitor.state = not_known` with an explicit reason naming both the coupling path and the multi-winding magnetic part.
3. **Supply evidence and explicit declaration precedence (`src/teardrops.cpp`):**
   - `audit_decoupling_proximity()` previously relied solely on canonical net names (`is_canonical_supply_net`) plus `explicit_supply_nets`, missing non-canonical converter supply rails such as `Spare1` under automatic selection while also letting canonical ground names override `explicit_supply_nets`.
   - Precedence is now: `excluded_nets` / `explicit_ground_nets` > `explicit_supply_nets` > canonical ground > canonical supply / positive IC power-pin evidence (`is_positive_decoupling_supply_pin`, active only when `use_canonical_net_names == true`).
   - An unrelated signal named `Spare1` (for example GPIO, `SPARE1`, or untyped signal pins, even with a filter capacitor to ground) is never promoted to a supply net automatically. Non-power pins on an inferred non-canonical supply net (such as an MCU `EN` monitor pin on `Spare1`) are not falsely audited as IC supply pins.

## Reproducible Board Cases

Commands used for live board checks (deterministic `1t == 4t` byte-identical JSON verified on every run):

```sh
hyperroute --pcb-in <board.kicad_pcb> --audit-json <out_1t.json> --threads 1
hyperroute --pcb-in <board.kicad_pcb> --audit-json <out_4t.json> --threads 4
cmp -s <out_1t.json> <out_4t.json>
```

### 1. `U4` (`LT1373`) on `flat_hierarchy` and `pic_programmer`

- **Boards:**
  - `bench/corpus/krt/flat_hierarchy.kicad_pcb` (in-repo KRT corpus; unrouted).
  - `/Applications/KiCad/demos/pic_programmer/pic_programmer.kicad_pcb` (KiCad 10.0.9 demo; routed tracks with unrefilled `GND` zone).
- **Pin and net evidence (identical netlist on both boards):**
  - `U4` (`LT1373`, DIP-8):
    - pad `1` (`Vc` / `Vc_1`, `input`): `Net-(U4-Vc)`
    - pad `2` (`FB+` / `FB+_2`, `input`): `Net-(U4-FB+)`
    - pad `3` (`FB-` / `FB-_3`, `passive+no_connect`): `unconnected-(U4-FB--Pad3)`
    - pad `4` (`S/S` / `S/S_4`, `passive+no_connect`): `unconnected-(U4-S{slash}S-Pad4)`
    - pad `5` (`Vin` / `Vin_5`, `power_in`): `VCC`
    - pad `6` (`GND_S` / `GND_S_6`, `input`): `GND`
    - pad `7` (`GND` / `GND_7`, `input`): `GND`
    - pad `8` (`Vsw` / `Vsw_8`, `input`): `Net-(D10-A)`
  - `L1` (`22uH`): pad `1` on `Net-(D10-A)`, pad `2` on `VCC` (single-winding inductor between switching node and `VCC`).
  - `D10` (`SCHOTTKY`, rectifier): pad `1` (`K` / `K_1`) on `VPP`, pad `2` (`A` / `A_2`) on `Net-(D10-A)` (step-up boost diode).
  - `C3` (`22uF/25V` polarized): pad `1` on `VPP`, pad `2` on `GND` (output capacitor of the boost commutation loop).
  - `C1` (`100uF`), `C6` (`100nF`): `VCC` to `GND` (input rail).
- **Before (`cc7cdce8`):**
  - `topology = "buck_monolithic"`, `name = "buck_monolithic:Net-(D10-A)"`, `high_switch_ref = "U4"`, `low_switch_ref = "U4"`, `supply_net = "VCC"`, `return_net = "GND"`, `input_cap_ref = "C1"`, `input_capacitor.state = "not_checked"`, `reason = "the inductor connects to the supply net, thus this is a step-up stage"`.
  - Defect: loop was labeled `buck_monolithic` on the input rail `VCC` despite positive step-up evidence from both `L1` (`VCC`) and `D10` (`A` on `Net-(D10-A)`, `K` on `VPP`).
- **After (Plan Item 1087):**
  - `topology = "boost_external_diode"`, `name = "boost_external_diode:Net-(D10-A)"`, `high_switch_ref = "D10"`, `low_switch_ref = "U4"`, `supply_net = "VPP"`, `switch_net = "Net-(D10-A)"`, `return_net = "GND"`, `input_cap_ref = "C3"`, `inductor_ref = "L1"`.
  - `low_switch_evidence = "D10 has its anode on Net-(D10-A) and its cathode on VPP"`.
  - `input_capacitor.state = "not_checked"`, `converter_ref = "U4"`, `external_diode_ref = "D10"`, `reason = "the anode of D10 is on the switching net, thus this is a step-up stage"`.
  - Determinism: `1t == 4t` byte-identical on both `flat_hierarchy` and `pic_programmer`.

### 2. Four Motor-Driver Loops on `splitflap_driver`

- **Board:** `bench/corpus/krt/splitflap_driver.kicad_pcb` (in-repo KRT corpus; unrouted).
- **Pin and net evidence:**
  - Zero inductors (`L*` / `T*`) exist anywhere on the board.
  - Four `TPL7407L` 7-channel low-side driver ICs (`U2`, `U6`, `U8`, `U10`, SOIC-16):
    - pad `7`, `8`: `GND`
    - pad `9` (`COM`): `+12V`
    - pads `1..6`: logic inputs `/MOTOR_*_PHASE_*` (from 74HC595 shift registers, classified `control_or_enable`)
    - pads `11..16`: switched motor phase outputs `/OUT_*_PHASE_*` (wired to motor connectors `J3`, `J5`, `J6`, `J7`, `J12`, `J13`, classified `switching_node`)
  - Local `+12V`/`GND` decoupling capacitors: `C1` (nearest `U2`), `C10` (nearest `U6`), `C9` (nearest `U8`), `C12` (nearest `U10`), plus bulk `C3` (`100uF`).
- **Before (`cc7cdce8`):**
  - All 4 loops were falsely labeled `buck_monolithic` (`buck_monolithic:/OUT_A_PHASE_A`, `buck_monolithic:/OUT_B_PHASE_C`, `buck_monolithic:/OUT_D_PHASE_A`, `buck_monolithic:/OUT_E_PHASE_C`), while `input_capacitor.reason` said `"no inductor is on the switching net"`.
- **After (Plan Item 1087):**
  - All 4 loops are labeled `half_bridge` (`half_bridge:/OUT_A_PHASE_A` on `U2`/`C1`, `half_bridge:/OUT_B_PHASE_C` on `U6`/`C10`, `half_bridge:/OUT_D_PHASE_A` on `U8`/`C9`, `half_bridge:/OUT_E_PHASE_C` on `U10`/`C12`).
  - `inductor_ref = ""` on all 4 loops (no inductor invented).
  - `supply_net = "+12V"`, `return_net = "GND"`, `high_switch_ref == low_switch_ref`, `input_capacitor.state = "not_checked"`, `reason = "no inductor is on the switching net"`.
  - Determinism: `1t == 4t` byte-identical.

### 3. Separate Decoupling Review for `U5` on Olimex `ESP32-PoE-ISO_Rev_N1.kicad_pcb`

- **Fixture availability:** `ESP32-PoE-ISO_Rev_N1.kicad_pcb` (`OLIMEX/ESP32-POE-ISO` at commit `c19307ec`) is an external third-party board and is **not vendored** in `bench/` or `tests/` in this repository. It cannot be audited directly offline without fetching the external file.
- **Faithful synthetic reproduction (`tests/test_converter_input_cap.cpp`, `item 1087: synthetic ESP32-PoE-ISO U5/C27/D5 and Spare1 supply vs unrelated signal`):**
  - `U5` (`TX4138`, SOIC-8): pad `3` (`Vin`, `power_in`) on `Spare1`, pad `1` (`SW`, `output`) on `Net-(U5-SW)`, pad `2` (`GND`, `power_in`) on `GND`, pad `4` (`FB`, `input`) on `Net-(U5-FB)`.
  - `L1` (`47uH`): `Net-(U5-SW)` to `+5V_EXT`; `D5` (`SS510`): `K` on `Net-(U5-SW)`, `A` on `GND`; `C27` (`15uF/100V`, `OLIMEX_RCLC-FP:CPOL-RM2.5mm`, polarized): `Spare1` to `GND`, routed copper distance `10.8 mm`.
  - Control converter `U7` (`SY8089`) on `+5V_EXT` with ceramic `C6` (`10uF X7R`) at `1.9 mm`.
  - Secondary MCU `U9` with `V_{DD}` (`power_in`) on `+3V3` (decoupled by `C9`) and non-power signal pin `EN` (`input`) tied to `Spare1`.
- **Converter audit result (preserved):**
  - `U5`: `topology = "buck_external_diode"`, `low_switch_ref = "D5"`, `supply_net = "Spare1"`, `input_capacitor.state = "warning"`, `code = "converter-review.no-ceramic-input-capacitor"`, `capacitor_ref = "C27"`, `path_length_mm = 10.8`.
  - `U7`: `topology = "buck_monolithic"`, `input_capacitor.state = "pass"`, `capacitor_ref = "C6"`, `path_length_mm = 1.9`.
- **Separate decoupling review comparison (`audit_decoupling_proximity`):**
  - **Automatic selection (default options):** `Spare1` is discovered via positive supply-pin evidence (`U5` pad `3`, `pinfunction = "Vin"`, `pintype = "power_in"`). Reports `decoupling-review.decoupling-too-far` for `U5` pin `3` (`Spare1`) with nearest cap `C27` at `10.8 mm > 10.0 mm`. Does **not** flag `U9` pin `3` (`EN`, `input`) on `Spare1`.
  - **Explicit supply declaration (`explicit_supply_nets = {"Spare1"}`):** Produces the same `U5` pin `3` / `C27` (`10.8 mm`) finding, and takes precedence even when `use_canonical_net_names = false` or when pin metadata is absent or the net name matches a canonical ground token (`COM`).
  - **Explicit exclusion (`excluded_nets = {"Spare1"}`) / explicit ground (`explicit_ground_nets = {"Spare1"}`):** Overrides automatic positive supply-pin inference cleanly.
  - **Unrelated signal `Spare1` control (`U1` MCU with `PA5` `bidirectional` and `SPARE1` `input` on `Spare1`, filter cap `C2` to `GND`, `ZQ` `power_in` calibration pin on `DDR_ZQ`, and DNP `U2` with `VIN` on `DNP_RAIL`):** Automatic selection does **not** include `Spare1`, `DDR_ZQ`, or `DNP_RAIL` in `identified_supply_nets` (0 false findings).

### 4. Coupled-Inductor Ćuk, SEPIC, and Controls (Synthetic Verification)

| Case | Magnetic / Coupling Fixture | Topology | Loop Terminals (`hi`/`lo`/`sup`/`cap`) | `input_capacitor.state` | Uncertainty / Check Reason |
| --- | --- | --- | --- | --- | --- |
| Coupled Ćuk (input off inductor net, `d = 3 mm` and `12 mm`) | 4-pin `L1` (`{SW, +12V, SW2, -5V}`), `C3` (`SW`-`SW2`), `D1` (`K=GND, A=SW2`), `FB1` (`+12V`-`VIN_F`) | `cuk_coupled` | `U1` / `U1` / `VIN_F` / `C1` | `not_known` (no false pass or warning) | `C3 connects the switching net to SW2...; L1 has multiple windings on the switching net, so the winding assignment is not known` |
| Coupled Ćuk (no diode on `SW2`) | 4-pin `L1` + `C3` only | `coupled_inductor_uncertain` | `U1` / `U1` / `VIN_F` / `C1` | `not_known` | `C3 connects the switching net to SW2...; L1 has multiple windings...` |
| Coupled SEPIC (`d = 3 mm`) | 4-pin `L1` (`{SW, +12V, SW2, GND}`), `C3`, `D1` (`A=SW2, K=+5V_OUT`) | `sepic_coupled` | `U1` / `U1` / `VIN_F` / `C1` | `not_known` | `C3 connects the switching net to SW2...; L1 has multiple windings...` |
| Flyback transformer `T1` | 4-pin `T1` (`{SW, +12V, SEC_A, SEC_B}`), no `C3` | `coupled_inductor_uncertain` | `U1` / `U1` / `VIN_F` / `C1` | `not_known` | `T1 has multiple windings on the switching net, so the converter topology is not known` |
| Separate-winding Ćuk | 2-pin `L1`, 2-pin `L2` (`SW2`-`-5V`), `C3`, `D1` (`K=GND, A=SW2`) | `cuk` | `U1` / `U1` / `VIN_F` / `C1` | `not_known` | `C3 connects the switching net to SW2, which has D1...` |
| Separate-winding SEPIC (input off `L1` vs on `L1`) | 2-pin `L1`, 2-pin `L2` (`SW2`-`GND`), `C3`, `D1` (`A=SW2, K=+5V_OUT`) | `sepic` | `U1` / `U1` / `VIN_F` or `+12V` / `C1` | `not_known` (off `L1`), `not_checked` (on `L1`) | Coupling cap reason (off `L1`) / inductor on supply net (on `L1`) |
| Shielded single-winding buck control | 3-pin `L1` (`{SW, +3V3}` + `SHIELD` on `GND`) | `buck_monolithic` | `U1` / `U1` / `Spare1` / `C1` | `pass` (`3 mm`) / `warning` (`12 mm`) | Mechanical shield pad excluded from winding count |
| Bootstrap & RC snubber controls | `C3` to `BST` pin (`+/- D4`) or `C3`+`R1` to `GND` | `buck_monolithic` | `U1` / `U1` / `Spare1` / `C1` | `pass` (`3 mm`) / `warning` (`12 mm`) | Preserved unchanged |

### 5. Remaining Corpus Converters (Regression Check)

Across the remaining KRT boards with inferred switching loops (`orangecrab_ext_pll`: 3 loops; `rp2350_fpga_eensy_prePlane`: 1 loop; `ulx3s`: 3 loops), all 7 existing `buck_monolithic` loops and their `not_known` reasons remain unchanged, with `0` false `converter-review` warnings across all audited corpus boards.
