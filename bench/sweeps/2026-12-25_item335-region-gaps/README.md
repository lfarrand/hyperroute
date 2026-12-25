# Item 335. Gaps between regions on 25 December 2026

Keep the four engineering assumptions. Only three pairs match a label at both ends.
All three are on a board that the placer could not accept. The limit for a change is ten pairs.

## Method

We used the eight public calibration cases in [the region labels](../../region_labels/README.md).
The labels of item 175 check the regions of item 47. We used no verification cases.
We gave the placer no labels or floorplan. The KiCad demos and the KRT files stayed local.

We built `8df7a18c029d0bd886575861a9a650a1a0d997fe` and the item 335 change with
GCC 13.3.0 on Ubuntu 24.04 in WSL. We used CMake Release with `-O1 -DNDEBUG` and the default CPU backend.
The demos, KiCad CLI and Python module were version 10.0.9. We did no routing or KiCad DRC.

For each calibration file, use its demo or KRT path. Keep the project file beside the board if there is one.
Use a different output directory for each run. Repeat the first command with `--place all`.
The second command gives the input groups for the label check.

```text
hyperroute --pcb-in INPUT.kicad_pcb --place missing --place-only --threads 1 --place-report report.json --pcb-out board.kicad_pcb
hyperroute --pcb-in INPUT.kicad_pcb --floorplan-svg in.svg --report regions.json
```

For each region, use the same check as `tools/region_agreement.py`.
Each labelled reference must identify one group with evidence. The domain and the set of labelled parts must agree.
Ignore other parts in this check. Include all members when you measure the gap.

## Original files

The output board bytes and exit codes match the base in all 16 runs.
All existing JSON values agree after removal of `spacing.region_settings` and `spacing.region_pairs`.
All 32 measured gaps agree with the base report field `actual_min_distance_um` to its precision of 0.001 µm.
The two modes use the same pairs. Count each pair once.

No part moved in `missing` mode. The table gives the placement exit code for each mode.
Code 3 means the placement failed. The last column gives the cause of each failure.

| Board | Missing | All | Parts placed / movable in all | Pairs | Finding |
| --- | ---: | ---: | ---: | ---: | --- |
| `complex_hierarchy` | 0 | 0 | 68 / 68 | 4 | None |
| `interf_u` | 3 | 3 | 23 / 23 | 0 | One courtyard outside the board |
| `pic_programmer` | 3 | 0 | 63 / 63 | 2 | Seven outline and overlap errors in missing mode |
| `esp_prog` | 3 | 3 | - | 0 | Empty part reference |
| `flat_hierarchy` | 3 | 3 | 58 / 58 | 1 | Six courtyards outside the board |
| `orangecrab_ext_pll` | 3 | 3 | - | 9 | Duplicate reference `G***` |
| `sonde_u` | 0 | 0 | 25 / 25 | 0 | None |
| `splitflap_driver` | 0 | 0 | 65 / 65 | 9 | None |

The placer found 25 pairs. Of these, 15 have a gap on a board that passed `all` mode.
Seven of the 15 meet their soft target. The gap on `flat_hierarchy` is for diagnosis only.
Nine gaps are unavailable because placement stopped before the search.

The tables give the shortest distance between courtyard boxes in mm, to six decimal places.
A dash in a label column means the group does not match a complete label.
A dash in a distance column means there is no measurement.
The source is `engineering_assumption` for every target.

| Board | Region A | Region B | Label A | Label B | Setting | Target | Missing | All |
| --- | --- | --- | --- | --- | --- | ---: | ---: | ---: |
| `complex_hierarchy` | `/ampli_ht_horizontal/` | `power_D101` | `horizontal` | - | `linear_analog` | 5 | 0.571969 | 6.053924 |
| `complex_hierarchy` | `/ampli_ht_horizontal/` | `power_U102` | `horizontal` | - | `linear_analog` | 5 | 0.26 | 5 |
| `complex_hierarchy` | `/ampli_ht_vertical/` | `power_D101` | `vertical` | - | `linear_analog` | 5 | 28.611 | 5.093 |
| `complex_hierarchy` | `/ampli_ht_vertical/` | `power_U102` | `vertical` | - | `linear_analog` | 5 | 25.044028 | 6.75 |
| `pic_programmer` | `digital_J1` | `power_U4` | - | `boost` | `switching_clock` | 5 | 16.363 | 4.91 |
| `pic_programmer` | `digital_P3` | `power_U4` | - | `boost` | `switching_clock` | 5 | 27.457251 | 5.15 |
| `flat_hierarchy` | `/pic_programmer/` | `/sockets/` | - | - | `switching_clock` | 5 | 14.400828 | 0.41 |
| `orangecrab_ext_pll` | `digital_J4` | `power_U1` | - | `core` | `switching_clock` | 5 | - | - |
| `orangecrab_ext_pll` | `digital_J4` | `power_U2` | - | `io` | `switching_clock` | 5 | - | - |
| `orangecrab_ext_pll` | `digital_J4` | `power_U7` | - | `ddr` | `switching_clock` | 5 | - | - |
| `orangecrab_ext_pll` | `digital_U3` | `power_U1` | `logic` | `core` | `switching_clock` | 5 | - | - |
| `orangecrab_ext_pll` | `digital_U3` | `power_U2` | `logic` | `io` | `switching_clock` | 5 | - | - |
| `orangecrab_ext_pll` | `digital_U3` | `power_U7` | `logic` | `ddr` | `switching_clock` | 5 | - | - |
| `orangecrab_ext_pll` | `digital_U5` | `power_U1` | - | `core` | `switching_clock` | 5 | - | - |
| `orangecrab_ext_pll` | `digital_U5` | `power_U2` | - | `io` | `switching_clock` | 5 | - | - |
| `orangecrab_ext_pll` | `digital_U5` | `power_U7` | - | `ddr` | `switching_clock` | 5 | - | - |
| `splitflap_driver` | `analog_rf_U4` | `digital_U1` | - | `shift` | `digital_analog` | 5 | 0.405 | 0.35 |
| `splitflap_driver` | `analog_rf_U4` | `power_U10` | - | - | `switching_analog` | 8 | 2.095 | 0.33 |
| `splitflap_driver` | `analog_rf_U4` | `power_U2` | - | - | `switching_analog` | 8 | 3.19 | 6.725 |
| `splitflap_driver` | `analog_rf_U4` | `power_U6` | - | - | `switching_analog` | 8 | 3.880747 | 0.83 |
| `splitflap_driver` | `analog_rf_U4` | `power_U8` | - | - | `switching_analog` | 8 | 3.19 | 0.37 |
| `splitflap_driver` | `digital_U1` | `power_U10` | `shift` | - | `switching_clock` | 5 | 0.23 | 0.32 |
| `splitflap_driver` | `digital_U1` | `power_U2` | `shift` | - | `switching_clock` | 5 | 0.42 | 0.35 |
| `splitflap_driver` | `digital_U1` | `power_U6` | `shift` | - | `switching_clock` | 5 | 0.42 | 17.889027 |
| `splitflap_driver` | `digital_U1` | `power_U8` | `shift` | - | `switching_clock` | 5 | 0.42 | 21.07 |

## Separate check of the three logos

On a local copy of `orangecrab_ext_pll`, we changed only the three identical references
of the logos without pads. We used `G1`, `G2` and `G3` in file order.
The six group names, domains, members and nine pairs stayed the same.
Both builds gave the same board bytes and exit code in each mode.
The copy failed both checks. There were 48 overlaps in `missing` mode.
In `all` mode the placer placed 166 of 167 parts. It could not place `J2` and found 40 violations.
Do not count these gaps as results for the original board or as evidence for a new target.

| Region A | Region B | Missing | All |
| --- | --- | ---: | ---: |
| `digital_J4` | `power_U1` | 0 | 0 |
| `digital_J4` | `power_U2` | 0 | 0 |
| `digital_J4` | `power_U7` | 0 | 0 |
| `digital_U3` | `power_U1` | 0 | 0 |
| `digital_U3` | `power_U2` | 0 | 0 |
| `digital_U3` | `power_U7` | 0 | 0 |
| `digital_U5` | `power_U1` | 0.07 | 0.3625 |
| `digital_U5` | `power_U2` | 0.101981 | 0.2 |
| `digital_U5` | `power_U7` | 1.447001 | 0.33 |

## Option checks

In `missing` mode we set one option at a time to 0, 0.00003 mm and its default.
We used `complex_hierarchy` for linear power and `splitflap_driver` for the other three settings.
All 12 checks passed. Only the selected pairs changed source and target.
Zero removed the rule from the placer. Each positive value kept it active.
The C++ tests also check the rule selection and the priority of an explicit floorplan distance.
