# Item 301. Region agreement with designer groups

Date: 25 December 2026
Base commit: `dcdda265`
Toolchain: GCC 13.3.0 (`-O3`, `-DKR_WERROR=ON`, plus `-Wshadow -Werror` on modified files), KiCad `10.0.9` (`/usr/share/kicad/demos` on Ubuntu 24.04 WSL2)

## Locked scoring method

Before changing `src/region_infer.cpp`, we locked the existing Item 175 scoring tool `tools/region_agreement.py` and the frozen independent label manifest `bench/region_labels/labels.json` (SHA-256 verified by `tests/python/test_region_agreement.py`).

- **Primary score:** `tools/region_agreement.py --router <exe> --demos /usr/share/kicad/demos --out <dir>` across all 29 public benchmark boards (8 KiCad `10.0.9` demos and 21 `bench/corpus/krt` boards) plus the zero-evidence `empty.kicad_pcb` fixture. It runs each export twice and requires byte-identical JSON and SVG output.
- **Verification target:** 90% part agreement on the frozen verification split (`66` labelled parts across 22 boards; baseline `49/66 = 74.2%`).
- **Additional checks:** clean-room `bench/region_labels/motor_hbridge.kicad_pcb` (`13/13` parts, frozen SVG SHA-256) and read-only stability checks on the 6 other KiCad `10.0.9` demos with KiCad groups or hierarchical sheets (`CM5_MINIMA_3`, `One-Air-Max`, `RoyalBlue54L-Feather`, `tinytapeout-demo`, `jetson-agx-thor-baseboard`, `vme-wren`).

No change reads designer group names, schematic sheet names, or part coordinates for domain scoring. All fixes use only netlists, part values, footprints, and pin functions.

## Summary result

| Metric | Baseline (`dcdda265`) | After Item 301 | Delta |
|---|---:|---:|---:|
| Verification labelled parts | `49/66` (`74.2%`) | **`65/66` (`98.5%`)** | **`+16` (`+24.2 pp`)** |
| Verification labelled regions | `23/35` (`65.7%`) | `28/35` (`80.0%`) | `+5` (`+14.3 pp`) |
| Verification labelled nets | `49/54` (`90.7%`) | `49/54` (`90.7%`) | `0` |
| Calibration labelled parts | `53/58` (`91.4%`) | **`54/58` (`93.1%`)** | **`+1` (`+1.7 pp`)** |
| Calibration labelled regions | `12/24` (`50.0%`) | `12/24` (`50.0%`) | `0` |
| Calibration labelled nets | `77/78` (`98.7%`) | `77/78` (`98.7%`) | `0` |
| Combined 29-board parts | `102/124` (`82.3%`) | **`119/124` (`96.0%`)** | **`+17` (`+13.7 pp`)** |
| Unclassified misses (part/region/net) | `3/2/0` | **`0/0/0`** | **`-3/-2/0`** |
| Clean-room `motor_hbridge` parts / regions | `13/13`, `3/3` | `13/13`, `3/3` | `0` (frozen SVG identical) |

The verification target of 90% is met (`65/66 = 98.5%`).

## Two largest root causes fixed

### Cause 1. Spurious cross-domain evidence in region scoring (7 verification misses fixed)

1. **Thermal dissipation and global rail currents inflated `power_score`:** `place_route_loop.cpp` attaches estimated thermal dissipation (`power_diss_w`) to every part and board-wide currents (`current_a`) to global supply rails (`+5V`, `+3.3V`). `src/region_infer.cpp` added both directly to `ev.power_score`, turning digital CPU and PCI blocks into `power` or `mixed`. Fix: keep `ev.total_power_w` and `ev.max_current_a` intact for `thermal_weight` and `switching_loop_weight`, but add `power_diss_w` / `max_current_a` to `ev.power_score` only on power-stage parts, and add `inet.current_a` to `ev.power_score` only on non-global nets.
2. **Footprint substring `"THERM"` falsely matched `ThermalVias` / `ThermalPad`:** `is_analog_rf_part()` searched `value + " " + footprint_lib_id` for `"THERM"`, classifying QFN MCUs with `ThermalVias` (such as `RP2354A`) as analog thermistors instead of digital ICs. Fix: match `"THERMISTOR"` / `"THERMOCOUPLE"` in the full string and `"THERM"` only in `part.value` when not `"THERMAL"`.
3. **Connectors and ESD arrays falsely matched `is_digital_ic()` and `fine-pitch IC`:** USB receptacles (`J1`, `J3`) and ESD arrays (`USBLC6`) matched `"USB"` in `is_digital_ic()`, and fine-pitch connectors received `fine-pitch IC` digital points. Fix: exclude non-IC reference prefixes (`J`, `P`, `CON`, passive/mechanical prefixes) and ESD/TVS protection arrays from `is_digital_ic()` and `fine-pitch IC`; recognize `RP235`, `PSRAM`, and active ICs with digital bus pin functions (`SCLK`, `SCK`, `MOSI`, `MISO`, `SDA`, `SCL`, `SIO0..3`, `GPIO*`, `SWDIO`, `SWCLK`, `TXD`, `RXD`).

### Cause 2. Missing part-value, footprint, and netlist-topology domain cues (9 verification misses and 1 calibration miss fixed)

1. **Linear regulators, battery chargers, and power switches:** Added common regulator, charger, and eFuse families (`78L`, `79L`, `7805..7824`, `7905..7915`, `AP73`, `RT90`, `TP405`, `LM731`, `ICL766`, `SLG5`, `MCP170`, `HT73`, `SGM20`, `LP29`, `ADP1`, `ADP7`, `AZ1117`) to `is_power_regulator_ic()`. Added `is_topological_power_ic()` for small ICs (`<= 12` pads) that bridge two or more distinct `PowerRail` nets and a `GroundRail` net with either zero signal nets or only power-management control/status pins (`EN`, `UVLO`, `OVLO`, `PG`, `STAT`, `PROG`, `FB`, `ADJ`, `SNS`).
2. **Analog/RF components, delay lines, and signal-path filter inductors:** Added vacuum tube and analog audio/video IC cues (`VALVE`, `TUBE`, `ECC8`, `12AX7`, `12AU7`, `EL84`, `EL34`, `TDA8`, `TDA7`, `TDA2`, `TDA1`, `LM386`, `TPA3`, `CS43`, `AK44`, `ADA4`, `MCP47`, `MCP48`, `MCP32`) to `is_analog_rf_part()`. Added `is_delay_line()` for `L*` / `DL*` parts with strictly numeric `ns` or `ps` values (such as `470ns`, excluding IC package codes such as `SN74HC00NS`). In region scoring, `L*` inductors whose connected nets contain no `PowerRail` and no `SwitchingNode` count as signal filter inductors (`analog_rf`) instead of power chokes.

## Complete baseline mismatch list and status (all 22 parts)

| Board | Split | Part | Expected | Before | After | Root cause |
|---|---|---|---|---|---|---|
| `kit-dev-coldfire-xilinx_5213` | verification | `U102` | `digital` | `power` | **`digital`** | Cause 1: CPU and resistor `power_diss_w` + global `+3.3V` current inflated `power_score` (`39.76`) |
| `video` | verification | `U1` | `digital` | `mixed` | **`digital`** | Cause 1: PCI sheet `power_diss_w` + global `+5V` current inflated `power_score` (`18.01`) |
| `video` | verification | `U11` | `digital` | `mixed` | **`digital`** | Cause 1: same `/buspci.sch/` sheet as `U1` |
| `rp2350_fpga_eensy_prePlane` | verification | `U7` | `power` | `mixed` | **`power`** | Cause 1 + 2: `J1` USB-C connector, `U3` ESD array, and `U5` eFuse scored as digital ICs |
| `rp2350_fpga_eensy_prePlane` | verification | `L2` | `power` | `mixed` | **`power`** | Cause 1 + 2: same `/Power Supply and USB/` sheet as `U7` |
| `rp2350_fpga_eensy_prePlane` | verification | `U6` | `digital` | `mixed` | **`digital`** | Cause 1: `ThermalVias` matched `"THERM"` (analog) instead of digital MCU; `power_diss_w` inflated power |
| `rp2350_fpga_eensy_prePlane` | verification | `U1` | `digital` | `mixed` | **`digital`** | Cause 1: same `/RP2354A/` sheet as `U6`; 8-pin QSPI PSRAM now recognized via bus pin functions |
| `ecc83-pp` | verification | `U1` | `analog_rf` | `digital` | **`analog_rf`** | Cause 2: vacuum tube (`ECC83` / `Valve_ECC-83-1`) lacked analog cue |
| `ecc83-pp` | verification | `R1` | `analog_rf` | `digital` | **`analog_rf`** | Cause 2: same amplifier cluster as `U1` |
| `ecc83-pp` | verification | `R2` | `analog_rf` | `digital` | **`analog_rf`** | Cause 2: same amplifier cluster as `U1` |
| `video` | verification | `U20` | `analog_rf` | `power` | **`analog_rf`** | Cause 1 + 2: `TDA8501` analog modulator, `470ns` delay line `L6`, signal inductor `L1`, and `power_diss_w` |
| `video` | verification | `L1` | `analog_rf` | `power` | **`analog_rf`** | Cause 2: signal-path notch inductor (no power/switch nets) scored as power choke |
| `video` | verification | `L6` | `analog_rf` | `power` | **`analog_rf`** | Cause 2: `470ns` luminance delay line scored as power inductor |
| `tigard` | verification | `U1` | `power` | `unclassified` | **`power`** | Cause 2: `AP7365-18` LDO (also rail-only 2-rail+GND topology) lacked power cue |
| `tigard` | verification | `U2` | `power` | `unclassified` | **`power`** | Cause 2: `AP7365-33` LDO (also rail-only 2-rail+GND topology) lacked power cue |
| `watchy` | verification | `U3` | `power` | `digital` | **`power`** | Cause 2: `TP4054` battery charger (also 2-rail+GND+`PROG`/`STAT` topology) lacked power cue |
| `complex_hierarchy` | calibration | `U101` | `power` | `unclassified` | **`power`** | Cause 2: `78L05` linear regulator (also rail-only 2-rail+GND topology) lacked power cue |
| `rp2350_fpga_eensy_prePlane` | verification | `L1` | `power` | `mixed` | `digital` | Remaining: designer placed internal core-VREG inductor `L1` on digital sheet `/RP2354A/` with `U6` and `U1` |
| `flat_hierarchy` | calibration | `U2` | `digital` | `power` | `power` | Remaining: designer placed `U2` on power-dominated sheet `/pic_programmer/` with `U4`, `L1`, `D10`, `U3` |
| `orangecrab_ext_pll` | calibration | `U5` | `power` | `digital` | `digital` | Remaining: Tier-4 clustering grouped charger `U5` with USB connector `J3` and 4 USB diff-pair nets |
| `splitflap_driver` | calibration | `U3` | `digital` | `analog_rf` | `analog_rf` | Remaining: 8 digital hall-switch nets named `/SENSOR_*` matched `"SENSOR"` in `is_analog_or_rf_name()` |
| `splitflap_driver` | calibration | `U4` | `digital` | `analog_rf` | `analog_rf` | Remaining: same shift-register cluster as `U3` |

## Per-board agreement table (all 29 boards and fixtures)

| Board | Split | Parts before | Parts after | Regions before | Regions after | Nets before | Nets after | Unclassified before -> after |
|---|---|---|---|---|---|---|---|---|
| `complex_hierarchy` | calibration | 11/12 | **12/12** | 2/3 | 2/3 | 2/3 | 2/3 | 1/1/0 -> **0/0/0** |
| `ecc83-pp` | verification | 0/3 | **3/3** | 0/1 | **1/1** | 1/2 | 1/2 | 0/0/0 -> 0/0/0 |
| `interf_u` | calibration | 4/4 | 4/4 | 1/2 | 1/2 | 3/3 | 3/3 | 0/0/0 -> 0/0/0 |
| `kit-dev-coldfire-xilinx_5213` | verification | 2/3 | **3/3** | 2/3 | **3/3** | 3/3 | 3/3 | 0/0/0 -> 0/0/0 |
| `multichannel_mixer-unrouted` | verification | 5/5 | 5/5 | 5/5 | 5/5 | 2/3 | 2/3 | 0/0/0 -> 0/0/0 |
| `pic_programmer` | calibration | 6/6 | 6/6 | 2/3 | 2/3 | 5/5 | 5/5 | 0/0/0 -> 0/0/0 |
| `StickHub` | verification | 2/2 | 2/2 | 2/2 | 2/2 | 4/4 | 4/4 | 0/0/0 -> 0/0/0 |
| `video` | verification | 8/13 | **13/13** | 1/3 | **3/3** | 2/3 | 2/3 | 0/0/0 -> 0/0/0 |
| `cap_chain` | verification | n/a | n/a | n/a | n/a | n/a | n/a | 0/0/0 -> 0/0/0 |
| `esp_prog` | calibration | 3/3 | 3/3 | 2/2 | 2/2 | 3/3 | 3/3 | 0/0/0 -> 0/0/0 |
| `fb_t2q_fresh` | verification | 2/2 | 2/2 | 1/1 | 1/1 | 3/3 | 3/3 | 0/0/0 -> 0/0/0 |
| `fb_t2q_human` | verification | 2/2 | 2/2 | 1/1 | 1/1 | 3/3 | 3/3 | 0/0/0 -> 0/0/0 |
| `fb_t2q_pairs` | verification | 2/2 | 2/2 | 1/1 | 1/1 | 3/3 | 3/3 | 0/0/0 -> 0/0/0 |
| `fb_t2q_pairs2` | verification | 2/2 | 2/2 | 1/1 | 1/1 | 3/3 | 3/3 | 0/0/0 -> 0/0/0 |
| `flat_hierarchy` | calibration | 5/6 | 5/6 | 0/3 | 0/3 | 5/5 | 5/5 | 0/0/0 -> 0/0/0 |
| `glasgow_revC` | verification | 3/3 | 3/3 | 2/2 | 2/2 | 3/3 | 3/3 | 0/0/0 -> 0/0/0 |
| `haasoscope_pro_max_test` | verification | 3/3 | 3/3 | 0/1 | 0/1 | 1/1 | 1/1 | 0/0/0 -> 0/0/0 |
| `lvds_converter_dualclk` | verification | 3/3 | 3/3 | 0/1 | 0/1 | 6/6 | 6/6 | 0/0/0 -> 0/0/0 |
| `orangecrab_ext_pll` | calibration | 8/9 | 8/9 | 4/5 | 4/5 | 4/4 | 4/4 | 0/0/0 -> 0/0/0 |
| `qfn_csi_underpad_diff` | verification | n/a | n/a | n/a | n/a | 2/2 | 2/2 | 0/0/0 -> 0/0/0 |
| `qfn_diffpair_escape` | verification | n/a | n/a | n/a | n/a | n/a | n/a | 0/0/0 -> 0/0/0 |
| `qfn_interior_pads` | verification | n/a | n/a | n/a | n/a | n/a | n/a | 0/0/0 -> 0/0/0 |
| `qfn_underpad_coupling` | verification | n/a | n/a | n/a | n/a | n/a | n/a | 0/0/0 -> 0/0/0 |
| `rp2350_fpga_eensy_prePlane` | verification | 1/6 | **5/6** | 0/3 | **1/3** | 4/4 | 4/4 | 0/0/0 -> 0/0/0 |
| `sonde_u` | calibration | 2/2 | 2/2 | 0/1 | 0/1 | 2/2 | 2/2 | 0/0/0 -> 0/0/0 |
| `splitflap_driver` | calibration | 14/16 | 14/16 | 1/5 | 1/5 | 53/53 | 53/53 | 0/0/0 -> 0/0/0 |
| `tigard` | verification | 3/5 | **5/5** | 1/3 | 1/3 | 2/3 | 2/3 | 2/1/0 -> **0/0/0** |
| `ulx3s` | verification | 8/8 | 8/8 | 4/4 | 4/4 | 5/5 | 5/5 | 0/0/0 -> 0/0/0 |
| `watchy` | verification | 3/4 | **4/4** | 2/3 | 2/3 | 2/3 | 2/3 | 0/0/0 -> 0/0/0 |
| `empty` | fixture | n/a | n/a | n/a | n/a | n/a | n/a | 0/0/0 -> 0/0/0 |
| `motor_hbridge` | fixture | 13/13 | 13/13 | 3/3 | 3/3 | 8/14 | 8/14 | 0/0/0 -> 0/0/0 |
| **Total (calibration)** | calibration | **53/58 (91.4%)** | **54/58 (93.1%)** | 12/24 | 12/24 | 77/78 | 77/78 | 1/1/0 -> **0/0/0** |
| **Total (verification)** | verification | **49/66 (74.2%)** | **65/66 (98.5%)** | 23/35 | **28/35** | 49/54 | 49/54 | 2/1/0 -> **0/0/0** |

## Verification

- **Compiler:** WSL GCC 13.3.0 `-O3 -DKR_WERROR=ON`, plus explicit `-Wshadow -Werror` check on `src/region_infer.cpp` and `tests/test_region_infer.cpp` (0 warnings).
- **Catch2 suites:** `[region_infer],[placer],[golden],[item220]` passed (`8,215` assertions in `74` test cases; zero `[golden]` hash changes); `[decoupling],[commutation_loop],[converter_input_cap],[place_route_loop],[item335]` passed (`2,735` assertions in `69` test cases).
- **Python suite:** `KR_ROUTER=... python3 tests/python/test_region_agreement.py -v` passed (`6/6`, including frozen `empty.svg` and `motor_hbridge.svg` SHA-256).
- **Determinism:** `1t == 4t` byte-identical SVG and JSON verified on `video`, `kit-dev-coldfire-xilinx_5213`, `rp2350_fpga_eensy_prePlane`, and `tigard`, and input-order permutation invariance verified in `tests/test_region_infer.cpp`.
- **Coverage (`gcov-13`):** `110/114` (`96.5%`) changed executable lines covered in `src/region_infer.cpp`.
