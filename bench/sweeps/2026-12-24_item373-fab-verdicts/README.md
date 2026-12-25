# Fabrication profile verdicts on the 29 boards (item 373)

24 December 2026. HyperRoute audited the 8 KiCad 10.0.9 demo boards and the 21 boards of `bench/corpus/krt`, with their original copper.
"Before" is the program of commit `be97fdad`. "After" is the program of item 373. [audit.py](audit.py) made the table and [results.json](results.json), which has each finding.
Each board has the profile for its number of copper layers.

A finding does not prove an error on a board of a designer. The designer can have a different supplier or a finer process in mind.

## Verdicts

Without `--fab-profile`, the verdict and the exit code are the same before and after on each board.
With `--fab-profile`, 7 boards change to `drc-failed`. The table gives them in bold type.

| Board | Profile | Without the option | With it, before | With it, after | Findings before / after | Findings after |
|---|---|---|---|---|---:|---|
| `ecc83-pp` | `jlcpcb_2l_standard` | complete-clean (0) | complete-clean (0) | complete-clean (0) | 0 / 0 | none |
| `interf_u` | `jlcpcb_2l_standard` | complete-clean (0) | drc-failed (3) | drc-failed (3) | 1 / 1 | `copper_to_board_edge`: 1 |
| `pic_programmer` | `jlcpcb_2l_standard` | complete-clean (0) | complete-clean (0) | **drc-failed (3)** | 4 / 4 | `npth_to_copper`: 4 |
| `StickHub` | `jlcpcb_2l_standard` | drc-failed (3) | drc-failed (3) | drc-failed (3) | 5 / 5 | `copper_to_board_edge`: 3, `npth_to_copper`: 2 |
| `multichannel_mixer-unrouted` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | **drc-failed (3)** | 3 / 1 | `via_to_via`: 1 |
| `complex_hierarchy` | `jlcpcb_2l_standard` | complete-clean (0) | complete-clean (0) | **drc-failed (3)** | 27 / 27 | `below_min_pth_annular_ring`: 27 |
| `kit-dev-coldfire-xilinx_5213` | `jlcpcb_4l_standard` | complete-clean (0) | complete-clean (0) | complete-clean (0) | 3 / 0 | none |
| `video` | `jlcpcb_4l_standard` | drc-failed (3) | drc-failed (3) | drc-failed (3) | 1 / 1 | `copper_to_board_edge`: 1 |
| `cap_chain` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `esp_prog` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `fb_t2q_fresh` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | **drc-failed (3)** | 9 / 9 | `via_to_copper`: 9 |
| `fb_t2q_human` | `jlcpcb_2l_standard` | drc-failed (3) | drc-failed (3) | drc-failed (3) | 8 / 8 | `copper_spacing_violation`: 8 |
| `fb_t2q_pairs` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | **drc-failed (3)** | 9 / 9 | `via_to_copper`: 9 |
| `fb_t2q_pairs2` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | **drc-failed (3)** | 10 / 10 | `via_to_copper`: 10 |
| `flat_hierarchy` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | **drc-failed (3)** | 3 / 3 | `npth_to_copper`: 3 |
| `glasgow_revC` | `jlcpcb_4l_standard` | incomplete (2) | drc-failed (3) | drc-failed (3) | 7 / 5 | `below_min_pth_annular_ring`: 4, `copper_to_board_edge`: 1 |
| `haasoscope_pro_max_test` | `2026-standard-multilayer` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `lvds_converter_dualclk` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `orangecrab_ext_pll` | `jlcpcb_6l_standard` | drc-failed (3) | drc-failed (3) | drc-failed (3) | 173 / 171 | `below_min_pth_annular_ring`: 2, `copper_spacing_violation`: 26, `via_to_copper`: 143 |
| `qfn_csi_underpad_diff` | `jlcpcb_4l_standard` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `qfn_diffpair_escape` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `qfn_interior_pads` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `qfn_underpad_coupling` | `jlcpcb_2l_standard` | complete-clean (0) | complete-clean (0) | complete-clean (0) | 0 / 0 | none |
| `rp2350_fpga_eensy_prePlane` | `jlcpcb_6l_standard` | incomplete (2) | drc-failed (3) | drc-failed (3) | 229 / 228 | `below_min_track_width`: 158, `pth_to_copper_inner`: 13, `pth_to_copper_outer`: 5, `pth_to_hole`: 33, `via_to_copper`: 19 |
| `sonde_u` | `jlcpcb_2l_standard` | incomplete (2) | drc-failed (3) | drc-failed (3) | 1 / 1 | `copper_to_board_edge`: 1 |
| `splitflap_driver` | `jlcpcb_2l_standard` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `tigard` | `jlcpcb_4l_standard` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `ulx3s` | `jlcpcb_4l_standard` | incomplete (2) | incomplete (2) | incomplete (2) | 0 / 0 | none |
| `watchy` | `jlcpcb_4l_standard` | incomplete (2) | drc-failed (3) | drc-failed (3) | 8 / 8 | `copper_spacing_violation`: 4, `pth_to_copper_outer`: 4 |

## Reason for each changed verdict

Before the change, only findings for the track width, copper spacing, via ring and board edge changed the verdict. Each of these 7 boards has only findings for other limits, and the supplier confirms each limit.

| Board | Before | Reason for `drc-failed` |
|---|---|---|
| `pic_programmer` | `complete-clean` | The unplated holes of `P102`, `P105`, `P106` and `U3` are 0.0005 mm from the `GND` zone. The limit is 0.2 mm. |
| `complex_hierarchy` | `complete-clean` | 27 component holes have a ring of 0.125 mm. The limit for 2 layers is 0.18 mm. |
| `multichannel_mixer-unrouted` | `incomplete` | Two `GND` vias have the same position (136.96, 80.66). The limit between two via holes is 0.2 mm. |
| `flat_hierarchy` | `incomplete` | In the saved file, the unplated holes `HOLE2`, `HOLE3` and `HOLE5` are 0.0005 mm from the `GND` zone. The limit is 0.2 mm. The saved zone fill is not current, see below. |
| `fb_t2q_fresh` | `incomplete` | 9 via holes are 0.157 to 0.184 mm from a track of a different net. The limit is 0.2 mm. |
| `fb_t2q_pairs` | `incomplete` | The same 9 via holes. |
| `fb_t2q_pairs2` | `incomplete` | The same 9 via holes, and one more at 0.171 mm. |

The KiCad 10.0.9 DRC, with a hole distance of 0.3 mm and a hole-to-hole distance of 0.45 mm in the project rules, gives the same distance for each hole finding of these boards. It reports the two vias of `multichannel_mixer-unrouted` as `holes_co_located`.
For `complex_hierarchy`, the KiCad DRC with a rule for a minimum ring of 0.18 mm reports the same 27 pads, each with a ring of 0.125 mm.

**Saved zone fill.** The audit reads the zone fill in the file. It does not fill the zones again.

- `flat_hierarchy`: the project has a minimum hole distance of 0.25 mm, but the saved fill does not obey it. After KiCad 10.0.9 fills the zones again, the distance is 0.2505 mm, and the audit gives no finding and the verdict `incomplete`. Thus the correction for this board is to fill the zones again before the export.
- `pic_programmer`: the distance stays 0.0005 mm after KiCad fills the zones again. Thus the finding is correct for this project.

## False findings that are removed

The audit used the bounding rectangle of a rounded pad, and a round hole for a slot. The diameter of this hole was the first number of the drill size.

| Board | Removed | Cause |
|---|---|---|
| `kit-dev-coldfire-xilinx_5213` | 3 findings of `J201-3` | Slot. With these findings the verdict would change to `drc-failed`. KiCad gives no finding below the limits. |
| `multichannel_mixer-unrouted` | 2 findings of `J5-1` | Slot. |
| `glasgow_revC` | 2 findings of `J5` against `J5-1` and `J5-41` | Rounded pads, 0.181 mm before. |
| `orangecrab_ext_pll` | 2 findings of `C55-1` | Rounded pad, 0.180 mm before. 5 other findings of rounded pads stay, with a larger distance. |
| `rp2350_fpga_eensy_prePlane` | 1 finding of `Y1-3` | Rounded pad, 0.176 mm before. |

The two findings of the slot `H1` on `StickHub` stay. The nearest copper is now the `GND` zone at 0.0005 mm, not a track and an arc at 0 mm.
The slot can also hide a real finding, if the second number of the drill size is the larger one. A test has this case.

## The four defects

1. **Verdict.** Occurred. `FabCapabilityProfile::unconfirmed_limits` names the limits that the supplier does not confirm. Each other limit changes the verdict with `--fab-profile`.
2. **Order of two holes.** Occurred, on board files and Gerber files. The position gives the order. A Gerber finding names a hole by its number in the drill file, so this number still changes with the order of the file.
3. **Isolated thin Gerber track.** Occurred: the audit gave no finding for a track of 0.05 mm with a limit of 0.09 mm. It now measures the width of each island. The plotted Gerber files of `watchy`, `pic_programmer`, `glasgow_revC` and `StickHub` get no new finding.
4. **Bounding rectangle.** Occurred, as the table above shows.

**Pads of the type `connect`.** The audit compares them with the board edge. The type means a pad without paste. In the KiCad 10.0.9 library, 108 of these pads are copper round mounting holes, and `StickHub` uses the type for its solder jumper `JP1`. `JP1-1` is 0.135 mm from the edge, and the limit is 0.2 mm.
The KiCad DRC does not compare them: a test board with a pad at 0.135 mm gives `copper_edge_clearance` for the type `smd` and nothing for `connect`.

## Default routes

Both programs routed the DSN file of each of the 29 boards with the default options and one thread. The session files are byte-identical, except for the file name in the first line, which is different in this test. The `[golden]` tests pass.
