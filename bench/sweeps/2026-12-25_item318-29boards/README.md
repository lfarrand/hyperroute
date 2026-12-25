# Item 318: Unassigned pin identity check on the 29 boards

**Date:** 2026-12-25
**Plan item:** 318
**Environment:** WSL2 Ubuntu 24.04 x86_64, KiCad `10.0.9`, slot `in use` (no speed claims).
**Boards:** The 8 KiCad 10.0.9 demos and the 21 boards of `bench/corpus/krt`, as filed (no routing run).

## Summary

- **Boards checked:** 29 (8 demos, 21 KRT boards), covering 1,393 unassigned (`N/C`) electrical IPC-D-356 pad records across 12,623 total IPC-D-356 pads.
- **Verdict changes:** 0 of 29 boards changed `geometry_verdict`.
- **Finding changes:** 1 of 29 boards (`watchy`) gained 4 `unassigned_pin_ambiguous` findings (`missing_pin_number`), all on footprint `J2`.
- **Unassigned pin shorts:** 0 across all 29 boards.
- **Repeated pad numbers and duplicate observations:** `ulx3s` has 4 crosshair alignment marks on `U1-X` (each with two overlapping `327` records at the same coordinates). All 4 collapse to one pin each with 0 false shorts and 0 ambiguities. Single unnumbered pads (`FID1` to `FID6` on `glasgow_revC` and `orangecrab_ext_pll`, `P3` on `pic_programmer`, `D101` and `D102` on `kit-dev-coldfire-xilinx_5213`, `U3` on `flat_hierarchy`, `U12` to `U19` on `video`) sit alone on their physical groups and produce 0 false findings.
- **Item 108 ledger for Item 318 findings:** All 4 `watchy` `J2` ambiguities match KiCad 10.0.9 DRC `clearance (actual 0.0000 mm)` violations between `PTH pad [<no net>] of J2` and `Pad [<no net>] of J2 on F.Cu` and are classified as `unnumbered_nc_pad_overlap_zero_gap_clearance` (`unattributed_disagreements = 0`, `uncompared = 0` on `watchy`).

## Per-board results

| Suite | Board | Copper layers | IPC pads | N/C pads | Pre-318 verdict | New verdict | N/C shorts | N/C ambiguities |
| --- | --- | ---: | ---: | ---: | --- | --- | ---: | ---: |
| demos | `ecc83-pp` | 2 | 33 | 0 | pass | pass | 0 | 0 |
| demos | `interf_u` | 2 | 379 | 6 | pass | pass | 0 | 0 |
| demos | `pic_programmer` | 2 | 240 | 4 | pass | pass | 0 | 0 |
| demos | `StickHub` | 2 | 273 | 0 | fail | fail | 0 | 0 |
| demos | `multichannel_mixer-unrouted` | 2 | 327 | 47 | fail | fail | 0 | 0 |
| demos | `complex_hierarchy` | 2 | 165 | 0 | pass | pass | 0 | 0 |
| demos | `kit-dev-coldfire-xilinx_5213` | 4 | 821 | 9 | pass | pass | 0 | 0 |
| demos | `video` | 4 | 2118 | 72 | fail | fail | 0 | 0 |
| krt | `cap_chain` | 2 | 8 | 0 | fail | fail | 0 | 0 |
| krt | `esp_prog` | 2 | 75 | 5 | fail | fail | 0 | 0 |
| krt | `fb_t2q_fresh` | 2 | 479 | 259 | fail | fail | 0 | 0 |
| krt | `fb_t2q_human` | 2 | 479 | 259 | fail | fail | 0 | 0 |
| krt | `fb_t2q_pairs` | 2 | 479 | 259 | fail | fail | 0 | 0 |
| krt | `fb_t2q_pairs2` | 2 | 479 | 259 | fail | fail | 0 | 0 |
| krt | `flat_hierarchy` | 2 | 241 | 3 | fail | fail | 0 | 0 |
| krt | `glasgow_revC` | 4 | 1137 | 7 | fail | fail | 0 | 0 |
| krt | `haasoscope_pro_max_test` | 10 | 1070 | 0 | fail | fail | 0 | 0 |
| krt | `lvds_converter_dualclk` | 2 | 76 | 0 | fail | fail | 0 | 0 |
| krt | `orangecrab_ext_pll` | 6 | 922 | 13 | fail | fail | 0 | 0 |
| krt | `qfn_csi_underpad_diff` | 4 | 53 | 45 | fail | fail | 0 | 0 |
| krt | `qfn_diffpair_escape` | 2 | 33 | 27 | fail | fail | 0 | 0 |
| krt | `qfn_interior_pads` | 2 | 37 | 26 | fail | fail | 0 | 0 |
| krt | `qfn_underpad_coupling` | 2 | 33 | 25 | pass | pass | 0 | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | 6 | 376 | 2 | fail | fail | 0 | 0 |
| krt | `sonde_u` | 2 | 108 | 0 | fail | fail | 0 | 0 |
| krt | `splitflap_driver` | 2 | 295 | 11 | fail | fail | 0 | 0 |
| krt | `tigard` | 4 | 428 | 32 | fail | fail | 0 | 0 |
| krt | `ulx3s` | 4 | 1171 | 11 | fail | fail | 0 | 0 |
| krt | `watchy` | 4 | 288 | 12 | fail | fail | 0 | 4 |

## Item 108 ledger: changed findings and pad evidence

Only `watchy` has new findings from Item 318. Its overall `geometry_verdict` stays `fail` because the board as filed also has 53 opens and 1 short on `AE1`.

| Board | Group | Code | Classification | Layers | Pads and coordinates (um) | Cause |
| --- | ---: | --- | --- | --- | --- | --- |
| `watchy` | 254 | `unassigned_pin_ambiguous` (`missing_pin_number`) | `unnumbered_nc_pad_overlap_zero_gap_clearance` | `F.Cu`, `In1.Cu`, `In2.Cu`, `B.Cu` | `J2` `317` `A00` (L256) and `J2` `327` `A01` (L257) at `(29649.42, 19928.84)` | Two unnumbered `<no net>` pads of `J2` overlap at 0.0000 mm. KiCad DRC reports `clearance (actual 0.0000 mm)`. IPC-D-356 omits pin numbers and cannot distinguish one pad from two. |
| `watchy` | 255 | `unassigned_pin_ambiguous` (`missing_pin_number`) | `unnumbered_nc_pad_overlap_zero_gap_clearance` | `F.Cu`, `In1.Cu`, `In2.Cu`, `B.Cu` | `J2` `317` `A00` (L258) and `J2` `327` `A01` (L259) at `(29649.42, 24930.10)` | Same footprint `J2` unnumbered PTH and SMD pad overlap. |
| `watchy` | 266 | `unassigned_pin_ambiguous` (`missing_pin_number`) | `unnumbered_nc_pad_overlap_zero_gap_clearance` | `F.Cu`, `In1.Cu`, `In2.Cu`, `B.Cu` | `J2` `317` `A00` (L254) and `J2` `327` `A01` (L255) at `(32349.44, 18930.62)` | Same footprint `J2` unnumbered PTH and SMD pad overlap. |
| `watchy` | 267 | `unassigned_pin_ambiguous` (`missing_pin_number`) | `unnumbered_nc_pad_overlap_zero_gap_clearance` | `F.Cu`, `In1.Cu`, `In2.Cu`, `B.Cu` | `J2` `317` `A00` (L260) and `J2` `327` `A01` (L261) at `(32349.44, 25930.86)` | Same footprint `J2` unnumbered PTH and SMD pad overlap. |

Machine-readable per-board results are in [results.json](results.json).
