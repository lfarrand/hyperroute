# Item 376. Decoupling names and ICs

The placer and the audit agree on 2,452 capacitor and IC pairs. There are no placement-only pairs. The audit checks 35 more pairs on `+3V3` on `rp2350_fpga_eensy_prePlane`. Each includes at least one part marked as not fitted. Their pads remain on the board, so the audit includes them and automatic placement skips them.

- U1 and U8 are unfitted. Each has 16 candidate capacitors (C2, C7 to C13, C19 to C25 and C27).
- C2 is also unfitted. Its three remaining pairs are with U2, U6 and U7.

The audit gained 120 pairs and lost none. The placer gained 87 and lost two. Its final assignments went from 282 to 314. Each list below is exhaustive for the eight demos and the 21 KRT boards.

## Changes from the base

For each row, pair every capacitor in the row with every IC in the row. A choice is the final IC the placer selected for a capacitor.

| Board | Change | Net | Capacitors | ICs |
|---|---|---|---|---|
| `interf_u` | placement removed | `Net-(U9-P{slash}A3)` | C2 | U9 |
| `interf_u` | choice removed | `Net-(U9-P{slash}A3)` | C2 | U9 |
| `pic_programmer` | placement removed | `VCC` | C1 | U3 |
| `multichannel_mixer-unrouted` | audit added | `vbias` | C2 | IC1, IC2, IC3, IC4, IC5 |
| `multichannel_mixer-unrouted` | placement added | `vbias` | C2 | IC1, IC2, IC3, IC4, IC5 |
| `multichannel_mixer-unrouted` | choice added | `vbias` | C2 | IC1 |
| `kit-dev-coldfire-xilinx_5213` | audit added | `/VDDPLL` | C102, C103 | U102 |
| `video` | placement added | `/ESVIDEO-RVB/VAA` | C33, C51, C52 | U8, U9 |
| `video` | choice added | `/ESVIDEO-RVB/VAA` | C33, C52 | U8 |
| `video` | choice added | `/ESVIDEO-RVB/VAA` | C51 | U9 |
| `glasgow_revC` | audit added | `/VCCPLL0` | C76, C78 | U30 |
| `glasgow_revC` | audit added | `/VCCPLL1` | C79, C80 | U30 |
| `glasgow_revC` | placement added | `/VUSB` | C8 | U15 |
| `glasgow_revC` | choice added | `/VUSB` | C8 | U15 |
| `orangecrab_ext_pll` | audit added | `/sheetIO/AREF` | C71 | U9 |
| `orangecrab_ext_pll` | audit added | `VSYS` | C2, C5, C14 | U1, U2, U5, U7 |
| `orangecrab_ext_pll` | placement added | `VSYS` | C2, C5, C14 | U1, U2, U5, U7 |
| `orangecrab_ext_pll` | placement added | `/sheetIO/AREF` | C71 | U9 |
| `orangecrab_ext_pll` | choice added | `VSYS` | C2 | U1 |
| `orangecrab_ext_pll` | choice added | `VSYS` | C5 | U2 |
| `orangecrab_ext_pll` | choice added | `VSYS` | C14 | U5 |
| `orangecrab_ext_pll` | choice added | `/sheetIO/AREF` | C71 | U9 |
| `rp2350_fpga_eensy_prePlane` | audit added | `+1V1` | C3, C16, C17, C18 | U2, U4, U7 |
| `rp2350_fpga_eensy_prePlane` | audit added | `+3V3` | C2, C7, C8, C9, C10, C11, C12, C13, C19, C20, C21, C22, C23, C24, C25 | U1, U2, U6, U7, U8 |
| `rp2350_fpga_eensy_prePlane` | audit added | `/RP2354A/1V1` | C6, C28, C29, C30 | U6 |
| `rp2350_fpga_eensy_prePlane` | placement added | `+3V3` | C7, C8, C9, C10, C11, C12, C13, C19, C20, C21, C22, C23, C24, C25 | U2, U6, U7 |
| `rp2350_fpga_eensy_prePlane` | placement added | `+1V1` | C3, C16, C17, C18 | U2, U4, U7 |
| `rp2350_fpga_eensy_prePlane` | placement added | `/RP2354A/1V1` | C6, C28, C29, C30 | U6 |
| `rp2350_fpga_eensy_prePlane` | choice added | `+1V1` | C3 | U4 |
| `rp2350_fpga_eensy_prePlane` | choice added | `+3V3` | C7, C8, C9, C10, C11, C13 | U6 |
| `rp2350_fpga_eensy_prePlane` | choice added | `+1V1` | C16, C17, C18 | U2 |
| `rp2350_fpga_eensy_prePlane` | choice added | `+3V3` | C19, C20, C21, C22, C23, C24, C25 | U2 |
| `rp2350_fpga_eensy_prePlane` | choice added | `/RP2354A/1V1` | C6, C28, C29, C30 | U6 |
| `rp2350_fpga_eensy_prePlane` | choice added | `+3V3` | C12 | U7 |
| `tigard` | audit added | `VREG` | C10, C11, C12, C13, C9 | U3 |
| `tigard` | placement added | `VREF` | C21, C22 | U5, U6 |
| `tigard` | choice added | `VREF` | C21 | U5 |
| `tigard` | choice added | `VREF` | C22 | U6 |

The wide track on `interf_u` still affects region weights. Its width alone cannot identify a supply pin. On `pic_programmer`, U3 has three copper pads and a mounting hole. It falls below the four-pad minimum.

## Copper pad checks

On `orangecrab_ext_pll` and `rp2350_fpga_eensy_prePlane`, 27 capacitors have two numbered copper pads and two separate paste openings. The openings are on the back for C71 on OrangeCrab and C2 on RP2350, and on the front for the other 25. Ignoring those openings adds 104 audit pairs, 71 placement pairs and 26 choices compared with `ef8d5cec`. The table above includes these changes.

The synthetic tests cover both sides. A paste opening or a non-plated hole cannot make a three-pad U1 eligible. Adding either to C1 still lets it serve pin 1 of a four-pad U1. Copper pads numbered 1, 1 and 2 form two terminals if both copies of 1 carry the same net. Conflicting nets on a single terminal disqualify the capacitor. The tests also check the original net table and the inferred copper pad counts.

## Placement with the option omitted

The command used `--place missing --place-only` on each board as supplied, without a decoupling option. All 29 output board files are byte-identical to their base results. The exit codes also match. Code 3 means the placement failed a legality check in both runs. Only `multichannel_mixer-unrouted` had movable parts (19). This comparison does not establish the result of moving every part with `--place all`.

The region JSON changed on five boards. `video` changed `/ESVIDEO-RVB/VAA` from `digital_signal` to `power_rail`. `glasgow_revC` changed `/VUSB` from `digital_signal` to `power_rail`. `haasoscope_pro_max_test` changed `/fpga_ddr/VDDQ` from `digital_signal` to `power_rail`. `sonde_u` changed `/VCC_SENSE-ERROR*` from `power_rail` to `control_or_enable`. The bias net on the mixer stays analog.

On `orangecrab_ext_pll`, C2, C5 and C14 now join `mixed_U9` instead of forming three regions of their own. The region rules can use a discrete part as an anchor and name R13 here. Pin assignment requires an eligible IC and selects U1, U2 and U5 respectively.
The placement reports changed weighted lengths and objective values on `video`, `haasoscope_pro_max_test` and `sonde_u`, and the block report on `sonde_u`. All 29 placement reports and board files matched `ef8d5cec` after the copper correction.

| Board | Audit before | Audit after | Placement before | Placement after | Choices before | Choices after | Placement exit, both |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 0 | 0 | 0 | 0 | 0 | 0 | 3 |
| `interf_u` | 24 | 24 | 25 | 24 | 5 | 4 | 3 |
| `pic_programmer` | 8 | 8 | 9 | 8 | 3 | 3 | 3 |
| `StickHub` | 60 | 60 | 60 | 60 | 36 | 36 | 3 |
| `multichannel_mixer-unrouted` | 25 | 30 | 25 | 30 | 5 | 6 | 3 |
| `complex_hierarchy` | 6 | 6 | 6 | 6 | 3 | 3 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 226 | 228 | 228 | 228 | 32 | 32 | 3 |
| `video` | 526 | 526 | 520 | 526 | 26 | 29 | 3 |
| `cap_chain` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `esp_prog` | 1 | 1 | 1 | 1 | 1 | 1 | 3 |
| `fb_t2q_fresh` | 8 | 8 | 8 | 8 | 8 | 8 | 0 |
| `fb_t2q_human` | 8 | 8 | 8 | 8 | 8 | 8 | 0 |
| `fb_t2q_pairs` | 8 | 8 | 8 | 8 | 8 | 8 | 0 |
| `fb_t2q_pairs2` | 8 | 8 | 8 | 8 | 8 | 8 | 0 |
| `flat_hierarchy` | 12 | 12 | 12 | 12 | 4 | 4 | 3 |
| `glasgow_revC` | 1181 | 1185 | 1184 | 1185 | 58 | 59 | 3 |
| `haasoscope_pro_max_test` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `lvds_converter_dualclk` | 12 | 12 | 12 | 12 | 4 | 4 | 0 |
| `orangecrab_ext_pll` | 9 | 22 | 9 | 22 | 3 | 7 | 3 |
| `qfn_csi_underpad_diff` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `qfn_diffpair_escape` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `qfn_interior_pads` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 5 | 96 | 3 | 61 | 1 | 23 | 3 |
| `sonde_u` | 2 | 2 | 2 | 2 | 1 | 1 | 0 |
| `splitflap_driver` | 62 | 62 | 62 | 62 | 12 | 12 | 0 |
| `tigard` | 51 | 56 | 52 | 56 | 17 | 19 | 3 |
| `ulx3s` | 89 | 89 | 89 | 89 | 28 | 28 | 3 |
| `watchy` | 36 | 36 | 36 | 36 | 11 | 11 | 3 |

## Default routing

The ordinary DSN route does not construct a placement or run the proximity audit.
On [24 DSN fixtures](sessions.tsv), the base and `ef8d5cec` emitted 19 byte-identical sessions (16 complete, three partial).
Both rejected the two unexpanded templates and three invalid fuzz inputs. The copper correction passed the three golden DSN cases, including their session hashes, clearance and connectivity checks. The 24-fixture comparison predates that correction. Run each binary with `--input FILE --output DIR/NAME.ses` in separate directories, keeping the same output filename because it appears in the session header.
The 29-board comparison above used the native board reader and placement. It did not route the 29 boards or run a KiCad DRC.

## USB-C regression

On the item 328 USB-C fixture, adding C1 on `VBIAS` displaced a supply capacitor on another pin.
The placer now balances reference capacitors separately from supply capacitors. After refinement, a movable capacitor outside its limit can take a legal position inside it if the combined cost of the supply pad, ground pad and escape clearance decreases.
The tests check C1 and the four 3.3 V capacitors. The 3 mm limit is checked before rounding.

## Method

The base is `c1cbf41b0a40939ac05c935d213e665e48497614`. Both builds used Clang 18 in Release mode under Ubuntu on the PC in use.
KiCad CLI and the Python module reported 10.0.9. These checks make no speed claim.

A pair is a supply net, a capacitor reference and an IC reference. Pins on the same IC and net count once.
An audit can examine many capacitors before reporting the nearest one. The placer can consider several ICs before choosing one pin.
Comparing the nearest capacitor with the chosen pin would miss candidates in both directions.

Build [pairs.cpp](pairs.cpp) against each revision's own headers and library. Run it on the eight `tools/bench.py` demos and the 21 files listed in the KRT manifest, with each board's project beside it.
Use the same input path in both runs. The commands below use the source root, a build in `../build` and this record in `$record`.

```sh
clang++-18 -std=c++20 -ffp-contract=off -I include -I ../build/generated "$record/pairs.cpp" ../build/libkr_core.a -pthread -o ../pairs
../pairs "$board" ../regions.json > ../pins.tsv
```

- `AC` and `AI` are audit capacitors and ICs. The probe disables path measurement and sets a negative reporting limit to expose all pins. It verifies the number of findings against the audit's pin count.
- `PC` and `PI` are the capacitors and ICs available to automatic placement. They come from the region report with project rules and the placement board. The probe excludes unfitted parts and supplies no user overrides.
- For each net take the distinct Cartesian product of `AC` with `AI`, then of `PC` with `PI`. Compare the two sets and subtract each revision's set from the other. `PAIR` records the final assignments, checked separately against the placement candidates. `DNP` lists unfitted references.
- The region JSON comparison excludes the separate facts for optional pin assignment. It includes region membership, weights, inferred rules and net roles.

## Other name lists

These three lists still serve the routing decisions for which they were written. No routing list changed.

- `src/bus_guidance.cpp` excludes rails from bus guidance. It includes `VREF` and `SVREF` in its power prefixes, omits `VUSB`, `VAA` and `VBIAS`, and accepts a substring such as `GND` or `VSS`.
- `src/power_planes.cpp` can assign planes to `VREF`, `VUSB`, `VDC`, `VIO`, `VAUX`, `VANA` and `VDIG`. Its power list has neither `VAA` nor `VBIAS`. Its ground test also accepts `GND` or `VSS` within a name.
- `src/channel_arrays.cpp` excludes shared signals such as `SCL`, `SDA`, `RESET` and `CLK` along with common rails, signed voltages and names containing `GND` or `VSS`. Its shorter list omits all five names in the item 376 capacitor test.
