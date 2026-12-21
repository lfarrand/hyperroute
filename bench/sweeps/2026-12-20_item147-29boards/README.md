# Item 147: 29-board fabrication-output connectivity check against KiCad 10.0.9 DRC

**Date:** 2026-12-20
**Plan item:** 147
**Environment:** WSL2 Ubuntu 24.04 x86_64, `clang++-18`, KiCad `10.0.9`, slot `in use` (no timing claims).
**Second checker:** `unavailable` (`klayout` and `pcb-rnd` are not installed on WSL `PATH`).
**Routed inputs:** Saved default-settings routed `.kicad_pcb` boards from PR `#278` (`80b3995`), matching `bench/history/pc/0034_2026-12-19_pr-278-default-routing-on-windows_80b3995.json` (8 demos) and `bench/history/krt-boards/0027_2026-12-19_pr-278-default-routing-on-krt-boards_80b3995.json` (21 KRT boards) in exact expansion counts (29 of 29).

## Summary

- **Boards checked:** 29 (8 KiCad 10.0.9 demos and 21 `bench/corpus/krt` boards).
- **Open nets:** 601 of 601 matched between `tools/fab_output_check.py` (`hyperroute --inspect-gerber` + IPC-D-356) and `kicad-cli pcb drc --refill-zones --format json` (0 `fab_only` opens, 0 `kicad_only` opens).
- **Physical short groups:** 7 physical short groups found across 4 baseline KRT boards (`tigard`, `watchy`, `ulx3s`, `rp2350_fpga_eensy_prePlane`). 3 groups match all 6 KiCad `shorting_items` violations (`tigard` `JP1`, `watchy` `AE1`, `ulx3s` `D9`/`D51`/`D52`). The other 4 groups are attributed checker-representation disagreements in the Item 108 ledger below.
- **Unattributed disagreements:** 0. **Uncompared entries:** 0.
- **Unmatched test points:** 0. **Missing plated drills:** 0.
- **Gerber X2/X3 attribute mismatches:** 12 (only the genuine multi-net copper islands on the 4 boards that contain baseline physical copper bridges).

## Bug found and fixed during the 29-board run

- On `orangecrab_ext_pll`, two nets (`Net-(L3-Pad1)` at `U7-D4` and `VSYS` at `U7-E1`) first reported as `fab_only` opens. In each location, a 200 um 45-degree track passed at 212.132 um centerline distance from a 225 um circular BGA pad (radius sum 212.500 um, physical copper overlap 0.368 um). `circle_segments()` in `src/gerber_reader.cpp` used `kArcSagittaUm = 0.5` and rounded up to a multiple of 4 (`n = 36`), placing a 0.428 um chord sagitta at 45 degrees and creating a false 0.060 um gap.
- Tightening `kArcSagittaUm` to `0.2` and rounding `circle_segments()` to a multiple of 8 makes all cardinal and 45-degree points exact vertices on the circle. Re-running all 29 boards resolved both false opens on `orangecrab_ext_pll` (101 of 101 opens matched) with no regression on any other board.
- Normalizing IPC-D-356 space-to-`?` substitution and case-insensitive `{slash}` escapes in `_normalize_net_label()` removed all false Gerber `%TO.N` vs IPC-D-356 label mismatches on `fb_t2q_*`, `rp2350_fpga_eensy_prePlane`, and `video`.

## Per-board results

| Suite | Board | Copper layers | Islands | Plated holes | IPC pads | Open nets (matched / KiCad / fab) | Shorts (matched / KiCad / fab) | Disagreements (attributed / unattributed) | Unmatched TP | Missing drills | X2 mismatches | Second checker |
| --- | --- | ---: | ---: | ---: | ---: | --- | --- | --- | ---: | ---: | ---: | --- |
| demos | `ecc83-pp` | 2 | 46 | 33 | 33 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| demos | `interf_u` | 2 | 608 | 403 | 379 | 2 / 2 / 2 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| demos | `pic_programmer` | 2 | 506 | 242 | 240 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| demos | `StickHub` | 2 | 101 | 50 | 273 | 3 / 3 / 3 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| demos | `multichannel_mixer-unrouted` | 2 | 340 | 173 | 327 | 20 / 20 / 20 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| demos | `complex_hierarchy` | 2 | 261 | 166 | 165 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| demos | `kit-dev-coldfire-xilinx_5213` | 4 | 2223 | 632 | 821 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| demos | `video` | 4 | 6201 | 1839 | 2118 | 22 / 22 / 22 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `cap_chain` | 2 | 8 | 4 | 8 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `esp_prog` | 2 | 61 | 31 | 75 | 1 / 1 / 1 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `fb_t2q_fresh` | 2 | 488 | 124 | 479 | 19 / 19 / 19 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `fb_t2q_human` | 2 | 476 | 115 | 479 | 19 / 19 / 19 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `fb_t2q_pairs` | 2 | 488 | 124 | 479 | 19 / 19 / 19 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `fb_t2q_pairs2` | 2 | 464 | 103 | 479 | 21 / 21 / 21 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `flat_hierarchy` | 2 | 506 | 243 | 241 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `glasgow_revC` | 4 | 1475 | 428 | 1137 | 42 / 42 / 42 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `haasoscope_pro_max_test` | 10 | 2289 | 173 | 1070 | 162 / 162 / 162 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `lvds_converter_dualclk` | 2 | 55 | 33 | 76 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `orangecrab_ext_pll` | 6 | 1273 | 182 | 922 | 101 / 101 / 101 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `qfn_csi_underpad_diff` | 4 | 70 | 7 | 53 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `qfn_diffpair_escape` | 2 | 32 | 0 | 33 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `qfn_interior_pads` | 2 | 34 | 0 | 37 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `qfn_underpad_coupling` | 2 | 33 | 0 | 33 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `rp2350_fpga_eensy_prePlane` | 6 | 756 | 157 | 376 | 32 / 32 / 32 | 0 / 0 / 1 | 1 / 0 | 0 | 0 | 6 | `unavailable` |
| krt | `sonde_u` | 2 | 180 | 77 | 108 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `splitflap_driver` | 2 | 265 | 171 | 295 | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 | 0 | 0 | 0 | `unavailable` |
| krt | `tigard` | 4 | 620 | 173 | 428 | 0 / 0 / 0 | 1 / 1 / 1 | 0 / 0 | 0 | 0 | 1 | `unavailable` |
| krt | `ulx3s` | 4 | 1571 | 371 | 1171 | 124 / 124 / 124 | 1 / 4 / 4 | 3 / 0 | 0 | 0 | 4 | `unavailable` |
| krt | `watchy` | 4 | 336 | 77 | 288 | 14 / 14 / 14 | 1 / 1 / 1 | 0 / 0 | 0 | 0 | 1 | `unavailable` |

## Item 108 disagreement ledger (4 rows, 0 unattributed)

| Board | Kind | Reason | Classification | Nets | Explanation |
| --- | --- | --- | --- | --- | --- |
| `rp2350_fpga_eensy_prePlane` | `short` | `fab_only` | `same_footprint_duplicate_pad_unconnected_net` | `unconnected-(U8-VBAT-Pad15)`, `unconnected-(U8-VBAT-Pad15)_1` | Overlapping pads with the same pad number on one footprint carry distinct KiCad auto-generated unconnected net names in IPC-D-356 and Gerber X2, while KiCad DRC exempts same-footprint same-pad-number overlap from shorting_items. |
| `ulx3s` | `short` | `fab_only` | `footprint_copper_bridge_zero_gap_clearance` | `+3V3`, `/POWER/P3V3` | A padless <no net> footprint copper bridge touches both nets at 0.0000 mm; KiCad DRC records clearance (actual 0.0000 mm) rather than shorting_items, while physical Gerber island reconstruction merges the zero-gap copper. |
| `ulx3s` | `short` | `fab_only` | `footprint_copper_bridge_zero_gap_clearance` | `+2V5`, `/POWER/P2V5` | A padless <no net> footprint copper bridge touches both nets at 0.0000 mm; KiCad DRC records clearance (actual 0.0000 mm) rather than shorting_items, while physical Gerber island reconstruction merges the zero-gap copper. |
| `ulx3s` | `short` | `fab_only` | `footprint_copper_bridge_zero_gap_clearance` | `+1V1`, `/POWER/P1V1` | A padless <no net> footprint copper bridge touches both nets at 0.0000 mm; KiCad DRC records clearance (actual 0.0000 mm) rather than shorting_items, while physical Gerber island reconstruction merges the zero-gap copper. |

## Reproduction

For each routed board `BOARD.routed.kicad_pcb`, run:

```bash
kicad-cli pcb drc --refill-zones --format json --output drc.json BOARD.routed.kicad_pcb
python3 tools/fab_output_check.py --pcb BOARD.routed.kicad_pcb --hyperroute build/hyperroute --drc-json drc.json --json fab.json
```

Full machine-readable per-board counts, `.ses` SHA-256 digests, and Item 108 comparison objects are in `results.json`.
