# Step C1: Demo cause ledger refresh, 2026-12-13

Refreshes the item 38 cause ledger on the 8 KiCad demos for `main` at `25380761`
(after PR #113 and PR #112, matching [PC record 0015](../../history/pc/0015_2026-12-13_pr-112-item-40-check-agreement-on-windows_1e6664f.json)),
serving Step C1 of [docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md) (plan items 38 and 41)
and feeding Steps C2, C3, C4 and C8.

Saved artifacts in this folder:

- [gaps.json](gaps.json): verbatim `tools/gap_report.py` output across all 8 demos.
- [bench_demos.json](bench_demos.json): condensed `tools/bench.py` output for all 8 demos
  (scores, copper, DRC summary, off-board agreement, phase expansions without per-stretch
  `via_attempts` or zero-valued counters, notes, `unrouted_details`, and SHA-256 hashes of
  each `.ses` and DSN body).

## Provenance

- **Commit:** `2538076137e86296bb187fab0cb4c12d9ab5e194` (`main`, 2026-12-13).
- **Compiler & build:** `AMD clang version 24.0.0git (https://github.com/ROCm/llvm-project.git 522f87a2aede45bb5060a6a1972ac45945c07138)`,
  target `x86_64-pc-windows-msvc`, Ninja, `Release` (`-O3 -DNDEBUG -std=c++20 -ffp-contract=off`),
  built outside the clone in `D:/hr-work/c1-build/hyperroute.exe`
  (SHA-256 `2ca576def878d0fe37f75ae37867f89f8a104e7c3ee9aa421ebd238ca6e12e93`).
- **KiCad:** `10.0.8` (`C:/Program Files/KiCad/10.0/bin/python.exe` and `kicad-cli.exe`).
- **Machine:** Lee's PC — Windows 11 Pro (`10.0.26300`), AMD Ryzen 9 9950X3D2 (16 cores, 32 threads),
  128 GB RAM installed (`125.6 GiB` / 126 GB usable reported by Windows).
- **Commands run** (wrapped via `tools/hidden.py`, scratch outputs in `D:/hr-work/c1-out`):

```text
python tools/hidden.py "C:/Program Files/KiCad/10.0/bin/python.exe" tools/bench.py --router D:/hr-work/c1-build/hyperroute.exe --demos --explain-unrouted --out D:/hr-work/c1-out --json D:/hr-work/c1-out/bench_demos.json -- --threads 4
python tools/hidden.py "C:/Program Files/KiCad/10.0/bin/python.exe" tools/gap_report.py D:/hr-work/c1-out --json bench/sweeps/2026-12-13_c1-demo-cause-ledger/gaps.json
```

- **Timing note (NOT speed evidence):** Wall-clock times from this run (559.8 s across 8 demos;
  `video` 488.38 s) are **not** speed evidence. The run used `--threads 4` and `--explain-unrouted`
  (which adds 66.15 M post-route explanation expansions during `export`, 63.66 M on `video`), was not
  interleaved, and ran under concurrent PC load.
- **Diagnostic timing inside the router:** On `main` at `25380761`, `--explain-unrouted` runs inside
  `export_result()` before `smoothing` (`pull_tight`). Moving it after `pull_tight` is part of Step C2.

## Agreement with `pc/0015`

Every board matches [PC record 0015](../../history/pc/0015_2026-12-13_pr-112-item-40-check-agreement-on-windows_1e6664f.json)
(built with MSVC 19.52, 32 threads, `--large-pages`) identically on routed counts, off-board counts,
KiCad DRC violations (zero new violations on all 8 demos), vias, track counts, track lengths, and
**exact expansion counts in every routing phase** (every phase other than `export`, where
`--explain-unrouted` adds post-route explanation searches):

| board | routed (KiCad) | off-board | new DRC | vias | track (mm) | routing expansions (= `pc/0015`) | `export` explain expansions | `.ses` SHA-256 (16 hex) |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| ecc83-pp | 20/20 | 0 | 0 | 0 | 206.0 | 51,955 | +0 | `5ac6e1e20abe4863` |
| interf_u | 197/200 | 0 | 0 | 88 | 4,613.5 | 28,295,293 | +1,449,925 | `9c43844c79abccca` |
| pic_programmer | 125/125 | 0 | 0 | 5 | 1,791.0 | 6,497,388 | +0 | `f117a09b90b0a7df` |
| StickHub | 224/226 | 0 | 0 | 51 | 500.4 | 3,252,462 | +5,896 | `82e895f211c898a1` |
| multichannel_mixer-unrouted | 160/160 | 40 | 0 | 41 | 1,702.6 | 3,183,005 | +0 | `05b07cc65689a5f1` |
| complex_hierarchy | 112/112 | 0 | 0 | 0 | 1,189.2 | 1,022,729 | +0 | `58270f4e4f651093` |
| kit-dev-coldfire-xilinx_5213 | 530/534 | 0 | 0 | 287 | 7,772.5 | 116,027,594 | +1,030,236 | `9a5311637b8df5ae` |
| video | 1424/1458 | 0 | 0 | 935 | 32,132.7 | 1,162,163,375 | +63,661,351 | `d8667a539a740314` |
| **Total** | **2,792/2,835** | **40** | **0** | **1,407** | **49,907.9** | **1,320,493,801** | **+66,147,408** | — |

On all 8 demos: `off_board.router_agrees == true`, `open_not_reported == []`, `pins_not_found == []`,
`nets_dropped_by_verifier == 0`.

## Headline exit answers

1. **Is the `reverse-only` class confirmed empty across all 8 demos? (Feeds Step C2 / item 40)**
   - **Yes — `0` across all 8 demos** (down from `35` in `pc/0007`: 6 on `kit-dev-coldfire-xilinx_5213`
     and 29 on `video`). Every remaining `blocked by other nets` connection with a non-empty blocker
     list has `conflict_cells > 0` in the forward check; zero connections have `conflict_cells == 0`
     with `reverse_cells > 0`.
2. **Exact count and details of `no-blocker` (clear path, no blocker) connections across all 8 demos (Feeds Step C3 / item 39):**
   - **8 connections total** (`kit-dev-coldfire-xilinx_5213`: **1**; `video`: **7**; all other 6 demos: **0**).
     Down from `11` in `pc/0007` (`coldfire` 1, `video` 10).
   - **Why `video` still has 7 `no-blocker` connections:** On `video`, negotiation spent `913,937,936`
     total expansions (`885,993,070` fine + `27,944,866` coarse across 38 passes), setting the shared
     extra work budget (`max(65M, 10% of negotiation fine + heuristic expansions)`, see
     `src/router_internal.hpp`) to roughly `88.6M`–`91.4M`. `second chance` spent `110,362,431`
     total expansions (`82,037,869` fine + `28,324,562` coarse, where heuristic backward-pass
     expansions count against `extra_budget_`) and exhausted the shared budget — the router notes
     `"rip-up repair stopped at its work budget"`. As a result, **`repair` ran 0 searches / 0
     expansions** and **`cleanup second chance` ran 0 searches / 0 expansions** even after `cleanup`
     (129 nets rerouted, 114 vias removed), `via pair removal` (13 stretches, 26 vias removed), and
     `layer-change reroute` (23 nets, 68 vias removed) opened room on the board. Six of the 7 pads
     sit on 0.65 mm PQFP-160 packages (`U24` 4, `U11` 1, `U10` 1), and one (`U4-6`) sits on a
     1.27 mm SOIC-20W.
   - **Why `kit-dev-coldfire-xilinx_5213` still has 1 `no-blocker` connection:** On `coldfire`, the
     shared `65M` floor budget was **not** exhausted (`second chance` 1.67M + `repair` 3.91M +
     `cleanup second chance` 1.43M = 7.02M total expansions). `+3.3V` pad `C115-1` (0805 decoupling
     capacitor) has a 1.869 mm, 0-via clear path (`max_history = 2`). Note that `via pair removal`
     (3 stretches, 6 vias removed) and `layer-change reroute` (4 nets, 17 vias removed) run *after*
     `cleanup second chance` and *before* `export` (`--explain-unrouted`); Step C3 should check
     whether `C115-1` became clear during post-`cleanup` via reduction or was missed by
     `cleanup second chance`. (In `pc/0007`, `coldfire`'s single `no-blocker` was the opposite pad
     `C115-2` on `GND`.)

### All 8 `no-blocker` connections

| # | board | net | pad | package (pitch / gap) | fine-pitch? | DRC endpoints | clear path | max hist | at (mm, KiCad y-down) | stage lost |
|---:|---|---|---|---|---|---|---|---:|---|---|
| 1 | kit-dev-coldfire-xilinx_5213 | `+3.3V` | `C115-1` | SMD `C_0805_2012Metric` (1900 / 900 um) | no | Pad 1 [+3.3V] of C115 on Top_layer <-> Pad 57 [+3.3V] of U102 on Top_layer | 1.869 mm, 0 vias | 2 | 132.903, 112.268 | no room left by other nets' routing |
| 2 | video | `/DQ6` | `U10-99` | SMD `PQFP-160_28x28mm_P0.65mm` (650 / 250 um) | yes | Track [/DQ6] on B.Cu, length 6.7128 mm <-> Pad 99 [/DQ6] of U10 on top_copper | 40.528 mm, 4 vias | 1 | 334.432, 91.452 | no room left by other nets' routing |
| 3 | video | `/DQ12` | `U4-6` | SMD `SOIC-20W_7.5x12.8mm_P1.27mm` (1270 / 670 um) | no | Track [/DQ12] on In1.Cu, length 1.9243 mm <-> Pad 6 [/DQ12] of U4 on B.Cu | 45.308 mm, 3 vias | 1 | 164.133, 90.932 | no room left by other nets' routing |
| 4 | video | `/DQ10` | `U24-34` | SMD `PQFP-160_28x28mm_P0.65mm` (650 / 250 um) | yes | Pad 95 [/DQ10] of U23 on top_copper <-> Pad 34 [/DQ10] of U24 on top_copper | 96.537 mm, 5 vias | 1 | 150.380, 103.290 | no room left by other nets' routing |
| 5 | video | `/DQ10` | `U11-83` | SMD `PQFP-160_28x28mm_P0.65mm` (650 / 250 um) | yes | Pad 83 [/DQ10] of U11 on top_copper <-> Pad 34 [/DQ10] of U24 on top_copper | 84.509 mm, 5 vias | 1 | 152.980, 114.315 | no room left by other nets' routing |
| 6 | video | `/graphic/IA7` | `U24-78` | SMD `PQFP-160_28x28mm_P0.65mm` (650 / 250 um) | yes | Pad 78 [/graphic/IA7] of U24 on top_copper <-> Pad 14 [/graphic/IA7] of U2 on top_copper | 30.951 mm, 4 vias | 5 | 156.730, 76.790 | no room left by other nets' routing |
| 7 | video | `/CLKCDA` | `U24-76` | SMD `PQFP-160_28x28mm_P0.65mm` (650 / 250 um) | yes | Pad 79 [/CLKCDA] of U22 on top_copper <-> Pad 76 [/CLKCDA] of U24 on top_copper | 191.482 mm, 4 vias | 5 | 156.730, 78.090 | no room left by other nets' routing |
| 8 | video | `/TVI1` | `U24-107` | SMD `PQFP-160_28x28mm_P0.65mm` (650 / 250 um) | yes | Pad 107 [/TVI1] of U24 on top_copper <-> PTH pad 11 [/TVI1] of U9 | 213.263 mm, 5 vias | 6 | 137.380, 73.040 | no room left by other nets' routing |

## Per-board cause summary (all 8 demos)

| board | routed / total | off-board excluded | new DRC | on-board open | `no-terminal` | `boxed-in` | `limit` | `no-blocker` | `reverse-only` | `fine-pitch` | `congestion` | `reader` | `off-board` (DRC) | `indeterminate` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20 / 20 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| interf_u | 197 / 200 | 0 | 0 | 3 | 0 | 0 | 0 | 0 | 0 | 0 | 3 | 0 | 0 | 0 |
| pic_programmer | 125 / 125 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| StickHub | 224 / 226 | 0 | 0 | 2 | 0 | 0 | 0 | 0 | 0 | 1 | 1 | 0 | 0 | 0 |
| multichannel_mixer-unrouted | 160 / 160 | 40 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 40 | 0 |
| complex_hierarchy | 112 / 112 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| kit-dev-coldfire-xilinx_5213 | 530 / 534 | 0 | 0 | 4 | 0 | 0 | 0 | 1 | 0 | 2 | 1 | 0 | 0 | 0 |
| video | 1,424 / 1,458 | 0 | 0 | 34 | 0 | 0 | 0 | 7 | 0 | 26 | 1 | 0 | 0 | 0 |
| **Total** | **2,792 / 2,835** | **40** | **0** | **43** | **0** | **0** | **0** | **8** | **0** | **29** | **6** | **0** | **40** | **0** |

Check sums:

- On-board open: `0 + 0 + 0 + 8 + 0 + 29 + 6 + 0 + 0 = 43`.
- Total KiCad DRC unconnected items: `43` on-board + `40` off-board (`multichannel_mixer-unrouted`,
  touching its 44 wholly off-board pads) = `83`.
- **Reconciliation quality:** `0` `indeterminate`, `0` `ambiguous`, `0` `unmatched_explanations`,
  `0` `router_only_explanations`, `0` `net_count_differences`, `0` `changed_ratsnest`, `0`
  `additional_on_board_connections` across all 8 demos. Every single one of the 43 on-board KiCad
  DRC edges matched uniquely 1-to-1 by endpoint (`match == "endpoint"`).

Congestion breakdown by blocking-net count (`gap_congestion`):

- `interf_u` (3): 1 with 2 blocking nets, 2 with 4 blocking nets.
- `StickHub` (1): 1 with 1 blocking net.
- `kit-dev-coldfire-xilinx_5213` (1): 1 with 8 blocking nets.
- `video` (1): 1 with 9 blocking nets.

## Before vs after `#113` + `#112` (`pc/0007` vs `pc/0015` / C1)

[PC record 0007](../../history/pc/0007_2026-11-23_item-38-explained-demo-gaps_9557422.json)
(documented in the [2026-11-23 item 38 ledger](../2026-11-23_item38-gap-report/README.md)) was the
previous explained demo baseline at `9557422` (`2,703 / 2,835`, 132 on-board open). PR #113 alone
([PC record 0014](../../history/pc/0014_2026-12-13_pr-113-item-16-bounded-via-reduction-on-windows_5cb6797.json))
moved routed connections to `2,704 / 2,835` (131 open), and PR #112
([PC record 0015](../../history/pc/0015_2026-12-13_pr-112-item-40-check-agreement-on-windows_1e6664f.json))
closed 88 more to `2,792 / 2,835` (43 open).

### Totals by cause class across all 8 demos

| cause | `pc/0007` (`9557422`) | C1 / `pc/0015` (`25380761`) | delta |
|---|---:|---:|---:|
| `fine-pitch` | 82 | 29 | -53 |
| `reverse-only` | 35 | 0 | -35 |
| `no-blocker` | 11 | 8 | -3 |
| `congestion` | 4 | 6 | +2 |
| `no-terminal` / `boxed-in` / `limit` / `reader` / `indeterminate` | 0 | 0 | 0 |
| **On-board open total** | **132** | **43** | **-89** |
| `off-board` (excluded by KiCad) | 40 | 40 | 0 |
| **All KiCad open edges** | **172** | **83** | **-89** |

### Per-board churn from `pc/0007` to `pc/0015`

| board | `pc/0007` open | C1 open | closed | persisted | newly open | notes |
|---|---:|---:|---:|---:|---:|---|
| interf_u | 2 | 3 | 2 | 0 | 3 | Old `/MA10` (`U9-C9`) and `/DONE` (`U9-L11`) closed; `/PC-A3` (`BUS1-59`, `U9-K2`) and `/MA15` (`U9-F1`) opened. |
| StickHub | 2 | 2 | 0 | 2 | 0 | Exact same two `+1V8` pads (`U1-28` fine-pitch, `C13-1` congestion) persisted, both still blocked solely by `+3.3V`. |
| kit-dev-coldfire-xilinx_5213 | 17 | 4 | 17 | 0 | 4 | All 17 old opens (10 fine-pitch, 6 reverse-only, 1 no-blocker `C115-2`) closed; 4 new opens appeared around `U102` / `C115` / `C116`. |
| video | 111 | 34 | 94 | 17 | 17 | 94 closed; 17 persisted (9 changed cause: 7 former `reverse-only` became `fine-pitch` [4], `no-blocker` [2], `congestion` [1], and 2 former `fine-pitch` on `/DQ10` became `no-blocker`); 17 newly open. |

*(The 4 complete demos — `ecc83-pp`, `pic_programmer`, `complex_hierarchy`, and on-board `multichannel_mixer-unrouted` — stayed at 0 on-board open.)*

## Complete connection-by-connection ledger (all 43 open demo connections)

In the tables below:

- `pad (package, gap)` gives the router-explained pad, its footprint type and name, and its
  nearest-neighbour pad copper gap computed by `tools/gap_report.py`'s `fine_pitch()` metric against
  the board's default `track + 2 * clearance` space (`track_space()`).
- `fwd` / `rev` are `conflict_cells` and `reverse_cells` from `--explain-unrouted`.
- `blockers` lists each blocking net with `(forward cells / reverse cells)` using KiCad plain net names.
- `at (mm, KiCad y-down)` is `(x_mm, -y_mm)`, matching KiCad's board coordinate system and `tools/bench.py`.

### `interf_u` — 3 open (`197 / 200`, default `track + 2 * clearance = 908 um`)

| # | net | pad (package, gap) | DRC endpoints | cause | how | fwd | rev | blockers (`net` fwd/rev) | at (mm, KiCad y-down) | stage lost |
|---:|---|---|---|---|---|---:|---:|---|---|---|
| 1 | `/PC-A3` | `BUS1-59` (PTH `BUS_PC`, 762 um) | Pad 59 [/PC-A3] of BUS1 on top_copper <-> PTH pad 5 [/PC-A3] of U3 | `congestion` | inferred | 33 | 30 | `/PC-A4` (10/9), `/PC-A5` (10/9), `/PC-A6` (7/6), `/PC-A7` (6/6) | 103.188, 133.985 | no room left by other nets' routing |
| 2 | `/PC-A3` | `U9-K2` (PTH `PGA120`, 1140 um) | PTH pad 5 [/PC-A3] of U3 <-> PTH pad K2 [/PC-A3] of U9 | `congestion` | inferred | 18 | 18 | `/PC-A10` (9/9), `VCC` (9/9) | 148.749, 88.741 | no room left by other nets' routing |
| 3 | `/MA15` | `U9-F1` (PTH `PGA120`, 1140 um) | PTH pad 31 [/MA15] of U5 <-> PTH pad F1 [/MA15] of U9 | `congestion` | inferred | 41 | 42 | `/MA13` (16/15), `/MA3` (9/10), `/MD1` (9/10), `/MD2` (7/7) | 134.938, 77.153 | no room left by other nets' routing |

### `StickHub` — 2 open (`224 / 226`, default `track + 2 * clearance = 450 um`)

| # | net | pad (package, gap) | DRC endpoints | cause | how | fwd | rev | blockers (`net` fwd/rev) | at (mm, KiCad y-down) | stage lost |
|---:|---|---|---|---|---|---:|---:|---|---|---|
| 1 | `+1V8` | `C13-1` (SMD `1005_C`, 500 um) | Pad 28 [+1V8] of U1 on B.Cu <-> Pad 1 [+1V8] of C13 on B.Cu | `congestion` | inferred | 7 | 7 | `+3.3V` (7/7) | 149.364, 100.893 | no room left by other nets' routing |
| 2 | `+1V8` | `U1-28` (SMD `LQFP-48_7x7mm_P0.5mm`, 200 um) | Pad 25 [+1V8] of U1 on B.Cu <-> Pad 28 [+1V8] of U1 on B.Cu | `fine-pitch` | inferred | 7 | 7 | `+3.3V` (7/7) | 149.364, 100.893 | no room left by other nets' routing |

### `kit-dev-coldfire-xilinx_5213` — 4 open (`530 / 534`, default `track + 2 * clearance = 500 um`)

| # | net | pad (package, gap) | DRC endpoints | cause | how | fwd | rev | blockers (`net` fwd/rev) | at (mm, KiCad y-down) | stage lost |
|---:|---|---|---|---|---|---:|---:|---|---|---|
| 1 | `+3.3V` | `C115-1` (SMD `C_0805_2012Metric`, 900 um) | Pad 1 [+3.3V] of C115 on Top_layer <-> Pad 57 [+3.3V] of U102 on Top_layer | `no-blocker` | shown | 0 | 0 | none | 132.903, 112.268 | no room left by other nets' routing |
| 2 | `+3.3V` | `U102-68` (SMD `LQFP-100_14x14mm_P0.5mm`, 200 um) | Pad 68 [+3.3V] of U102 on Top_layer <-> Pad 57 [+3.3V] of U102 on Top_layer | `fine-pitch` | inferred | 6 | 7 | `GND` (6/7) | 137.837, 107.950 | no room left by other nets' routing |
| 3 | `+3.3V` | `C116-1` (SMD `C_0805_2012Metric`, 900 um) | Pad 1 [+3.3V] of C116 on Top_layer <-> Pad 68 [+3.3V] of U102 on Top_layer | `congestion` | inferred | 20 | 74 | `/PST3` (9/8), `GND` (6/16), `/PWM5` (4/1), `/GPT0` (4/1), `/UCTS0` (1/17), `/IRQ-7` (1/11), `/XTAL` (1/10), `/AN3` (1/10) | 139.192, 111.167 | no room left by other nets' routing |
| 4 | `Net-(U102-TCLK/PSTCLK/CLKOUT)` | `U102-64` (SMD `LQFP-100_14x14mm_P0.5mm`, 200 um) | Pad 1 [Net-(U102-TCLK/PSTCLK/CLKOUT)] of R114 on Top_layer <-> Pad 64 [Net-(U102-TCLK/PSTCLK/CLKOUT)] of U102 on Top_layer | `fine-pitch` | inferred | 20 | 12 | `/PST0` (12/5), `/PWM7` (8/7) | 135.975, 110.067 | no room left by other nets' routing |

### `video` — 34 open (`1,424 / 1,458`, default `track + 2 * clearance = 600 um`)

| # | net | pad (package, gap) | DRC endpoints | cause | how | fwd | rev | blockers (`net` fwd/rev) | at (mm, KiCad y-down) | stage lost |
|---:|---|---|---|---|---|---:|---:|---|---|---|
| 1 | `+5V` | `U23-15` (SMD `PQFP-100_14x20mm_P0.65mm`, 250 um) | Pad 15 [+5V] of U23 on top_copper <-> Pad 3 [+5V] of U23 on top_copper | `fine-pitch` | inferred | 10 | 10 | `GND` (10/10) | 102.144, 93.436 | no room left by other nets' routing |
| 2 | `/buspci.sch/EA5` | `U11-89` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | PTH pad 4 [/buspci.sch/EA5] of RR4 <-> Pad 89 [/buspci.sch/EA5] of U11 on top_copper | `fine-pitch` | inferred | 28 | 57 | `+5V` (10/10), `/buspci.sch/EA7` (9/14), `GND` (9/9), `/DQ21` (1/13), `/buspci.sch/EA6` (1/11) | 148.409, 116.386 | no room left by other nets' routing |
| 3 | `/DQ6` | `U24-27` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Track [/DQ6] on In1.Cu, length 1.1546 mm <-> Pad 27 [/DQ6] of U24 on top_copper | `fine-pitch` | inferred | 6 | 39 | `GND` (6/16), `/DQ7` (1/10), `/DQ4` (1/9), `/DQ5` (1/4) | 146.413, 104.956 | no room left by other nets' routing |
| 4 | `/DQ6` | `U11-92` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 92 [/DQ6] of U11 on top_copper <-> Pad 27 [/DQ6] of U24 on top_copper | `fine-pitch` | inferred | 5 | 37 | `GND` (5/16), `/DQ4` (1/9), `/DQ5` (1/8), `/DQ7` (1/4) | 146.413, 104.594 | no room left by other nets' routing |
| 5 | `/DQ6` | `U10-99` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Track [/DQ6] on B.Cu, length 6.7128 mm <-> Pad 99 [/DQ6] of U10 on top_copper | `no-blocker` | shown | 0 | 0 | none | 334.432, 91.452 | no room left by other nets' routing |
| 6 | `/DQ12` | `U4-6` (SMD `SOIC-20W_7.5x12.8mm_P1.27mm`, 670 um) | Track [/DQ12] on In1.Cu, length 1.9243 mm <-> Pad 6 [/DQ12] of U4 on B.Cu | `no-blocker` | shown | 0 | 0 | none | 164.133, 90.932 | no room left by other nets' routing |
| 7 | `/DQ10` | `U24-34` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 95 [/DQ10] of U23 on top_copper <-> Pad 34 [/DQ10] of U24 on top_copper | `no-blocker` | shown | 0 | 0 | none | 150.380, 103.290 | no room left by other nets' routing |
| 8 | `/DQ10` | `U4-4` (SMD `SOIC-20W_7.5x12.8mm_P1.27mm`, 670 um) | Pad 34 [/DQ10] of U24 on top_copper <-> Pad 4 [/DQ10] of U4 on B.Cu | `congestion` | inferred | 40 | 79 | `/DQ8` (12/9), `/IRQ-` (9/10), `/DQ3` (9/9), `/DQ14` (9/9), `/graphic/HDOUT` (3/1), `/HD_PAL-` (1/15), `/DQ11` (1/11), `/ACCES_RAM-` (1/10), `/DQ15` (1/5) | 162.832, 93.254 | no room left by other nets' routing |
| 9 | `/DQ10` | `U11-83` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 83 [/DQ10] of U11 on top_copper <-> Pad 34 [/DQ10] of U24 on top_copper | `no-blocker` | shown | 0 | 0 | none | 152.980, 114.315 | no room left by other nets' routing |
| 10 | `/graphic/IA7` | `U24-78` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 78 [/graphic/IA7] of U24 on top_copper <-> Pad 14 [/graphic/IA7] of U2 on top_copper | `no-blocker` | shown | 0 | 0 | none | 156.730, 76.790 | no room left by other nets' routing |
| 11 | `/TVRAM31` | `U22-62` (SMD `TQFP-100_14x14mm_P0.5mm`, 200 um) | Pad 62 [/TVRAM31] of U22 on top_copper <-> Track [/TVRAM31] on In1.Cu, length 7.7107 mm | `fine-pitch` | inferred | 16 | 14 | `GND` (15/13), `/TVRAM27` (1/1) | 302.714, 80.191 | no room left by other nets' routing |
| 12 | `/TVRAM29` | `U22-60` (SMD `TQFP-100_14x14mm_P0.5mm`, 200 um) | Track [/TVRAM29] on In1.Cu, length 7.8014 mm <-> Pad 60 [/TVRAM29] of U22 on top_copper | `fine-pitch` | inferred | 16 | 14 | `GND` (15/13), `/TVRAM27` (1/1) | 302.714, 80.191 | no room left by other nets' routing |
| 13 | `/TVRAM24` | `U22-55` (SMD `TQFP-100_14x14mm_P0.5mm`, 200 um) | Pad 55 [/TVRAM24] of U22 on top_copper <-> Track [/TVRAM24] on In2.Cu, length 2.5400 mm | `fine-pitch` | inferred | 12 | 14 | `/TVRAM27` (8/7), `GND` (7/6), `/TVRAM25` (1/1) | 300.809, 81.099 | no room left by other nets' routing |
| 14 | `/PCA0` | `U10-84` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Track [/PCA0] on top_copper, length 18.6019 mm <-> Pad 84 [/PCA0] of U10 on top_copper | `fine-pitch` | inferred | 17 | 19 | `/SYSRST-` (9/9), `/PCA1` (8/10) | 321.764, 95.522 | no room left by other nets' routing |
| 15 | `/TVG7` | `U22-81` (SMD `TQFP-100_14x14mm_P0.5mm`, 200 um) | Pad 81 [/TVG7] of U22 on top_copper <-> Track [/TVG7] on In2.Cu, length 12.9721 mm | `fine-pitch` | inferred | 18 | 16 | `/TVR0` (18/16) | 313.599, 77.833 | no room left by other nets' routing |
| 16 | `/TVR1` | `U22-83` (SMD `TQFP-100_14x14mm_P0.5mm`, 200 um) | Track [/TVR1] on In2.Cu, length 0.7257 mm <-> Pad 83 [/TVR1] of U22 on top_copper | `fine-pitch` | inferred | 11 | 9 | `/TVR0` (11/9) | 315.323, 78.559 | no room left by other nets' routing |
| 17 | `/BLANK-` | `U24-53` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 53 [/BLANK-] of U24 on top_copper <-> Pad 8 [/BLANK-] of U22 on top_copper | `fine-pitch` | inferred | 39 | 37 | `/WRCAD-` (9/9), `/MXA1` (9/9), `/CAS1-` (9/9), `/TVRAM8` (9/9), `/CSYNCIN-` (3/1) | 159.839, 93.073 | no room left by other nets' routing |
| 18 | `/CSYNC-OUT` | `U24-13` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Track [/CSYNC-OUT] on In1.Cu, length 15.9079 mm <-> Pad 13 [/CSYNC-OUT] of U24 on top_copper | `fine-pitch` | inferred | 55 | 45 | `GND` (14/10), `+5V` (9/9), `/DQ2` (9/9), `/MXA2` (9/9), `/RDFIFO-` (7/7), `/MXA9` (7/1) | 135.436, 69.759 | no room left by other nets' routing |
| 19 | `/CLKCDA` | `U24-76` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 79 [/CLKCDA] of U22 on top_copper <-> Pad 76 [/CLKCDA] of U24 on top_copper | `no-blocker` | shown | 0 | 0 | none | 156.730, 78.090 | no room left by other nets' routing |
| 20 | `/CLKCDA` | `U22-79` (SMD `TQFP-100_14x14mm_P0.5mm`, 200 um) | PTH pad 9 [/CLKCDA] of U9 <-> Pad 79 [/CLKCDA] of U22 on top_copper | `fine-pitch` | inferred | 27 | 14 | `/TVR6` (12/1), `/TVG4` (8/7), `/TVR1` (7/6) | 311.694, 80.917 | no room left by other nets' routing |
| 21 | `/TVI1` | `U24-107` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 107 [/TVI1] of U24 on top_copper <-> PTH pad 11 [/TVI1] of U9 | `no-blocker` | shown | 0 | 0 | none | 137.380, 73.040 | no room left by other nets' routing |
| 22 | `/RDCDA-` | `U23-72` (SMD `PQFP-100_14x20mm_P0.65mm`, 250 um) | Pad 72 [/RDCDA-] of U23 on top_copper <-> PTH pad 22 [/RDCDA-] of U9 | `fine-pitch` | inferred | 110 | 104 | `/WRCDA-` (20/23), `//PCRD` (16/21), `/DQ0` (12/2), `/DQ1` (11/7), `/GREEN_IN` (9/9), `/graphic/HDOUT` (9/9), `/ADR6` (9/9), `/TVRAM21` (9/9), `/PTWR` (8/8), `/WRCAD-` (7/7) | 102.144, 81.643 | no room left by other nets' routing |
| 23 | `/BT812_WR-` | `U23-70` (SMD `PQFP-100_14x20mm_P0.65mm`, 250 um) | Pad 70 [/BT812_WR-] of U23 on top_copper <-> Pad 83 [/BT812_WR-] of U10 on top_copper | `fine-pitch` | inferred | 23 | 17 | `/pal-ntsc.sch/VAF` (7/7), `/X_CLK` (7/7), `/graphic/HDREFOUT` (4/1), `/SYSRST-` (3/1), `/WRCDA-` (2/1) | 100.784, 77.651 | no room left by other nets' routing |
| 24 | `/BT812_RD-` | `U23-71` (SMD `PQFP-100_14x20mm_P0.65mm`, 250 um) | Pad 71 [/BT812_RD-] of U23 on top_copper <-> Pad 86 [/BT812_RD-] of U10 on top_copper | `fine-pitch` | inferred | 48 | 36 | `/WRCDA-` (12/10), `/MXA0` (9/9), `/pal-ntsc.sch/VAF` (7/7), `/X_CLK` (7/7), `/RDCAD-` (6/1), `/graphic/HDREFOUT` (4/1), `/SYSRST-` (3/1) | 99.695, 77.470 | no room left by other nets' routing |
| 25 | `/BE-1` | `U11-63` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 63 [/BE-1] of U11 on top_copper <-> Pad 145 [/BE-1] of U24 on top_copper | `fine-pitch` | inferred | 47 | 27 | `/BE-2` (22/5), `/PTBURST` (9/11), `/graphic/CLK10MHz` (9/1), `/SYSRST-` (7/10) | 146.231, 122.646 | no room left by other nets' routing |
| 26 | `/ADR5` | `U24-140` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 140 [/ADR5] of U24 on top_copper <-> Track [/ADR5] on In1.Cu, length 6.2593 mm | `fine-pitch` | inferred | 24 | 56 | `/DQ12` (9/9), `GND` (8/22), `+5V` (8/15), `/BE-0` (1/10) | 125.458, 87.902 | no room left by other nets' routing |
| 27 | `/WRFULL` | `U24-17` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 17 [/WRFULL] of U24 on top_copper <-> Pad 103 [/WRFULL] of U11 on top_copper | `fine-pitch` | inferred | 24 | 12 | `/RDFIFO-` (24/12) | 138.702, 109.855 | no room left by other nets' routing |
| 28 | `/PTBE-0` | `U23-20` (SMD `PQFP-100_14x20mm_P0.65mm`, 250 um) | Pad 158 [/PTBE-0] of U24 on top_copper <-> Pad 20 [/PTBE-0] of U23 on top_copper | `fine-pitch` | inferred | 17 | 33 | `/DQ20` (9/10), `/PTBE-1` (8/17), `/PTRDY-` (1/3), `/DQ11` (1/3) | 106.499, 96.520 | no room left by other nets' routing |
| 29 | `/PTBE-0` | `U24-158` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 116 [/PTBE-0] of U11 on top_copper <-> Pad 158 [/PTBE-0] of U24 on top_copper | `fine-pitch` | inferred | 18 | 10 | `/PTATN-` (9/9), `/PTRDY-` (9/1) | 121.194, 106.589 | no room left by other nets' routing |
| 30 | `/TVRAM14` | `U22-41` (SMD `TQFP-100_14x14mm_P0.5mm`, 200 um) | Track [/TVRAM14] on In2.Cu, length 7.8014 mm <-> Pad 41 [/TVRAM14] of U22 on top_copper | `fine-pitch` | inferred | 16 | 17 | `/TVRAM19` (9/9), `/TVRAM15` (7/8) | 294.096, 75.656 | no room left by other nets' routing |
| 31 | `/RAS0-` | `U24-74` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | PTH pad 44 [/RAS0-] of U19 <-> Pad 74 [/RAS0-] of U24 on top_copper | `fine-pitch` | inferred | 9 | 9 | `/CLAMP` (9/9) | 158.115, 79.103 | no room left by other nets' routing |
| 32 | `/X_PROG-` | `U22-52` (SMD `TQFP-100_14x14mm_P0.5mm`, 200 um) | Track [/X_PROG-] on top_copper, length 0.5132 mm <-> Pad 52 [/X_PROG-] of U22 on top_copper | `fine-pitch` | inferred | 26 | 78 | `/SELECT-` (15/19), `+5V` (9/14), `/graphic/HDREFOUT` (3/14), `/MXA8` (3/1), `/ADR5` (1/15), `/SYSRST-` (1/11), `/X_DONE` (1/4) | 298.359, 83.548 | no room left by other nets' routing |
| 33 | `/X_DATA` | `U24-118` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 118 [/X_DATA] of U24 on top_copper <-> Pad 72 [/X_DATA] of U22 on top_copper | `fine-pitch` | inferred | 26 | 59 | `/X_CLK` (17/20), `/graphic/HDREFOUT` (5/1), `/SYSRST-` (3/1), `/TVG1` (2/9), `+5V` (1/16), `/pal-ntsc.sch/VAF` (1/12) | 131.989, 75.021 | no room left by other nets' routing |
| 34 | `/graphic/CSIO-` | `U24-159` (SMD `PQFP-160_28x28mm_P0.65mm`, 250 um) | Pad 61 [/graphic/CSIO-] of U23 on top_copper <-> Pad 159 [/graphic/CSIO-] of U24 on top_copper | `fine-pitch` | inferred | 9 | 9 | `/PCA2` (9/9) | 106.680, 80.645 | no room left by other nets' routing |

## Downstream hand-off notes

- **Step C2 (item 40):** `reverse-only` is confirmed `0` across all 8 demos. `--explain-unrouted`
  still ran during `export` (pre-`smoothing`); moving it after `pull_tight` and running
  `self_check` over `video` remain for C2.
- **Step C3 (item 39):** `8` `no-blocker` connections remain (`video` 7, `coldfire` 1). On `video`,
  `second chance` consumed the entire shared extra work budget (`110.36M` total expansions against
  the `10%` share of negotiation's fine + heuristic work), starving both `repair` (`0` expansions)
  and `cleanup second chance` (`0` expansions). On `coldfire`, `C115-1` (`+3.3V`, 1.869 mm, 0 vias)
  remained open despite ample budget (`7.02M / 65M` floor), with post-`cleanup second chance` via
  reduction removing 23 vias before `export`.
- **Step C4 (item 14):** `interf_u` has 3 `congestion` opens (`BUS1-59` [4 blockers], `U9-K2`
  [2 blockers], `U9-F1` [4 blockers]; all PTH/edge-connector). `StickHub` has the exact same 2
  `+1V8` opens as `pc/0007` (`U1-28` fine-pitch and `C13-1` congestion), both blocked solely by
  `+3.3V` at `(149.364, 100.893)` mm (7 fwd / 7 rev cells).
- **Step C8 (item 15):** Fine-pitch pad map across the 29 `fine-pitch` opens:
  - `StickHub` (1): `U1` (`LQFP-48_7x7mm_P0.5mm`, 200 um gap) — `U1-28`.
  - `kit-dev-coldfire-xilinx_5213` (2): `U102` (`LQFP-100_14x14mm_P0.5mm`, 200 um gap) — `U102-64`, `U102-68`.
  - `video` (26): `U24` (`PQFP-160_28x28mm_P0.65mm`, 250 um gap) — 9 pads (`13`, `17`, `27`, `53`, `74`, `118`, `140`, `158`, `159`);
    `U22` (`TQFP-100_14x14mm_P0.5mm`, 200 um gap) — 8 pads (`41`, `52`, `55`, `60`, `62`, `79`, `81`, `83`);
    `U23` (`PQFP-100_14x20mm_P0.65mm`, 250 um gap) — 5 pads (`15`, `20`, `70`, `71`, `72`);
    `U11` (`PQFP-160_28x28mm_P0.65mm`, 250 um gap) — 3 pads (`63`, `89`, `92`);
    `U10` (`PQFP-160_28x28mm_P0.65mm`, 250 um gap) — 1 pad (`84`).
  - Additionally, 6 of the 7 `video` `no-blocker` pads sit on 0.65 mm PQFP-160 packages
    (`U24`: `34`, `76`, `78`, `107`; `U11`: `83`; `U10`: `99`).
