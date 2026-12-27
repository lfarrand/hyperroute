# Item 335. Gaps between regions on 27 December 2026

Keep the four engineering assumptions (`8`, `5`, `5` and `5` mm) and keep the four options.
Across all 29 labeled boards (calibration and verification splits), only 9 inferred pairs match a complete label at both ends.
Every category is below the 10-pair limit: `switching_analog` has 0, `linear_analog` has 1, `switching_clock` has 6 and `digital_analog` has 2.
Under the kill criterion of item 335, do not change any default.

## Method

We tested all 29 public boards in [the frozen region labels](../../region_labels/README.md): 8 calibration boards and 21 verification boards.
The labels of item 175 check the regions of item 47 after item 301 (98.5% verification part agreement) and item 352 (UUID part identity).
We gave the placer no labels and no floorplan.
The KiCad demos and the KRT files stayed local.

We built `29207c0798c335591ca9136202fd8aab0cc4009b` with GCC 13.3.0 on Ubuntu 24.04 in WSL2.
We used CMake Release (`-O3 -DNDEBUG`), `-DKR_WERROR=ON`, `-DCMAKE_COMPILE_WARNING_AS_ERROR=ON`, `-ffp-contract=off`, ordinary pages and the default CPU backend.
KiCad CLI and `pcbnew` were version 10.0.9.
The PC was in use. This check records counts and distances only and makes no speed claims.

For each board, keep any companion project or rule file beside the input board.
Use a separate output directory for each mode.
Run `missing` mode, `all` mode and the read-only region export:

```text
hyperroute --pcb-in INPUT.kicad_pcb --place missing --place-only --threads 1 --place-report report.json --pcb-out board.kicad_pcb
hyperroute --pcb-in INPUT.kicad_pcb --place all --place-only --threads 1 --place-report report.json --pcb-out board.kicad_pcb
hyperroute --pcb-in INPUT.kicad_pcb --floorplan-svg in.svg --no-floorplan-signals --report regions.json
```

Use the exact region match rule from `tools/region_agreement.py`.
Each labeled part must identify one inferred region with evidence.
A region matches a label only if the domain and the complete set of labeled anchors agree.
Ignore unlabeled parts during label matching. Include all region members when you measure the courtyard gap.

## Kill-criterion summary

The placer found 72 inferred pairs on 11 boards (27 on 5 calibration boards and 45 on 6 verification boards).
The other 18 boards (including all four `fb_t2q` variants) had zero inferred pairs.
All 72 pairs have a measured gap in `missing` mode, and 70 of 72 have a measured gap in `all` mode.
The run measured all 9 pairs on the original `orangecrab_ext_pll` board after item 352.
The two unmeasured `all`-mode gaps are on `rp2350_fpga_eensy_prePlane`, where 0 of 60 movable parts found a legal position.

| Category | Default (mm) | All inferred pairs | Calibration both-labeled | Verification both-labeled | Total both-labeled | Both-labeled on passing `all` boards |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `switching_analog` | 8 | 5 | 0 | 0 | 0 | 0 |
| `linear_analog` | 5 | 14 | 0 | 1 | 1 | 1 |
| `switching_clock` | 5 | 35 | 3 | 3 | 6 | 3 |
| `digital_analog` | 5 | 18 | 0 | 2 | 2 | 0 |
| Total | - | 72 | 3 | 6 | 9 | 4 |

No category reaches 10 pairs that match both labels.
The combined total across all four categories is 9 pairs, which is also below 10.
Only 4 of those 9 pairs sit on boards that pass `all` mode with exit code 0 (`ulx3s` and `watchy`).

## Board summary

Every output board (58 of 58 across 29 boards and two modes) loaded in KiCad 10.0.9 (`pcbnew.LoadBoard`).
The `missing` and `all` modes reported the same pair list on all 29 boards.
Across all 132 applied measured pair-mode entries, `spacing.region_pairs[].actual_mm` agreed with `keep_away[].actual_min_distance_um` within `0.0005` µm.
In `missing` mode, zero parts moved on 28 boards; `multichannel_mixer-unrouted` placed 19 off-board parts and had zero region pairs.
Exit code 3 means placement legality failed.

### Calibration split (8 boards)

| Board | Missing | All | Parts placed / movable in all | Pairs | Both labeled | Finding |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `complex_hierarchy` | 0 | 0 | 68 / 68 | 6 | 0 | None |
| `interf_u` | 3 | 3 | 23 / 23 | 0 | 0 | One pad outside the board in both modes |
| `pic_programmer` | 3 | 0 | 63 / 63 | 2 | 0 | Seven outline and overlap errors in missing mode |
| `esp_prog` | 3 | 0 | 19 / 19 | 0 | 0 | Eight overlap errors in missing mode; all mode passes |
| `flat_hierarchy` | 3 | 3 | 58 / 58 | 1 | 0 | Six courtyards outside the board in both modes |
| `orangecrab_ext_pll` | 3 | 3 | 163 / 164 | 9 | 3 | 48 errors in missing mode; J2 unplaced with 10 errors in all mode |
| `sonde_u` | 0 | 0 | 25 / 25 | 0 | 0 | None |
| `splitflap_driver` | 0 | 0 | 65 / 65 | 9 | 0 | None |

### Verification split (21 boards)

| Board | Missing | All | Parts placed / movable in all | Pairs | Both labeled | Finding |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `ecc83-pp` | 3 | 0 | 15 / 15 | 1 | 0 | One courtyard overlap in missing mode; all mode passes |
| `kit-dev-coldfire-xilinx_5213` | 3 | 0 | 160 / 160 | 7 | 0 | Two outline errors in missing mode; all mode passes |
| `multichannel_mixer-unrouted` | 3 | 0 | 114 / 114 | 0 | 0 | 19 off-board parts placed and 34 errors in missing mode; all mode passes |
| `StickHub` | 3 | 3 | 91 / 94 | 0 | 0 | 165 errors in missing mode; J6, J7 and J8 unplaced with 52 errors in all mode |
| `video` | 3 | 3 | 183 / 183 | 6 | 2 | 28 errors in missing mode; one pad outside the board in all mode |
| `cap_chain` | 0 | 0 | 4 / 4 | 0 | 0 | None |
| `fb_t2q_fresh` | 0 | 0 | 20 / 20 | 0 | 0 | None |
| `fb_t2q_human` | 0 | 0 | 20 / 20 | 0 | 0 | None |
| `fb_t2q_pairs` | 0 | 0 | 20 / 20 | 0 | 0 | None |
| `fb_t2q_pairs2` | 0 | 0 | 20 / 20 | 0 | 0 | None |
| `glasgow_revC` | 3 | 3 | 243 / 243 | 0 | 0 | 121 errors in missing mode; 23 outline and overlap errors in all mode |
| `haasoscope_pro_max_test` | 0 | 0 | 8 / 8 | 0 | 0 | None |
| `lvds_converter_dualclk` | 0 | 0 | 13 / 13 | 0 | 0 | None |
| `qfn_csi_underpad_diff` | 0 | 0 | 2 / 2 | 0 | 0 | None |
| `qfn_diffpair_escape` | 0 | 0 | 1 / 1 | 0 | 0 | None |
| `qfn_interior_pads` | 0 | 0 | 1 / 1 | 0 | 0 | None |
| `qfn_underpad_coupling` | 0 | 0 | 1 / 1 | 0 | 0 | None |
| `rp2350_fpga_eensy_prePlane` | 3 | 3 | 0 / 60 | 2 | 0 | 80 errors in missing mode; 0 of 60 parts placed in all mode |
| `tigard` | 3 | 0 | 91 / 91 | 6 | 0 | Seven outline errors in missing mode; all mode passes |
| `ulx3s` | 3 | 0 | 233 / 233 | 15 | 3 | 110 errors in missing mode; all mode passes |
| `watchy` | 3 | 0 | 86 / 86 | 8 | 1 | 21 errors in missing mode; all mode passes |

## Measured region pairs

The tables give the shortest distance between courtyard boxes in mm, to six decimal places.
The source is `engineering_assumption` for every row.
A dash in a label column means the region does not match a complete label.
A dash in a distance column means there is no measurement.
`Applied` is `no` when one region has only one part.
In `all` mode on boards with exit code 0, 8 of 17 calibration pairs and 12 of 37 verification pairs meet their soft target.

### Calibration pairs (27 pairs)

| Board | Region A | Region B | Label A | Label B | Setting | Target | Applied | Missing | All |
| --- | --- | --- | --- | --- | --- | ---: | --- | ---: | ---: |
| `complex_hierarchy` | `/ampli_ht_horizontal/` | `power_D101` | `horizontal` | - | `linear_analog` | 5 | yes | 0.571969 | 39.162308 |
| `complex_hierarchy` | `/ampli_ht_horizontal/` | `power_U101` | `horizontal` | - | `linear_analog` | 5 | yes | 2.126 | 19.7 |
| `complex_hierarchy` | `/ampli_ht_horizontal/` | `power_U102` | `horizontal` | - | `linear_analog` | 5 | yes | 0.26 | 4.98 |
| `complex_hierarchy` | `/ampli_ht_vertical/` | `power_D101` | `vertical` | - | `linear_analog` | 5 | yes | 28.611 | 5.932992 |
| `complex_hierarchy` | `/ampli_ht_vertical/` | `power_U101` | `vertical` | - | `linear_analog` | 5 | yes | 32.251208 | 17.746157 |
| `complex_hierarchy` | `/ampli_ht_vertical/` | `power_U102` | `vertical` | - | `linear_analog` | 5 | yes | 25.044028 | 5.11 |
| `pic_programmer` | `digital_J1` | `power_U4` | - | `boost` | `switching_clock` | 5 | yes | 39.248437 | 62.352082 |
| `pic_programmer` | `digital_P3` | `power_U4` | - | `boost` | `switching_clock` | 5 | yes | 27.457251 | 3.29 |
| `flat_hierarchy` | `/pic_programmer/` | `/sockets/` | - | - | `switching_clock` | 5 | yes | 14.400828 | 0.39 |
| `orangecrab_ext_pll` | `digital_J4` | `power_U1` | - | `core` | `switching_clock` | 5 | yes | 0 | 0 |
| `orangecrab_ext_pll` | `digital_J4` | `power_U2` | - | `io` | `switching_clock` | 5 | yes | 0 | 0.93 |
| `orangecrab_ext_pll` | `digital_J4` | `power_U7` | - | `ddr` | `switching_clock` | 5 | yes | 0 | 0 |
| `orangecrab_ext_pll` | `digital_U3` | `power_U1` | `logic` | `core` | `switching_clock` | 5 | yes | 0 | 0 |
| `orangecrab_ext_pll` | `digital_U3` | `power_U2` | `logic` | `io` | `switching_clock` | 5 | yes | 0 | 0 |
| `orangecrab_ext_pll` | `digital_U3` | `power_U7` | `logic` | `ddr` | `switching_clock` | 5 | yes | 0 | 0 |
| `orangecrab_ext_pll` | `digital_U5` | `power_U1` | - | `core` | `switching_clock` | 5 | yes | 0.07 | 0.3 |
| `orangecrab_ext_pll` | `digital_U5` | `power_U2` | - | `io` | `switching_clock` | 5 | yes | 0.101981 | 0.3 |
| `orangecrab_ext_pll` | `digital_U5` | `power_U7` | - | `ddr` | `switching_clock` | 5 | yes | 1.447001 | 0 |
| `splitflap_driver` | `analog_rf_U4` | `digital_U1` | - | `shift` | `digital_analog` | 5 | yes | 0.405 | 0.32 |
| `splitflap_driver` | `analog_rf_U4` | `power_U10` | - | - | `switching_analog` | 8 | yes | 2.095 | 0.3 |
| `splitflap_driver` | `analog_rf_U4` | `power_U2` | - | - | `switching_analog` | 8 | yes | 3.19 | 11.448253 |
| `splitflap_driver` | `analog_rf_U4` | `power_U6` | - | - | `switching_analog` | 8 | yes | 3.880747 | 16.712645 |
| `splitflap_driver` | `analog_rf_U4` | `power_U8` | - | - | `switching_analog` | 8 | yes | 3.19 | 2.5 |
| `splitflap_driver` | `digital_U1` | `power_U10` | `shift` | - | `switching_clock` | 5 | yes | 0.23 | 2.82 |
| `splitflap_driver` | `digital_U1` | `power_U2` | `shift` | - | `switching_clock` | 5 | yes | 0.42 | 2.82 |
| `splitflap_driver` | `digital_U1` | `power_U6` | `shift` | - | `switching_clock` | 5 | yes | 0.42 | 0.4 |
| `splitflap_driver` | `digital_U1` | `power_U8` | `shift` | - | `switching_clock` | 5 | yes | 0.42 | 0.295 |

### Verification pairs (45 pairs)

| Board | Region A | Region B | Label A | Label B | Setting | Target | Applied | Missing | All |
| --- | --- | --- | --- | --- | --- | ---: | --- | ---: | ---: |
| `ecc83-pp` | `analog_rf_U1` | `power_C1` | `amplifier` | - | `linear_analog` | 5 | yes | 0.251 | 5.08 |
| `kit-dev-coldfire-xilinx_5213` | `/inout_user/` | `analog_rf_RST_SW101` | - | - | `digital_analog` | 5 | yes | 1.85 | 5.27 |
| `kit-dev-coldfire-xilinx_5213` | `/xilinx/` | `analog_rf_RST_SW101` | `logic` | - | `digital_analog` | 5 | yes | 5.04 | 5.06 |
| `kit-dev-coldfire-xilinx_5213` | `analog_rf_RST_SW101` | `digital_JP101` | - | - | `digital_analog` | 5 | no | 43.256 | 64.810283 |
| `kit-dev-coldfire-xilinx_5213` | `analog_rf_RST_SW101` | `digital_U102` | - | `cpu` | `digital_analog` | 5 | yes | 0.525 | 0.43 |
| `kit-dev-coldfire-xilinx_5213` | `analog_rf_RST_SW101` | `digital_Y101` | - | - | `digital_analog` | 5 | yes | 29.197073 | 19.661193 |
| `kit-dev-coldfire-xilinx_5213` | `analog_rf_RST_SW101` | `power_L101` | - | `filter` | `linear_analog` | 5 | no | 12.157887 | 4.594801 |
| `kit-dev-coldfire-xilinx_5213` | `analog_rf_RST_SW101` | `power_L102` | - | - | `linear_analog` | 5 | yes | 40.388375 | 60.340363 |
| `video` | `/ESVIDEO-RVB/` | `/modul/` | - | `modulator` | `digital_analog` | 5 | yes | 0 | 3.32 |
| `video` | `/RAMS/` | `/modul/` | `memory` | `modulator` | `digital_analog` | 5 | yes | 88.261704 | 7.85 |
| `video` | `/buspci.sch/` | `/modul/` | `pci` | `modulator` | `digital_analog` | 5 | yes | 0.173043 | 0.28 |
| `video` | `/graphic/` | `/modul/` | - | `modulator` | `digital_analog` | 5 | yes | 0.18 | 3.468 |
| `video` | `/modul/` | `/muxdata/` | `modulator` | - | `digital_analog` | 5 | yes | 75.658012 | 66.711123 |
| `video` | `/modul/` | `/pal-ntsc.sch/` | `modulator` | - | `digital_analog` | 5 | yes | 221.173403 | 35.724248 |
| `rp2350_fpga_eensy_prePlane` | `/Power Supply and USB/` | `/RP2354A/` | `regulator` | - | `switching_clock` | 5 | yes | 0 | - |
| `rp2350_fpga_eensy_prePlane` | `/Power Supply and USB/` | `/T8F49I2X/` | `regulator` | - | `switching_clock` | 5 | yes | 8.830001 | - |
| `tigard` | `analog_rf_SW1` | `digital_J6` | - | - | `digital_analog` | 5 | yes | 0.53 | 0.58 |
| `tigard` | `analog_rf_SW1` | `digital_U3` | - | `eeprom` | `digital_analog` | 5 | yes | 0.27 | 0.9 |
| `tigard` | `analog_rf_SW1` | `digital_U5` | - | - | `digital_analog` | 5 | yes | 0.13 | 5.31 |
| `tigard` | `analog_rf_SW1` | `digital_U6` | - | - | `digital_analog` | 5 | yes | 0.145 | 0 |
| `tigard` | `analog_rf_SW1` | `power_U1` | - | - | `linear_analog` | 5 | no | 0.13 | 0.27 |
| `tigard` | `analog_rf_SW1` | `power_U2` | - | - | `linear_analog` | 5 | no | 0.13 | 4.65 |
| `ulx3s` | `digital_GPDI1` | `power_U3` | - | `core` | `switching_clock` | 5 | yes | 10.104632 | 1.62 |
| `ulx3s` | `digital_GPDI1` | `power_U4` | - | `aux` | `switching_clock` | 5 | yes | 14.563833 | 0.42 |
| `ulx3s` | `digital_GPDI1` | `power_U5` | - | `io` | `switching_clock` | 5 | yes | 0 | 5.202471 |
| `ulx3s` | `digital_U1` | `power_U3` | `logic` | `core` | `switching_clock` | 5 | yes | 0 | 0 |
| `ulx3s` | `digital_U1` | `power_U4` | `logic` | `aux` | `switching_clock` | 5 | yes | 0 | 0 |
| `ulx3s` | `digital_U1` | `power_U5` | `logic` | `io` | `switching_clock` | 5 | yes | 0 | 0 |
| `ulx3s` | `digital_U11` | `power_U3` | - | `core` | `switching_clock` | 5 | yes | 0 | 0.65 |
| `ulx3s` | `digital_U11` | `power_U4` | - | `aux` | `switching_clock` | 5 | yes | 0 | 0 |
| `ulx3s` | `digital_U11` | `power_U5` | - | `io` | `switching_clock` | 5 | yes | 0.131 | 0 |
| `ulx3s` | `digital_U9` | `power_U3` | - | `core` | `switching_clock` | 5 | yes | 5.741888 | 3.109807 |
| `ulx3s` | `digital_U9` | `power_U4` | - | `aux` | `switching_clock` | 5 | yes | 0 | 0.650308 |
| `ulx3s` | `digital_U9` | `power_U5` | - | `io` | `switching_clock` | 5 | yes | 21.289937 | 0.81 |
| `ulx3s` | `digital_US2` | `power_U3` | - | `core` | `switching_clock` | 5 | yes | 10.841736 | 1.453444 |
| `ulx3s` | `digital_US2` | `power_U4` | - | `aux` | `switching_clock` | 5 | yes | 0.681 | 0 |
| `ulx3s` | `digital_US2` | `power_U5` | - | `io` | `switching_clock` | 5 | yes | 1.804834 | 0 |
| `watchy` | `analog_rf_L1` | `digital_J2` | `rf` | - | `digital_analog` | 5 | yes | 9.131408 | 16.630148 |
| `watchy` | `analog_rf_L1` | `digital_U4` | `rf` | - | `digital_analog` | 5 | yes | 0 | 3.932086 |
| `watchy` | `analog_rf_L1` | `power_J1` | `rf` | - | `linear_analog` | 5 | no | 3.668549 | 15.937591 |
| `watchy` | `analog_rf_L1` | `power_Q3` | `rf` | - | `switching_analog` | 8 | yes | 1.07 | 6.920961 |
| `watchy` | `analog_rf_L1` | `power_U2` | `rf` | `supply` | `linear_analog` | 5 | yes | 10.880446 | 12.04 |
| `watchy` | `analog_rf_L1` | `power_U3` | `rf` | - | `linear_analog` | 5 | yes | 18.280377 | 6.419034 |
| `watchy` | `digital_J2` | `power_Q3` | - | - | `switching_clock` | 5 | yes | 2.915889 | 1.282591 |
| `watchy` | `digital_U4` | `power_Q3` | - | - | `switching_clock` | 5 | yes | 0 | 0.65 |

## Option and regression checks

We tested all four options in `missing` mode at `0`, `0.00003` mm and the default value on `complex_hierarchy` (6 `linear_analog` pairs) and `splitflap_driver` (4 `switching_analog`, 4 `switching_clock` and 1 `digital_analog` pair).
All 12 checks passed: only the selected category changed source to `option`, zero set `applied` to `false`, and positive values kept `applied` set to `true`.

We also ran these checks with GCC 13.3.0 `-O3 -Werror`:

- Catch2 `[item335],[region_infer],[placer],[place_route_loop],[item352],[golden],[item220]`: 10,145 assertions in 134 test cases passed, with zero golden-hash changes.
- `tools/region_agreement.py` on all 29 boards and `empty.kicad_pcb`: 65/66 verification parts (98.5%) and 54/58 calibration parts (93.1%), with 0/0/0 unclassified misses.
- `tests/python/test_region_agreement.py`: 6/6 passed.
- `tools/check_options.py`: 282 options checked, passed.
- `tests/python/test_briefs.py`: 47/47 passed.
