# Gerber narrow bridge and narrow branch audit on the 29 boards (item 392)

**Date:** 25 December 2026
**Plan item:** 392
**Base commit:** `6bd19235`
**Environment:** Ubuntu 24.04 WSL2 x86_64, `g++-13` (`13.3.0`), KiCad `10.0.9`, slot `in use` (no speed claims).
**Profile:** Reference profile `2026-standard-multilayer` (`min_track_width_um = 90.0`), matching the default of `tools/fab_output_check.py`.

## Method

For each of the 8 KiCad `10.0.9` demo boards and the 21 boards in `bench/corpus/krt`, `kicad-cli 10.0.9` plotted Gerber layers, Excellon drills and IPC-D-356 netlists from the saved board file. `tools/fab_output_check.py --second-checker none` checked the same plotted files with the baseline binary (`6bd19235`, "Before") and the updated binary (item 392, "After"). The machine-readable data is in [results.json](results.json).

## Summary

- **Verdict changes:** `1` board changes from `fail` to `pass` (`video`: `28` false slivers and `2` false eroded opens removed).
- **Clean routed boards accepted:** All `7` boards with zero baseline opens, shorts, ambiguities or narrow copper pass `tools/fab_output_check.py` (`ecc83-pp`, `interf_u`, `pic_programmer`, `complex_hierarchy`, `kit-dev-coldfire-xilinx_5213`, `video`, `qfn_underpad_coupling`).
- **False sliver findings removed:** `28` on `video` and `4,115` on `rp2350_fpga_eensy_prePlane` (from `4,188` to `73`).
- **False eroded opens removed:** `2` on `video` (`+5V`, `GND`), `1` on `orangecrab_ext_pll` (`NET-(R8-PAD1)`), and `23` on `rp2350_fpga_eensy_prePlane`.
- **Unchanged boards:** `25` boards keep the exact same sliver counts, eroded open counts and verdicts.

## Per-board comparison

Each "Before" and "After" cell shows `verdict (slivers / eroded_opens)`.

| Suite | Board | Layers | Islands | Opens | Shorts | Ambiguities | Before (`6bd19235`) | After (item 392) |
|---|---|---:|---:|---:|---:|---:|---|---|
| demos | `ecc83-pp` | 2 | 46 | 0 | 0 | 0 | pass (0 / 0) | pass (0 / 0) |
| demos | `interf_u` | 2 | 595 | 0 | 0 | 0 | pass (0 / 0) | pass (0 / 0) |
| demos | `pic_programmer` | 2 | 507 | 0 | 0 | 0 | pass (0 / 0) | pass (0 / 0) |
| demos | `StickHub` | 2 | 93 | 1 | 0 | 0 | fail (0 / 1) | fail (0 / 1) |
| demos | `multichannel_mixer-unrouted` | 2 | 411 | 61 | 0 | 0 | fail (0 / 61) | fail (0 / 61) |
| demos | `complex_hierarchy` | 2 | 260 | 0 | 0 | 0 | pass (0 / 0) | pass (0 / 0) |
| demos | `kit-dev-coldfire-xilinx_5213` | 4 | 1838 | 0 | 0 | 0 | pass (0 / 0) | pass (0 / 0) |
| demos | `video` | 4 | 5800 | 0 | 0 | 0 | fail (28 / 2) | **pass (0 / 0)** |
| krt | `cap_chain` | 2 | 12 | 4 | 0 | 0 | fail (0 / 4) | fail (0 / 4) |
| krt | `esp_prog` | 2 | 92 | 17 | 0 | 0 | fail (0 / 17) | fail (0 / 17) |
| krt | `fb_t2q_fresh` | 2 | 488 | 59 | 0 | 0 | fail (0 / 59) | fail (0 / 59) |
| krt | `fb_t2q_human` | 2 | 503 | 2 | 0 | 0 | fail (1 / 3) | fail (1 / 3) |
| krt | `fb_t2q_pairs` | 2 | 488 | 59 | 0 | 0 | fail (0 / 59) | fail (0 / 59) |
| krt | `fb_t2q_pairs2` | 2 | 490 | 59 | 0 | 0 | fail (0 / 59) | fail (0 / 59) |
| krt | `flat_hierarchy` | 2 | 591 | 33 | 0 | 0 | fail (0 / 33) | fail (0 / 33) |
| krt | `glasgow_revC` | 4 | 1394 | 226 | 0 | 0 | fail (0 / 226) | fail (0 / 226) |
| krt | `haasoscope_pro_max_test` | 10 | 1110 | 228 | 0 | 0 | fail (0 / 228) | fail (0 / 228) |
| krt | `lvds_converter_dualclk` | 2 | 92 | 14 | 0 | 0 | fail (0 / 14) | fail (0 / 14) |
| krt | `orangecrab_ext_pll` | 6 | 1740 | 151 | 19 | 0 | fail (0 / 152) | **fail (0 / 151)** |
| krt | `qfn_csi_underpad_diff` | 4 | 65 | 4 | 0 | 0 | fail (0 / 4) | fail (0 / 4) |
| krt | `qfn_diffpair_escape` | 2 | 34 | 1 | 0 | 0 | fail (0 / 1) | fail (0 / 1) |
| krt | `qfn_interior_pads` | 2 | 38 | 2 | 0 | 0 | fail (0 / 2) | fail (0 / 2) |
| krt | `qfn_underpad_coupling` | 2 | 34 | 0 | 0 | 0 | pass (0 / 0) | pass (0 / 0) |
| krt | `rp2350_fpga_eensy_prePlane` | 6 | 790 | 2 | 1 | 0 | fail (4188 / 74) | **fail (73 / 51)** |
| krt | `sonde_u` | 2 | 225 | 26 | 0 | 0 | fail (0 / 26) | fail (0 / 26) |
| krt | `splitflap_driver` | 2 | 370 | 83 | 0 | 0 | fail (0 / 83) | fail (0 / 83) |
| krt | `tigard` | 4 | 580 | 85 | 1 | 0 | fail (0 / 85) | fail (0 / 85) |
| krt | `ulx3s` | 4 | 1478 | 287 | 6 | 0 | fail (0 / 287) | fail (0 / 287) |
| krt | `watchy` | 4 | 295 | 53 | 1 | 4 | fail (0 / 53) | fail (0 / 53) |

## Explanation of every difference

### 1. `video` (`fail -> pass`, slivers `28 -> 0`, eroded opens `2 -> 0`)

`video.kicad_pcb` has `7,932` tracks (`7,855` at `200.0 um` and `77` at `230.0 um`), zone `min_thickness = 250.0 um`, and `thermal_bridge_width = 300.0 um`. No copper on `video` is narrower than `200.0 um`.

In the baseline binary, the two full-board inner planes `In1.Cu` (`GND`, island `1352`, `310 mm x 98 mm`, `1,334` holes) and `In2.Cu` (`+5V`, island `2887`, `310 mm x 98 mm`, `1,091` holes) hit the `150,000`-leaf budget while cells were still coarser than the thermal relief spokes and narrow plane webs. Dropping cells whose centers fell below `45.0 um` severed valid `300.0 um` spokes and `>= 250.0 um` bridges, producing `28` false `fragile_sliver_connection` findings (`14` on `In1.Cu`, `14` on `In2.Cu`) and `2` false `eroded_opens` (`+5V` and `GND`).

With exact per-cell maximum signed-distance evaluation (`max_dist_in_square`) and shared-edge reachability (`segment_reaches_radius`), both inner planes remain single connected eroded components. All `28` false slivers and both false eroded opens disappear, and `tools/fab_output_check.py` accepts `video` (`pass`).

### 2. `orangecrab_ext_pll` (slivers `0 -> 0`, eroded opens `152 -> 151`)

All `742` routed tracks on `orangecrab_ext_pll` are `100.0 um` wide (`10.0 um` above the `90.0 um` limit).

In the baseline binary, `NET-(R8-PAD1)` (`100.0 um` track with a 45-degree bend from `(144.6125, 105.1500)` through `(145.1000, 105.1500)` to `(145.4536, 105.5036)`) split across the 45-degree leg under coarse `9.0 um` cell-center erosion into two eroded groups (`197` at `U5-9` and `244` at `R8-1`). The baseline bottleneck check suppressed the sliver finding, but `eroded_groups` stayed split and produced a false `eroded_open`.

With exact erosion, `NET-(R8-PAD1)` stays one eroded group. The remaining `151` eroded opens match the `151` baseline unrouted opens.

### 3. `rp2350_fpga_eensy_prePlane` (slivers `4,188 -> 73`, eroded opens `74 -> 51`)

`rp2350_fpga_eensy_prePlane` has `904` tracks: `99` at `76.2 um` (`3.0 mil`), `59` at `88.9 um` (`3.5 mil`), `728` at `90.0 um`, `5` at `99.6 um`, and `13` at `100.0 um`.

- **Removed false slivers (`4,115` removed):** In the baseline binary, coarse `9.0 um` cell-center erosion shattered the `728` legal `90.0 um` tracks (and bent/diagonal `88.9 um` tracks) into thousands of disconnected single-cell islands along diagonals, producing `4,188` findings (`w = 0.00` to `89.98 um`).
- **Remaining real slivers (`73` findings):** Exact erosion and tangent-circle measurement report `28` bridges at `76.20 um`, `44` bridges at `88.90 um`, and `1` genuine physical track-to-pad overlap pinch at `89.50 um` on `Net-(U5-OVLO)` (`F.Cu` island `216`, Gerber `(4401.4, 6300.0)`), where a `90.0 um` track stops `5.0 um` short of the left edge of `R13-1`, leaving a chord height of `2 * sqrt(45^2 - 5^2) = 89.44 um < 90.0 um`.
- **Removed false eroded opens (`23` nets):** `20` of the `23` nets use only `90.0`, `99.6`, or `100.0 um` tracks. The other `3` nets (`/PIO23`, `/RP2354A/PROGRAM`, `/T8F49I2X/PIN.18`) have short `88.9` or `76.2 um` segments completely buried inside overlapping pads, vias, or adjacent `90.0 um` copper, while all exposed copper bridging their terminals is `>= 90.0 um`.
- **Remaining real eroded opens (`51` nets):** `2` baseline unrouted opens, `26` nets routed with `76.2 um` tracks, and `23` nets routed with `88.9 um` tracks.

### 4. `fb_t2q_human` (slivers `1 -> 1`, eroded opens `3 -> 3`)

The verdict and counts do not change. The single genuine sliver on `F.Cu` island `401` (two grazing pads forming a `45.2 um` copper neck) refines its measured width from `45.65 um` at `(142589.8, -66298.1)` to `45.21 um` at `(142586.9, -66301.0)` under exact tangent-circle measurement.
