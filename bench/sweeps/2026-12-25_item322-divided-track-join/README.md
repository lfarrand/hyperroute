# Item 322: Collinear track join verification and real route-pair sweep

- **Date:** 2026-12-25
- **Base commit:** `6bd19235`
- **Environment:** WSL2 Ubuntu on Lee's PC (`in use`, no speed claims), KiCad `10.0.9`, GCC 14 `hyperroute` build matching `6bd19235` (`src/` and `include/` identical to `d329463`).

## Summary

- **29 routed boards (8 KiCad 10.0.9 demos and 21 KRT corpus boards):** Every straight `(segment ...)` with an exact integer nanometre interior point (`gcd(|dx|, |dy|) >= 2`) was divided into two touching collinear segments at its exact integer midpoint. All `24,566` straight tracks across the 29 boards were divided (`0` indivisible, `0` zero-length). Without the join, `tools/visual_report.py` falsely reported `1,909` changed nets across 28 boards (`qfn_underpad_coupling` had 0 tracks). With the join, `tools/visual_report.py` reported **0 changed nets** and **0 other board data differences** on all 29 boards, while reporting `track_count_delta == divided_segments` separately on every board.
- **Kill criterion on three primary real route pairs (`default` vs `--route-tidy`):**
  - `watchy`: `43` changed nets without join, `42` with join (**1 net disappears:** `PREVGH`).
  - `kit-dev-coldfire-xilinx_5213`: `197` without join, `197` with join (`0` disappear).
  - `video`: `352` without join, `352` with join (`0` disappear).
  - **Verdict:** Because 1 changed net (`PREVGH` on `watchy`) disappears on the three real route pairs, the kill criterion does not fire and the join stays.
- **Broader honesty check:** Across 18 `default` vs `--route-tidy` pairs (8 demos + 10 KRT boards), 1 changed net out of `1,551` disappeared (`watchy` `PREVGH`). Across 19 other tested pairs (alternate HyperRoute modes, incremental re-routes, and existing `fb_t2q_*` corpus revisions), 0 nets disappeared. Divided-track false changes are rare between HyperRoute runs because the session writer already merges most collinear tracks on unchanged paths.

## 1. Divided-track check on all 29 routed boards

All 8 demos (`2,805/2,835` connections routed, `0` new KiCad 10.0.9 DRC violations) and all 21 KRT boards (`3,924/4,688` connections routed, `0` new KiCad 10.0.9 DRC violations) were routed with `tools/bench.py` at default settings. For each straight track with endpoints `(x1, y1)` and `(x2, y2)` in integer nanometres, `g = gcd(|x2 - x1|, |y2 - y1|)`. Where `g >= 2`, the track was split at the exact integer nanometre point `(x1 + (g // 2) * ((x2 - x1) // g), y1 + (g // 2) * ((y2 - y1) // g))`.

| Suite | Board | Tracks before | Divided | Indivisible | Zero-length | Tracks after | Track delta | Changed nets (no join) | Changed nets (joined) | Other board data |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| demo | `StickHub` | 553 | 553 | 0 | 0 | 1106 | +553 | 45 | 0 | none |
| demo | `complex_hierarchy` | 289 | 289 | 0 | 0 | 578 | +289 | 50 | 0 | none |
| demo | `ecc83-pp` | 36 | 36 | 0 | 0 | 72 | +36 | 9 | 0 | none |
| demo | `interf_u` | 1048 | 1048 | 0 | 0 | 2096 | +1048 | 109 | 0 | none |
| demo | `kit-dev-coldfire-xilinx_5213` | 2550 | 2550 | 0 | 0 | 5100 | +2550 | 209 | 0 | none |
| demo | `multichannel_mixer-unrouted` | 424 | 424 | 0 | 0 | 848 | +424 | 63 | 0 | none |
| demo | `pic_programmer` | 334 | 334 | 0 | 0 | 668 | +334 | 34 | 0 | none |
| demo | `video` | 7218 | 7218 | 0 | 0 | 14436 | +7218 | 365 | 0 | none |
| krt | `cap_chain` | 8 | 8 | 0 | 0 | 16 | +8 | 4 | 0 | none |
| krt | `esp_prog` | 132 | 132 | 0 | 0 | 264 | +132 | 17 | 0 | none |
| krt | `fb_t2q_fresh` | 786 | 786 | 0 | 0 | 1572 | +786 | 40 | 0 | none |
| krt | `fb_t2q_human` | 751 | 751 | 0 | 0 | 1502 | +751 | 40 | 0 | none |
| krt | `fb_t2q_pairs` | 786 | 786 | 0 | 0 | 1572 | +786 | 40 | 0 | none |
| krt | `fb_t2q_pairs2` | 661 | 661 | 0 | 0 | 1322 | +661 | 38 | 0 | none |
| krt | `flat_hierarchy` | 330 | 330 | 0 | 0 | 660 | +330 | 34 | 0 | none |
| krt | `glasgow_revC` | 2271 | 2271 | 0 | 0 | 4542 | +2271 | 187 | 0 | none |
| krt | `haasoscope_pro_max_test` | 984 | 984 | 0 | 0 | 1968 | +984 | 68 | 0 | none |
| krt | `lvds_converter_dualclk` | 158 | 158 | 0 | 0 | 316 | +158 | 14 | 0 | none |
| krt | `orangecrab_ext_pll` | 1402 | 1402 | 0 | 0 | 2804 | +1402 | 67 | 0 | none |
| krt | `qfn_csi_underpad_diff` | 16 | 16 | 0 | 0 | 32 | +16 | 4 | 0 | none |
| krt | `qfn_diffpair_escape` | 1 | 1 | 0 | 0 | 2 | +1 | 1 | 0 | none |
| krt | `qfn_interior_pads` | 3 | 3 | 0 | 0 | 6 | +3 | 2 | 0 | none |
| krt | `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | none |
| krt | `rp2350_fpga_eensy_prePlane` | 668 | 668 | 0 | 0 | 1336 | +668 | 46 | 0 | none |
| krt | `sonde_u` | 156 | 156 | 0 | 0 | 312 | +156 | 26 | 0 | none |
| krt | `splitflap_driver` | 649 | 649 | 0 | 0 | 1298 | +649 | 83 | 0 | none |
| krt | `tigard` | 888 | 888 | 0 | 0 | 1776 | +888 | 85 | 0 | none |
| krt | `ulx3s` | 1969 | 1969 | 0 | 0 | 3938 | +1969 | 182 | 0 | none |
| krt | `watchy` | 495 | 495 | 0 | 0 | 990 | +495 | 47 | 0 | none |
| **Total** | **29 boards** | **24566** | **24566** | **0** | **0** | **49132** | **+24566** | **1909** | **0** | **none** |

## 2. Three primary real route pairs (kill criterion)

Each pair compares HyperRoute's default route against HyperRoute with `--route-tidy` on the same board and project rules:

| Pair | Board | Route A vs Route B | Changed nets (no join) | Changed nets (joined) | Disappeared nets | Tracks A -> B (delta) |
|---|---|---|---:|---:|---|---|
| 1 | `watchy` | default vs `--route-tidy` | 43 | 42 | 1 (`PREVGH`) | 495 -> 512 (+17) |
| 2 | `kit-dev-coldfire-xilinx_5213` | default vs `--route-tidy` | 197 | 197 | 0 | 2550 -> 2535 (-15) |
| 3 | `video` | default vs `--route-tidy` | 352 | 352 | 0 | 7218 -> 7164 (-54) |

### Cause of the disappeared net (`watchy`, `PREVGH`)

On `watchy`, both routes place an identical `0.2 mm` vertical track on `F.Cu` for net `PREVGH` from `(81.400000, 96.720300)` mm to `(81.400000, 98.920300)` mm. Both routes also include an overlapping collinear `0.2 mm` stub on `F.Cu` at `x = 81.400000 mm`:

- Default route: `(81.400000, 96.720300)` to `(81.400000, 97.320300)` mm.
- `--route-tidy` route: `(81.400000, 96.720300)` to `(81.400000, 97.920000)` mm.

Both stubs lie completely inside the `(81.400000, 96.720300)` to `(81.400000, 98.920300)` mm track. All other segments and vias of `PREVGH` match exactly. Joining overlapping collinear tracks collapses both routes to the same integer-nanometre copper and removes the false change on `PREVGH`.

## 3. Additional real route pairs checked

To measure the broader rate across real boards, we also checked 15 additional `default` vs `--route-tidy` pairs and 19 additional mode, incremental, and corpus pairs.

### Remaining `default` vs `--route-tidy` pairs (15 boards)

| Suite | Board | Changed nets (no join) | Changed nets (joined) | Disappeared nets | Tracks A -> B (delta) |
|---|---|---:|---:|---:|---|
| demo | `ecc83-pp` | 9 | 9 | 0 | 36 -> 43 (+7) |
| demo | `complex_hierarchy` | 50 | 50 | 0 | 289 -> 292 (+3) |
| demo | `pic_programmer` | 34 | 34 | 0 | 334 -> 341 (+7) |
| demo | `interf_u` | 109 | 109 | 0 | 1048 -> 1039 (-9) |
| demo | `StickHub` | 39 | 39 | 0 | 553 -> 574 (+21) |
| demo | `multichannel_mixer-unrouted` | 61 | 61 | 0 | 424 -> 468 (+44) |
| krt | `tigard` | 81 | 81 | 0 | 888 -> 915 (+27) |
| krt | `splitflap_driver` | 60 | 60 | 0 | 649 -> 661 (+12) |
| krt | `sonde_u` | 26 | 26 | 0 | 156 -> 159 (+3) |
| krt | `esp_prog` | 17 | 17 | 0 | 132 -> 149 (+17) |
| krt | `flat_hierarchy` | 34 | 34 | 0 | 330 -> 331 (+1) |
| krt | `orangecrab_ext_pll` | 57 | 57 | 0 | 1402 -> 1361 (-41) |
| krt | `rp2350_fpga_eensy_prePlane` | 38 | 38 | 0 | 668 -> 662 (-6) |
| krt | `ulx3s` | 172 | 172 | 0 | 1969 -> 2026 (+57) |
| krt | `glasgow_revC` | 172 | 172 | 0 | 2271 -> 2330 (+59) |

### Additional mode, incremental, and corpus pairs (19 non-identical pairs)

| Board | Pair | Changed nets (no join) | Changed nets (joined) | Disappeared nets |
|---|---|---:|---:|---:|
| `pic_programmer` | default vs `--no-cleanup` | 18 | 18 | 0 |
| `pic_programmer` | default vs `--escape-lanes` | 18 | 18 | 0 |
| `pic_programmer` | default vs `--bus-corridors` | 32 | 32 | 0 |
| `pic_programmer` | default vs `--global-route` | 32 | 32 | 0 |
| `pic_programmer` | default vs `--via-cost 25` | 1 | 1 | 0 |
| `pic_programmer` | routed vs incremental move `R1` (`--no-swig`) | 1 | 1 | 0 |
| `interf_u` | default vs `--no-cleanup` | 79 | 79 | 0 |
| `interf_u` | default vs `--escape-lanes` | 88 | 88 | 0 |
| `interf_u` | default vs `--bus-corridors` | 106 | 106 | 0 |
| `StickHub` | default vs `--no-cleanup` | 34 | 34 | 0 |
| `StickHub` | default vs `--bus-corridors` | 34 | 34 | 0 |
| `kit-dev-coldfire-xilinx_5213` | default vs `--no-cleanup` | 143 | 143 | 0 |
| `kit-dev-coldfire-xilinx_5213` | default vs `--escape-lanes` | 183 | 183 | 0 |
| `kit-dev-coldfire-xilinx_5213` | default vs `--bus-corridors` | 184 | 184 | 0 |
| `kit-dev-coldfire-xilinx_5213` | default vs `--repair-rounds 0` | 68 | 68 | 0 |
| `kit-dev-coldfire-xilinx_5213` | default vs `--no-escape-planner` | 151 | 151 | 0 |
| `kit-dev-coldfire-xilinx_5213` | default vs `--global-route` | 178 | 178 | 0 |
| `kit-dev-coldfire-xilinx_5213` | default vs `--via-cost 25` | 105 | 105 | 0 |
| `fb_t2q` (KRT corpus) | `fb_t2q_fresh` vs `fb_t2q_pairs2` / `fb_t2q_human` | 6 / 59 | 6 / 59 | 0 / 0 |
