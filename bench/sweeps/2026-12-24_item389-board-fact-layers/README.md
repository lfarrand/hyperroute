# Item 389. The board fact tool and KiCad 10.0.9 on all public boards

On 24 December 2026, `tools/board_fact_verify.py` started to use the correct layer order, track arcs, `module` footprints, the layer name `F&B.Cu`, pad shapes and zone fills. The judge is `kicad-cli pcb drc` 10.0.9.

The baseline is `0c568137` (item 375). The boards are 115 board files in the repository and the 19 demo boards of KiCad 10.0.9, so 134 files. The 17 held-out boards are not in this record, and no program of this item read them. [results.json](results.json) has the values of each file.

## Result

| Check | Before | Now |
|---|---:|---:|
| Boards that KiCad can load | 123 | 123 |
| The same open nets as KiCad | 94 | 117 |
| Sum of the open nets of these 123 boards | 4,909 | 1,627 |
| The same facts before and after KiCad saves the board | not measured | 121 |

- 6 boards do not have the open nets of KiCad. The reasons are below. None of them is a false open or a missed open connection between two pads.
- 2 boards do not have the same facts after the save, because KiCad changes the net of an item.
- 11 files are fuzz inputs that KiCad cannot load.
- KiCad stops its list of open connections at 499. This occurs on `glasgow_revC`, `haasoscope_pro_max_test`, `orangecrab_ext_pll` and `ulx3s`. For these boards, the DRC ran for a part of the nets at a time. The open nets are the same.

## Boards that do not agree with KiCad

**The open nets:**

| Board | Net | Reason |
|---|---|---|
| `krt/cap_chain` | `DPB_P` | KiCad finds the items of its list by UUID, and two footprints have the same UUIDs. The list names incorrect pads. The number of open connections is the same (4). A copy with new UUIDs gives the same nets as the tool |
| `case1a_fp_copper_poly_crossing.routed` | `NetB` | A via touches nothing. All pads of the net are connected |
| `case2_per_pad_local_clearance.routed` | `NetA` | A via touches nothing. All pads of the net are connected |
| `item116-pour-intrusion/cutout` | `SIG` | The net has four tracks and no pad |
| `01_two_layer_numeric_nets` | `SIG` | The net has one pad. A track and a via do not touch it |
| `03_six_layer_bga_backdrill` | `CLK_P`, `CLK_N` | Each net has one pad. Other copper of the net does not touch it |

The facts give groups of connected pads. A piece of copper without a pad is not in them, so the last five are not findings of the tool.

**The facts after a save:** KiCad gives the net `GND` to copper that touches `GND` when it loads the board. The file does not have this net. On `lpddr4-test-board`, seven of the nine vias have no net in the file and two have `TMS_JTAG`. On `01_two_layer_numeric_nets`, one track has `SIG` in the file. Item 375 found the same 10 items. The tool keeps the net of the file. The connected pads do not change.

## What each point corrected

1. **Layer order.** 21 boards in the old form change with this point only. The open nets of `CM5_MINIMA_3` go from 41 to 17, those of `One-Air-Max` from 27 to 10, and those of `RoyalBlue54L-Feather` from 31 to 2.
2. **Track arcs.** The contact rules now come from `tools/kicad_noswig.py`. The check of a reference plane follows the arc.
3. **`module` footprints.** The fuzz input `empty-pad-zone-connect` now gives an error, because its pad has an unknown net form. KiCad cannot load it.
4. **`F&B.Cu`.** KiCad reads a plated pad as a pad on all copper layers, also if the file gives fewer layers. A pad without a plated hole does not connect its layers, and KiCad uses the first of them. The tool now does the same.
5. **Pad shapes.** A layer without its ring connects only at the hole.
6. **Zones.** The tool uses the fill. The new fact `zone_outline_nets` names the nets with a zone that has no fill in the file. The tool uses the outline for these. An answer about a connection has `zone_geometry` with `fill` or `outline`.
   - KiCad writes `(fill yes` for a zone that it filled. If such a zone has no filled polygon, it has no copper, and the tool does not use its outline.
   - The check of a reference plane uses the outline, as before. The result says this.
7. **Two more, found by this run.** A drawing on copper that has a net connects (`One-Air-Max`). The angle of a footprint is from -180 to 180 degrees, as KiCad writes it.

## Boards with changed facts

The points are those of the list above. The new fact `zone_outline_nets` is in each result and is not a change in these tables.

**The old net form (29 of 80 boards):**

| Board | Points | Open nets before | Open nets now | Open nets in KiCad |
|---|---|---:|---:|---:|
| `corpus/copperhead/test/fixtures/microboards/four-layer/board` | 1 | 6 | 6 | 6 |
| `corpus/copperhead/test/fixtures/microboards/six-layer/board` | 1 | 19 | 19 | 19 |
| `corpus/copperhead/test/fixtures/microboards/via-span/board` | 1 | 6 | 6 | 6 |
| `corpus/krt/fb_t2q_human` | 2 | 7 | 2 | 2 |
| `corpus/krt/haasoscope_pro_max_test` | 1 | 228 | 228 | 228 |
| `corpus/krt/sonde_u` | 5 | 26 | 26 | 26 |
| `corpus/large/kintex-410t-devboard/k410t-devboard` | 1, 2, 4, 5, 6 | 489 | 1 | 1 |
| `corpus/large/lpddr4-test-board/lpddr4-test-board` | 1, 2 | 112 | 0 | 0 |
| `corpus/large/polarfire-som/polarfire-som` | 1, 2, 4, 6 | 326 | 1 | 1 |
| `corpus/large/rdimm-ddr4-tester/data-center-rdimm-ddr4-tester` | 2, 4 | 292 | 0 | 0 |
| `corpus/large/rdimm-ddr5-tester/data-center-rdimm-ddr5-tester` | 1, 2, 6 | 419 | 4 | 4 |
| `sweeps/2026-11-23_item16-via-pair-prep/fixtures/f3_signal_trunk_via_pair_4l/f3_signal_trunk_via_pair_4l` | 1 | 3 | 3 | 3 |
| `sweeps/2026-11-23_per-pad-clearance-qualification/conditional-land/connected` | 1 | 1 | 1 | 1 |
| `sweeps/2026-11-23_per-pad-clearance-qualification/conditional-land/foreign` | 1 | 1 | 1 | 1 |
| `sweeps/2026-11-23_per-pad-clearance-qualification/conditional-land/stripped` | 1 | 1 | 1 | 1 |
| `sweeps/2026-11-23_ulx3s-drc-reduction/repros/pad_clearance_copper_and_hole` | 1 | 1 | 1 | 1 |
| `sweeps/2026-12-17_item94-escape-lanes/fixture/blind` | 1 | 0 | 0 | 0 |
| `sweeps/2026-12-17_item94-escape-lanes/fixture/micro` | 1 | 0 | 0 | 0 |
| `demos/cm5_minima/CM5_MINIMA_3` | 1, 2, 4 | 41 | 0 | 0 |
| `demos/jetson-agx-thor-baseboard/jetson-agx-thor-baseboard` | 1, 2 | 366 | 0 | 0 |
| `demos/multichannel/multichannel_mixer-unrouted` | 4, 5, 6 | 61 | 61 | 61 |
| `demos/openair-max/One-Air-Max` | 1, 2, 6, 7 | 27 | 0 | 0 |
| `demos/royalblue54L_feather/RoyalBlue54L-Feather` | 1, 6 | 31 | 0 | 0 |
| `demos/royalblue54L_feather/nfc_antenna/RoyalBlue54L-NFC-Antenna/RoyalBlue54L-NFC-Antenna` | 2 | 0 | 0 | 0 |
| `demos/stickhub/StickHub` | 2 | 37 | 0 | 0 |
| `demos/tiny_tapeout/tinytapeout-demo` | 1 | 1 | 1 | 1 |
| `demos/vme-wren/vme-wren` | 1, 2, 5, 6 | 620 | 0 | 0 |
| `fuzz/kicad_pcb_corpus/01_two_layer_numeric_nets` | 3 | 0 | 0 | 1 |
| `tests/fixtures/bypass/slot` | 6 | 2 | 3 | 3 |

**The net form of KiCad 10 (32 of 54 boards):**

| Board | Points | Open nets before | Open nets now | Open nets in KiCad |
|---|---|---:|---:|---:|
| `corpus/krt/fb_t2q_fresh` | 7 | 59 | 59 | 59 |
| `corpus/krt/fb_t2q_pairs` | 7 | 59 | 59 | 59 |
| `corpus/krt/fb_t2q_pairs2` | 7 | 59 | 59 | 59 |
| `corpus/krt/glasgow_revC` | 1, 2, 5 | 226 | 226 | 226 |
| `corpus/krt/lvds_converter_dualclk` | 5 | 14 | 14 | 14 |
| `corpus/krt/orangecrab_ext_pll` | 1, 2, 5 | 151 | 151 | 151 |
| `corpus/krt/qfn_csi_underpad_diff` | 1 | 4 | 4 | 4 |
| `corpus/krt/qfn_diffpair_escape` | 5 | 0 | 1 | 1 |
| `corpus/krt/qfn_interior_pads` | 5 | 1 | 2 | 2 |
| `corpus/krt/rp2350_fpga_eensy_prePlane` | 1, 2, 5 | 31 | 2 | 2 |
| `corpus/krt/splitflap_driver` | 5 | 83 | 83 | 83 |
| `corpus/krt/tigard` | 1, 2, 5 | 85 | 85 | 85 |
| `corpus/krt/ulx3s` | 1, 2, 5 | 287 | 287 | 287 |
| `corpus/krt/watchy` | 1, 5 | 53 | 53 | 53 |
| `corpus/large/jetson-agx-thor-baseboard/jetson-agx-thor-baseboard` | 1, 2 | 371 | 0 | 0 |
| `sweeps/2026-12-17_item90-native-arcs/tuned` | 2 | 1 | 0 | 0 |
| `sweeps/2026-12-19_item116-pour-intrusion/cutout` | 6 | 0 | 1 | 2 |
| `demos/kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213` | 1 | 63 | 0 | 0 |
| `demos/video/video` | 1 | 59 | 0 | 0 |
| `fuzz/kicad_pcb_corpus/02_four_layer_stackup_vias_zones` | 1, 2 | 1 | 1 | 1 |
| `fuzz/kicad_pcb_corpus/03_six_layer_bga_backdrill` | 1, 2 | 1 | 1 | 3 |
| `fuzz/kicad_pcb_corpus/05_thermal_family` | 1 | 0 | 0 | 0 |
| `fuzz/regressions/empty-pad-zone-connect` | 3 | 0 | error | cannot load |
| `tests/fixtures/arc-pair` | 2 | 1 | 0 | 0 |
| `tests/fixtures/large_board_regions/jetson-j2` | 1 | 3 | 3 | 3 |
| `tests/fixtures/large_board_regions/kintex-vdc` | 1 | 2 | 2 | 2 |
| `tests/fixtures/large_board_regions/lpddr4-j1` | 1 | 1 | 1 | 1 |
| `tests/fixtures/large_board_regions/polarfire-y5` | 1 | 2 | 2 | 2 |
| `tests/fixtures/native-layers` | 1, 2 | 2 | 0 | 0 |
| `tests/fixtures/native-stackup-vias-zones` | 1, 2 | 1 | 1 | 1 |
| `tests/fixtures/protection_switch/usb_c` | 5 | 1 | 0 | 0 |
| `tests/fixtures/release_package/special-features` | 1 | 0 | 0 | 0 |

## Known limits

- **`tools/kicad_noswig.py` has these faults, and this item does not correct them.** It has the two sides of a trapezoid with `rect_delta 0 Y` in the wrong places (item 384 is for this). It uses the listed layers of a plated pad and not all layers. It connects all layers of a pad that has no plated hole. The tool of this item does not use these parts.
- An arc of a custom pad and a curve on copper (`gr_curve`) have no shape in that reader. No public board has an incorrect result because of this.
- One test had an arc that crosses only the last 0.1 mm of a rectangular pad. KiCad 10.0.9 reports this connection as open, and the tool does not. The two agree if the arc goes 0.3 mm into the pad.
- With an outline and not a fill, a connection is an estimate.

## Review of 25 December 2026

The cases in `tests/python/test_board_fact_geometry.py` use the layer numbers of both KiCad 8 and KiCad 9. On `ed26dfb5`, 17 nets in each form had the wrong number of pad groups. The same cases now give the expected number.

- Fourteen nets concern custom pads. A circle, rectangle or polygon with `fill no` has no copper in its centre. Check both fill states at the centre, on the stroke and beyond the stroke, at 0 and 90 degrees. The rectangle and polygon tests with a track 0.18 mm past the edge need the 0.30 mm stroke. For a circle KiCad 10.0.9 tests track contact at the nominal radius. The outside half of the stroke cannot establish a connection. A filled disk includes its centre. A hollow one has only the circumference, apart from the anchor.
- One net has an old fill from x = 8 to 22 mm. The outline ends at x = 12 mm. The tool discards the suspect island, keeps valid islands on each layer and lists the net in `zone_refill_nets`. A `pads_connected` answer that cannot be established from the remaining copper is refused with `zone_refill_required`. The witness says `refill_required`. Refill in KiCad and save the board before asking again. The check finds copper outside the outline or in a cutout. It cannot detect every stale fill inside the boundary.
- Two nets have a gap that the former minimum sizes closed. The 4 µm track ends 4 µm before the pad. The centre of the 60 µm via is 64 µm from the centreline of the 40 µm track. Moving the track ends to 1 µm and 45 µm respectively connects them.
- Reversing only the upper-left corner of the trapezoid now changes the two groups to one and fails the test in both forms.

A separate board has 48 circle contacts in each numbering system. A 0.20 mm track stops 0 to 0.32 mm beyond the nominal circle. At 0.09 mm the track connects and at 0.11 mm it is open. At 0.32 mm even a 0.80 mm stroke leaves it open. Four cases have a second track to the anchor. The test checks both groups and the answer to `pads_connected` before and after KiCad saves the board. On `353bddf7` 24 cases per board incorrectly gave one group.

The boundary check splits each saved edge where it crosses the outline. It checks the vertices and, for any outside span, splits again at each limit of the following allowances. A gap between two allowances invalidates the whole island.

- A sloping edge allows 3 nm for integer intersections. A fillet at a concave corner can add copper in the triangle from the corner to the two tangent points. Their positions allow 3 nm for rounding.
- The saved fill and the reader can use different chords of an arc. The check allows the 5 µm sampling error along the source arc, between its end directions.
- Cutouts still exclude copper. Tests with a gap of 1 nm and an intrusion of 1 nm distinguish the two at the 3 nm and 4 nm tangency limits.

**A saved fill and a refill are different evidence.** On the synthetic 2 mm fillet, KiCad 10.0.9 keeps the saved contact before and after saving the board. With `--refill-zones` it opens the connections at tips 0.45, 1.50 and 2.25 mm from both sides. The check rejects the last two tips. At 1.50 mm the two offsets sum to 3 mm even though the midpoints either side are inside the triangle. Without other copper the tool refuses to confirm the connection. A separate track still connects the pads.

The check does not reconstruct a fillet or refill a zone. **A stale tip inside the triangle can still give a connected answer.** The 0.45 mm case demonstrates this limit. Refill and save in KiCad when a result must apply to a new fill.

The self-crossing teardrop on `Net-(C301-Pad2)` in `complex_hierarchy` and its rules copy carries a refill warning. Its saved fill goes 34 nm past the boundary. The remaining copper connects the pads.

## Tests

`tests/python/test_board_fact_geometry.py` has one board for each point, in the numbers of KiCad 8 and of KiCad 9. Its live test compares the open nets with the DRC, and the facts before and after a save. 52 of 53 changes made on purpose in the new code fail a test. The other one has no effect on the result.
