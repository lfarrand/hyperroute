# Item 375. Nets that have only a name, before and after the correction

On 24 December 2026, `tools/board_fact_verify.py` started to read the net form of KiCad 10, `(net "GND")`. Before, a board in this form had no net on its pads, tracks, vias and zones.

The baseline is `main` at `c1cbf41b`. The boards are 115 board files in the repository and the 19 demo boards of KiCad 10.0.9, so 134 files. The 17 held-out boards are not in this record. [results.json](results.json) has the values of each file.

## Result

| Check | Result |
|---|---|
| Files without a name-only net | 80 of 80 have the same result as `main`: 77 have byte-identical facts, and the tool refuses 3 fuzz inputs with the same error |
| Files with a name-only net | 51 of 54 have new facts. The other 3 are fuzz inputs without a net on an item that the tool reads |
| Nets before and after KiCad 10.0.9 saves the board | 123 boards and 233,574 items compared. The net is the same for all items, except 10 items on 2 boards |
| Files without this comparison | 11 fuzz inputs. KiCad cannot load them, or the tool refuses them |

To compare the facts with `main`, the run used the inputs of the connectivity function in place of its output. The code of this function is the same in the two versions, so equal inputs give equal facts.
The comparison with the saved board finds each item by its position. KiCad changes the order of the items.

**The 10 items are changes by KiCad, not by the reader.**
They are on `lpddr4-test-board` (9) and `01_two_layer_numeric_nets` (1). KiCad gives the net `GND` to copper when it loads the board. `pcbnew` shows `GND` before the save.

## Other facts that change when KiCad saves a board

"Done when" says that the facts stay the same. This is true for the nets. These other facts can change. [Item 389](../../../docs/PLAN.md#389-give-the-board-fact-tool-the-correct-layers-footprints-arcs-and-pad-shapes) is for them. Item 375 does not correct them, because each correction changes the facts of files in the old form, and these must stay byte-identical to `main`.

- KiCad adds a UUID to an item that does not have one. The pad identities of these boards change.
- The tool does not read the `module` footprints of KiCad 5 and before. After the save, 1 board has pads that the tool did not see before.
- The tool does not know the layer name `F&B.Cu`. After the save, KiCad writes the two layers, and pads or zones of 5 boards appear.
- **The tool puts `B.Cu` directly after `F.Cu`.** KiCad 9 and 10 give `B.Cu` the number 2, and the tool sorts by number. A via from `F.Cu` to `B.Cu` then has no inner layers.
- Some text labels change.

## Open nets

On `main`, each pair of pads on a name-only board was "not connected", because no pad had a net. The tool now gives a result for each net.
The table compares the open nets with the reader of `tools/kicad_noswig.py`. The two agree on 37 of the 49 boards that KiCad can load.

**The tool still reports false open connections on 8 boards. Do not use its geometry as the only check of a routed board with more than two layers.**

| Board | Open nets in the facts | Open nets in the native reader | With the correct layer order |
|---|---:|---:|---:|
| `jetson-agx-thor-baseboard` | 371 | 0 | 142 |
| `kit-dev-coldfire-xilinx_5213` | 63 | 0 | 0 |
| `video` | 59 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 31 | 2 | 2 |

- The last column is a test of the cause, not a part of this change.
- The 142 nets that stay on `jetson-agx-thor-baseboard` come from track arcs. The board has 2,420 arcs, and the tool does not read arcs. With the layer order and the arcs corrected, no net is open.
- The 2 nets that stay on `rp2350_fpga_eensy_prePlane` are open. KiCad 10.0.9 reports them also.
- `tuned` and `arc-pair` have one false open net each, and `native-layers` has two. They have track arcs also.
- `usb_c` has one. The tool uses a circle for each pad. The `VBUS` track stops at the corner of the square pad `J2-1`, outside the circle.
- `reuse-target` has one more open net than the native reader, and the tool is correct. KiCad 10.0.9 also reports `VCC` as open from `R5` to `TP1`. These pads are outside the board outline, and the native reader does not count such pads.
- On `qfn_diffpair_escape`, `qfn_interior_pads` and `cutout`, the native reader finds one open net that the tool does not find. The tool uses a circle for each pad and the outline for each zone.

## Rules of the reader

`read_net()` in `tools/kicad_noswig.py` reads the net for all four item types. The rules are those of `src/kicad_pcb.cpp` and of the reader in `tools/kicad_noswig.py`.

- A quoted value is a name, also if it has only digits. `(net "42")` is not net number 42.
- An item without `(net ...)` gives `None`. A net without a name gives an empty string. In the facts, the two are the same, because KiCad 10 writes no net for the two cases.
- Each other form, such as `(net)`, `(net 1.5)` or `(net "1" "GND")`, gives an error with the item and the form. The program prints it and stops with code 2.
- A number that is not in the net table gives an empty name, as in the two other readers.
- In a zone, `net_name` has priority over the number. `src/kicad_pcb.cpp` uses the number first. The two are different only if the file contradicts itself. KiCad 10.0.9 uses `net_name`, and `main` did also.

## Tools examined

**Corrected:**

| Tool | Fault |
|---|---|
| `tools/board_fact_verify.py` | No net for each name-only pad, track and via, and for each zone without `net_name` |
| `tools/verify_power_refill.py` | A quoted name with only digits was a net number in a file that also has a net table |
| `tools/qualify_optional_modes.py` | The same fault |
| `tools/heldout_corpus.py` | A pad on a net with the name `"0"` had no net |
| `tools/placement_eval.py` | A pad, a track, a via or a zone on a net with the name `"0"` had no net |

`sexpr_parse()` in `tools/kicad_roundtrip.py` now marks a quoted value. `heldout_corpus.py` needs this mark.

**Correct before, not changed:** `kicad_noswig.py`, `native_roundtrip_check.py`, `visual_report.py` and `corpus.py` read the two forms. `tiled_video.py` reads one KiCad 10 board that has a fixed checksum.

**Use one of these readers:** `ai_layout_bench.py`, `bypass_refill.py`, `compare_routes.py`, `connectivity_score.py`, `decoupling_placement_eval.py`, `demo_placement_score.py`, `designer_replay.py`, `gap_report.py`, `netlist_check.py`, `review_record.py`, and `pad_explain.py` in the plugin.

**Read the net from `pcbnew` or from the KiCad API:** `external_bench.py`, `incremental_check.py`, `rule_corpus.py`, and `route_preview.py` in the plugin.

**Read no net from a board file:** `ab_bench.py`, `bench.py`, `connectivity_diff.py`, `fab_output_check.py`, `ipc_headless_check.py`, `other_routers.py`, `paired_bench.py`, `reduce_case.py`, `region_agreement.py`, `release_manifest.py`, `session_copper.py`, `variant_matrix.py`, and `hr_bridge.py`, `hr_core.py` and `plugin_tabs.py` in the plugin.

## Boards with new facts

On `main`, no pad, track or via of these boards had a net. Only `cutout` had a zone with a net. The columns show the items that have a net now.

| Board | Pads | Tracks and vias | Zones | Nets | Open nets | Open nets in the native reader |
|---|---:|---:|---:|---:|---:|---:|
| `krt/cap_chain` | 8 of 8 | 0 of 0 | 0 of 0 | 4 | 4 | 4 |
| `krt/esp_prog` | 70 of 77 | 0 of 0 | 0 of 0 | 24 | 17 | 17 |
| `krt/fb_t2q_fresh` | 220 of 479 | 540 of 540 | 0 of 0 | 81 | 59 | 59 |
| `krt/fb_t2q_pairs` | 220 of 479 | 540 of 540 | 0 of 0 | 81 | 59 | 59 |
| `krt/fb_t2q_pairs2` | 220 of 479 | 539 of 539 | 0 of 0 | 81 | 59 | 59 |
| `krt/glasgow_revC` | 1130 of 1141 | 0 of 0 | 0 of 2 | 251 | 226 | 226 |
| `krt/lvds_converter_dualclk` | 76 of 76 | 0 of 0 | 0 of 1 | 22 | 14 | 14 |
| `krt/orangecrab_ext_pll` | 909 of 924 | 878 of 878 | 0 of 6 | 169 | 151 | 151 |
| `krt/qfn_csi_underpad_diff` | 8 of 53 | 0 of 0 | 0 of 0 | 4 | 4 | 4 |
| `krt/qfn_diffpair_escape` | 6 of 33 | 3 of 3 | 0 of 0 | 5 | 0 | 1 |
| `krt/qfn_interior_pads` | 11 of 37 | 3 of 3 | 0 of 0 | 8 | 1 | 2 |
| `krt/qfn_underpad_coupling` | 8 of 33 | 1 of 1 | 0 of 0 | 8 | 0 | 0 |
| `krt/rp2350_fpga_eensy_prePlane` | 374 of 381 | 974 of 974 | 0 of 1 | 101 | 31 | 2 |
| `krt/splitflap_driver` | 284 of 297 | 0 of 0 | 0 of 0 | 83 | 83 | 83 |
| `krt/tigard` | 396 of 434 | 0 of 0 | 0 of 3 | 85 | 85 | 85 |
| `krt/ulx3s` | 1160 of 1173 | 0 of 0 | 0 of 33 | 329 | 287 | 287 |
| `krt/watchy` | 276 of 296 | 0 of 0 | 0 of 12 | 84 | 53 | 53 |
| `large/jetson-agx-thor-baseboard/jetson-agx-thor-baseboard` | 4950 of 4999 | 23793 of 23793 | 113 of 187 | 1423 | 371 | 0 |
| `sweeps/2026-12-17_item101-layout-reuse/after-item96/corrected/after` | 5 of 5 | 0 of 0 | 0 of 0 | 2 | 2 | 2 |
| `sweeps/2026-12-17_item101-layout-reuse/after-item96/corrected/before` | 5 of 5 | 0 of 0 | 0 of 0 | 2 | 2 | 2 |
| `sweeps/2026-12-17_item90-native-arcs/tuned` | 4 of 4 | 19 of 19 | 0 of 0 | 2 | 1 | 0 |
| `sweeps/2026-12-19_item116-pour-intrusion/cutout` | 2 of 2 | 4 of 4 | 1 of 1 | 1 | 0 | 1 |
| `demos/complex_hierarchy/complex_hierarchy` | 165 of 165 | 365 of 365 | 168 of 168 | 53 | 0 | 0 |
| `demos/kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213` | 812 of 821 | 3187 of 3187 | 3 of 3 | 278 | 63 | 0 |
| `demos/pic_programmer/pic_programmer` | 236 of 247 | 376 of 376 | 1 of 1 | 111 | 0 | 0 |
| `demos/video/video` | 2046 of 2118 | 8740 of 8740 | 2 of 2 | 588 | 59 | 0 |
| `fuzz/kicad_pcb_corpus/02_four_layer_stackup_vias_zones` | 4 of 4 | 5 of 5 | 1 of 3 | 2 | 1 | 1 |
| `fuzz/kicad_pcb_corpus/03_six_layer_bga_backdrill` | 4 of 4 | 2 of 2 | 0 of 0 | 3 | 1 | 1 |
| `fuzz/kicad_pcb_corpus/05_thermal_family` | 1 of 1 | 2 of 2 | 4 of 4 | 1 | 0 | 0 |
| `fuzz/kicad_pcb_corpus/07_cap_chain` | 2 of 2 | 0 of 0 | 0 of 0 | 2 | 0 | 0 |
| `fuzz/regressions/wildcard-copper-layer` | 1 of 1 | 0 of 0 | 0 of 0 | 1 | 0 | KiCad cannot load it |
| `fuzz/regressions/zone-polygons` | 1 of 1 | 2 of 2 | 1 of 2 | 1 | 0 | KiCad cannot load it |
| `rules/complex_hierarchy-rules` | 165 of 165 | 365 of 365 | 168 of 168 | 53 | 0 | 0 |
| `rules/pic_programmer-rules` | 236 of 247 | 376 of 376 | 1 of 1 | 111 | 0 | 0 |
| `fixtures/arc-pair` | 4 of 4 | 3 of 3 | 0 of 0 | 2 | 1 | 0 |
| `fixtures/large_board_regions/jetson-j2` | 8 of 10 | 0 of 0 | 0 of 0 | 3 | 3 | 3 |
| `fixtures/large_board_regions/kintex-vdc` | 11 of 11 | 0 of 0 | 0 of 0 | 5 | 2 | 2 |
| `fixtures/large_board_regions/lpddr4-j1` | 10 of 12 | 0 of 0 | 0 of 0 | 6 | 1 | 1 |
| `fixtures/large_board_regions/polarfire-y5` | 14 of 14 | 0 of 0 | 0 of 0 | 11 | 2 | 2 |
| `fixtures/native-back` | 5 of 5 | 1 of 1 | 0 of 0 | 2 | 2 | 2 |
| `fixtures/native-front` | 4 of 4 | 1 of 1 | 0 of 0 | 2 | 2 | 2 |
| `fixtures/native-layers` | 4 of 4 | 0 of 0 | 0 of 0 | 2 | 2 | 0 |
| `fixtures/native-stackup-vias-zones` | 4 of 4 | 5 of 5 | 1 of 3 | 2 | 1 | 1 |
| `fixtures/netlist_check/open_and_short` | 8 of 9 | 6 of 6 | 0 of 0 | 4 | 1 | 1 |
| `fixtures/protection_switch/usb_c` | 102 of 106 | 240 of 240 | 2 of 2 | 16 | 1 | 0 |
| `fixtures/release_package/special-features` | 8 of 9 | 11 of 11 | 0 of 0 | 8 | 0 | 0 |
| `fixtures/reuse-reference` | 5 of 5 | 0 of 0 | 0 of 0 | 2 | 2 | 2 |
| `fixtures/reuse-target` | 5 of 5 | 0 of 0 | 0 of 0 | 2 | 2 | 1 |
| `fixtures/via_protection/filled_capped` | 2 of 2 | 3 of 3 | 0 of 0 | 1 | 0 | 0 |
| `fixtures/via_protection/not_stated` | 2 of 2 | 3 of 3 | 0 of 0 | 1 | 0 | 0 |
| `fixtures/via_protection/tented_only` | 2 of 2 | 3 of 3 | 0 of 0 | 1 | 0 | 0 |
