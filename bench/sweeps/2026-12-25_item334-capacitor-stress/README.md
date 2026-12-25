# Item 334. Ceramic capacitor flex-stress audit on 29 boards

This record measures `capacitor-stress` findings across all 29 benchmark boards (8 KiCad 10.0.9 demos and 21 public KRT boards) to evaluate the Kill criterion of plan item 334.

**This check reports a mechanical stress risk, not a failure rate.**

## Summary and Kill-criterion decision

The 29 boards contain **570** fitted two-pad SMD chip capacitors (`chip_capacitors_checked`). No board in this set supplies a panel profile, so board outer edges (`Edge.Cuts`) emit `note` findings (`board_edge`) and never fail a board verdict. Screw holes (`screw_hole`) and connectors (`connector`) emit `warning` findings (read-only, never a refusal).

| Configuration | Distance limit | Angle rule | Unique chip capacitors flagged | Share of 570 | Total findings | Board edge (`note`) | Screw hole (`warning`) | Connector (`warning`) |
|---|---:|---|---:|---:|---:|---:|---:|---:|
| Before Kill criterion (`5mm_all`) | 5.0 mm (Knowles) | All angles (`>= 0 deg`) | 274 / 570 | 48.07% | 355 | 112 | 33 | 210 |
| **After Kill criterion (`5mm_perp`, default)** | **5.0 mm (Knowles)** | **Perpendicular only (`>= 45 deg`)** | **173 / 570** | **30.35%** | **209** | **63** | **8** | **138** |
| Murata example, all angles (`10mm_all`) | 10.0 mm (Murata) | All angles (`>= 0 deg`) | 437 / 570 | 76.67% | 700 | 274 | 89 | 337 |
| Murata example, perpendicular (`10mm_perp`) | 10.0 mm (Murata) | Perpendicular only (`>= 45 deg`) | 335 / 570 | 58.77% | 451 | 168 | 40 | 243 |

**Kill-criterion result:** At 5.0 mm with all orientations included (`--cap-stress-angle-deg 0`), 274 of 570 chip capacitors (48.07%) receive a finding. This exceeds the 25% limit of item 334. Per the Kill criterion, the default is restricted to perpendicular parts only (`--cap-stress-angle-deg 45`, `>= 45 deg` from parallel). Users can inspect all angles with `--cap-stress-angle-deg 0`. For a panel profile with `PanelCuttingDisc`, the direction rule is never applied (Murata).

With the perpendicular-only default (`5.0 mm`, `>= 45 deg`), unique flagged capacitors drop from 274 (48.07%) to 173 (30.35%). Edge-only findings drop from 112 (19.65%) to 63 (11.05%), and screw-hole findings drop from 33 (5.79%) to 8 (1.40%). All 5 edge capacitors on each `fb_t2q_*` board drop to 0 because they are already parallel to the board edge. The remaining 173 flagged capacitors are concentrated on small, high-density boards (`StickHub` 37/37, `orangecrab_ext_pll` 43/75, `glasgow_revC` 25/91, `rp2350_fpga_eensy_prePlane` 14/28, `watchy` 14/28) where connectors or board edges lie within 5 mm of most of the board area.

## Per-board table (`5.0 mm`, before vs after Kill criterion)

Columns show total checked two-pad chip capacitors (`Caps`), unique capacitors with at least one finding (`Unique`), share of checked capacitors (`%`), and finding counts by source (`E` = board edge note, `S` = screw hole warning, `C` = connector warning). One capacitor can trigger more than one source category.

| Board | Suite | Caps | All angles unique | All % | All (E / S / C) | Perp (`>= 45 deg`) unique | Perp % | Perp (E / S / C) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | demo | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `interf_u` | demo | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `pic_programmer` | demo | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `StickHub` | demo | 37 | 37 | 100.0% | 22 / 11 / 37 | 37 | 100.0% | 21 / 2 / 35 |
| `multichannel_mixer-unrouted` | demo | 29 | 1 | 3.4% | 1 / 0 / 0 | 1 | 3.4% | 1 / 0 / 0 |
| `complex_hierarchy` | demo | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `kit-dev-coldfire-xilinx_5213` | demo | 49 | 16 | 32.7% | 0 / 1 / 15 | 2 | 4.1% | 0 / 0 / 2 |
| `video` | demo | 69 | 12 | 17.4% | 9 / 0 / 3 | 5 | 7.2% | 2 / 0 / 3 |
| `cap_chain` | krt | 2 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `esp_prog` | krt | 4 | 4 | 100.0% | 4 / 0 / 1 | 3 | 75.0% | 3 / 0 / 1 |
| `fb_t2q_fresh` | krt | 12 | 5 | 41.7% | 5 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `fb_t2q_human` | krt | 12 | 5 | 41.7% | 5 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `fb_t2q_pairs` | krt | 12 | 5 | 41.7% | 5 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `fb_t2q_pairs2` | krt | 12 | 5 | 41.7% | 5 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `flat_hierarchy` | krt | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `glasgow_revC` | krt | 91 | 48 | 52.7% | 9 / 3 / 39 | 25 | 27.5% | 2 / 1 / 22 |
| `haasoscope_pro_max_test` | krt | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `lvds_converter_dualclk` | krt | 4 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `orangecrab_ext_pll` | krt | 75 | 59 | 78.7% | 27 / 12 / 54 | 43 | 57.3% | 15 / 5 / 34 |
| `qfn_csi_underpad_diff` | krt | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `qfn_diffpair_escape` | krt | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `qfn_interior_pads` | krt | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `qfn_underpad_coupling` | krt | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `rp2350_fpga_eensy_prePlane` | krt | 28 | 15 | 53.6% | 15 / 0 / 3 | 14 | 50.0% | 14 / 0 / 0 |
| `sonde_u` | krt | 0 | 0 | 0.0% | 0 / 0 / 0 | 0 | 0.0% | 0 / 0 / 0 |
| `splitflap_driver` | krt | 10 | 6 | 60.0% | 0 / 0 / 6 | 4 | 40.0% | 0 / 0 / 4 |
| `tigard` | krt | 26 | 13 | 50.0% | 1 / 1 / 13 | 11 | 42.3% | 1 / 0 / 11 |
| `ulx3s` | krt | 70 | 25 | 35.7% | 1 / 5 / 22 | 14 | 20.0% | 1 / 0 / 13 |
| `watchy` | krt | 28 | 18 | 64.3% | 3 / 0 / 17 | 14 | 50.0% | 3 / 0 / 13 |
| **All 29 boards** | **both** | **570** | **274** | **48.1%** | **112 / 33 / 210** | **173** | **30.4%** | **63 / 8 / 138** |

## Method and provenance

- Base commit: `6bd19235` plus item 334 implementation.
- Compiler: GCC 13.3.0 (`-O3 -DKR_WERROR=ON -DCMAKE_COMPILE_WARNING_AS_ERROR=ON`, WSL2 Ubuntu, PC in use; functional count record with no speed claim).
- Boards: the 8 KiCad 10.0.9 installed demos in `/usr/share/kicad/demos` and the 21 public boards in `bench/corpus/krt/`.
- Command per board and configuration: `hyperroute --pcb-in BOARD --audit-json OUT.json --cap-stress-mm D --cap-stress-angle-deg A`.
- Raw counts and per-board verdicts are stored in [results.json](results.json).
- Default routing is not modified by this read-only audit.
