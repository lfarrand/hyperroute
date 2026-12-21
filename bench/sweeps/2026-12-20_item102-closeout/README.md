# Item 102. Closeout verification for placement intent and circuit inference

20 December 2026. This check verifies the item 102 closeout changes on `origin/main`
(`2807a63d`) in native WSL Ubuntu ext4 storage with KiCad `10.0.9`.

## Environment and inputs

- Operating system: Linux WSL2 Ubuntu 24.04 on native ext4.
- Compilers: Clang `18.1.3` (`-O3 -Wshadow -Werror`) and GCC `g++` (`-O3 -Wsequence-point -Werror`).
- KiCad CLI version: `10.0.9`; KiCad `pcbnew` version: `10.0.9`.
- Every board and synthetic circuit ran twice per reader to confirm byte-identical JSON output.
- For the six public Antmicro boards (`7f4b27e7`), each original file passed its SHA-256
  and `pcbnew` pad check before non-electrical copper tracks, zones, and vector artwork
  (`fp_line`, `fp_poly`, `fp_arc`, `fp_circle`, `fp_rect`, `model`, `segment`, `arc`, `via`,
  `zone`, `gr_*`, `dimension`, `generated`) were stripped in a temporary copy so the boards
  fit within the item 164 4,000,000-node S-expression parser limit (`src/kicad_pcb.cpp`).
  Every recorded footprint, pad, net, pin function, value, and DNP attribute was re-verified
  with KiCad `10.0.9` `pcbnew` before inference ran.

## Circuit-model changes verified

1. **DNP exclusion on switch-node topology (`src/region_infer.cpp`).**
   `is_topological_switching_node()` skips unfitted (`is_dnp == true`) components, so DNP
   inductors and DNP drivers supply no active switch-node evidence.
2. **Bootstrap circuit generalizations (`src/region_infer.cpp`).**
   `infer_bootstrap_relations()` matches numbered and channelized bootstrap tokens
   (`BOOT_23`, `CH_BOOT`, `BST_A`, `BST1`, `VBST1`, `VBOOT1`), recognizes Kelvin `PHASE` /
   `PHASE_<n>` return pins on drivers that own an active switching node, and traces fitted
   two-hop series bootstrap resistors (`R_boot <= 100 ohm`) through a non-global intermediate
   net. Multiplexed `GPIO` pins (`GPIO0/BOOT`), MCU boot straps (`BOOT0`, `BOOT1`,
   `BOOT_MODE`, `BOOT_BTN`), unfitted parts, and resistors above `100 ohm` are excluded.
3. **General switch-node topology and motor phase control separation (`src/region_infer.cpp`).**
   - `is_switch_pin_function()` matches pin-number-suffixed switch functions (`Vsw_8`,
     `SW_5`, `SW_7`, `VREG_LX_48`, `PHASE_24`).
   - `is_topological_switching_node()` recognizes unnamed multi-pad or output-sensed buck
     converter ICs bridging a fitted two-pin power inductor to a power rail or bulk output
     capacitor (with no shunt decoupling capacitor to ground on the switch node), while
     rejecting LC supply filters.
   - `is_logic_phase_control_net()` separates IC-to-IC `PHASE` logic control inputs (no
     inductor, power FET/diode, capacitor, load connector, or switch pin function) as
     `control_or_enable` from high-current switched phase outputs (`switching_node`).
   - General regulator and power-driver families (`ME62`, `FAN53`, `LT13`, `TPL7407`,
     `ULN2003`, `ULN2803`), `LATCH` control tokens, `MOTOR` power connectors, and the
     fine-pitch digital penalty guard for power regulator ICs refine domain classification
     without changing default routing or `src/power_planes.cpp` rail alignment.

## Verification results

| Suite | Scope | Baseline (`6f374714`) | Closeout (`2026-12-20`) |
|---|---|---|---|
| Synthetic PHASE/series/DNP/strap controls (`2026-12-19_item102-phase`) | 20 synthetic boards | `5` match, `6` miss, `0` FP, `9` neg | `9` match, `2` miss (no fitted inductor), `0` FP, `9` neg |
| Public Antmicro boards (`2026-12-19_item102-positive`) | 6 boards (`15` direct, `6` PHASE, `1` fitted series, `1` DNP series) | `15/22` fitted (`0` PHASE, `0` series) | `22/22` fitted (`15/15` direct, `6/6` PHASE, `1/1` DDR4 series `R35->C35`), `0` on DNP LPDDR4 `C191`, plus `1` verified real `LT1616` bootstrap (`C215`/`U10` on Jetson) |
| Bootstrap negative controls (`2026-12-19_item102-bootstrap`) | 22 controls on 8 of 29 boards | `22/22` pass, `0` relations, `6/10` converter switches | `22/22` pass (`11` cap, `10` switch, `1` button), `0` relations across all 29 boards, `10/10` converter switches |
| Item 47 sample verification (`fb_t2q_human`, `glasgow_revC`, `ulx3s`) | Frozen item 175 labels | `13/13` parts, `7/7` regions, `11/11` nets (`3/3` conv, `8/8` other) | `13/13` parts, `7/7` regions, `11/11` nets (`3/3` conv, `8/8` other) |
| Item 47 sample calibration (`esp_prog`, `splitflap_driver`) | Frozen item 175 labels | `2/19` parts, `1/7` regions, `31/56` nets (`24/24` motor, `8/32` other) | `17/19` parts, `3/7` regions, `56/56` nets (`24/24` motor, `32/32` other) |
| All 29 boards calibration | Frozen item 175 labels | `34/58` parts, `8/24` regions, `48/78` nets (`1/5` conv, `24/24` motor, `25/49` other) | `53/58` parts, `12/24` regions, `77/78` nets (`5/5` conv, `24/24` motor, `49/49` other) |
| All 29 boards verification | Frozen item 175 labels | `49/66` parts, `23/35` regions, `49/54` nets (`5/5` conv, `49/49` other) | `49/66` parts, `23/35` regions, `49/54` nets (`5/5` conv, `49/49` other) |

Notes on individual controls:
- On `direct_choke_dnp` (`L1` marked DNP), `N2` now classifies as `digital_signal` with `0`
  bootstrap relations, matching `direct_no_choke` because DNP inductor pads no longer supply
  switch-node evidence.
- On `jetson-agx-thor-baseboard`, the additional reported relation `C215` (`10nF`) on `U10`
  (`LT1616`, pin `1` `BOOST_1` on `/DCDC/FAN_DCDC_BST`, pin `6` `SW_6` on `/DCDC/FAN_DCDC_SW`
  driving `L9` `33uH`) was verified via KiCad `10.0.9` `pcbnew` as a fitted bootstrap capacitor.
- Zero regression occurred on the frozen verification split (`13/13` parts, `7/7` regions,
  `11/11` nets on the item 47 sample; `49/66` parts, `23/35` regions, `49/54` nets across all
  29 boards).

## Scope limits

- Placement limits are supplied by the caller in C++ (`BoardAuditOptions::placement_intent`);
  no new CLI options were added.
- Loop area measures simple pad-centre polygons rather than routed copper return paths
  (physical commutation-loop copper geometry is item 196).
- No full-board routing, PC timing benchmark, or live KiCad DRC gate ran in this task because
  default routing did not change.
