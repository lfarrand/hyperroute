# Step C8: Selective fine-pitch pad access under `--escape-planner` (2026-12-14)

Measurement and per-pad evidence report for **Step C8: Improve access to fine-pitch pads** (Plan item 15, [docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md)), using the Step C1 cause ledger ([2026-12-13_c1-demo-cause-ledger](../2026-12-13_c1-demo-cause-ledger/README.md)) and Step C7 29-board escape-planner pad maps ([2026-12-14_c7-escape-planner-29boards](../2026-12-14_c7-escape-planner-29boards/README.md)).

Raw sanitized results (zero local paths): [results.json](results.json).

> **Timing note (`in use` slot — no exclusive wall-time claim):** These verification runs ran on Lee's PC alongside concurrent dev workloads and are labelled `in use`. All verdicts below are based strictly on machine-independent metrics: KiCad 10.0.8 verified routed counts, vias, A* expansions, placed/used/dropped/omitted escape vias, per-pad open maps, determinism (`1t == 8t == 32t`), and KiCad 10.0.8 DRC. Exclusive-slot interleaved A/B wall-time measurement under the Step M2 protocol remains for Step C9.

## Executive summary

Step C7 (`#186`, `pc/0020` / `krt-boards/0013`) showed why blanket frozen escape vias failed 3 of 4 Step C9 promotion bars:
1. **Non-QFP footprints got perimeter escape vias**: BGAs (`haasoscope_pro_max_test` 129 escapes -> 1,200 s timeout; `glasgow_revC` -20; `orangecrab_ext_pll` -12; `ulx3s` -5), QFNs with exposed central thermal pads, 2-row SOP/TSSOP/SSOP/resistor-arrays, 1-row connectors, and 2-pin-side LGA-12 (`watchy` `U6` -> 7 `copper_edge_clearance` DRC violations) lost 39 connections across KRT and timed out `haasoscope_pro_max_test`.
2. **Blanket frozen `889 um` vias on `video`'s 0.65 mm PQFPs (`U10`, `U11`, `U23`, `U24`, `gap = 250 um > w_def = 200 um`)**: placing 572 frozen vias (506 kept) pushed `U11` opens from `5 -> 16`, dropped coarse-corridor hit rate from `95.0% -> 82.2%`, lost 2 connections (`1,429 -> 1,427`), added `+360` vias (`+39.91%`), and blew up expansions `2.83×` (`1,170.2M -> 3,307.0M`).
3. **Dead-end 1-layer escape vias in `finish_escapes()`**: any same-layer path touching an escape's terminal unconditionally emitted its via even when no other copper layer used that escape (`19` dead-end vias on `coldfire`, `11` on `video` `U22`).

### What Step C8 changed (`src/router_escape.cpp`)

1. **4-sided hollow perimeter package filter (`plan_escapes()`):** Require no pad copper overlapping the part's central 50% core and at least 3 pads in the middle 70% of all four sides (`+x`, `-x`, `+y`, `-y`). Targets multi-pin hollow QFPs (`coldfire` `U102`, `U301`; `video` `U22`) while skipping BGAs, QFNs with central thermal pads, 2-row SOP/TSSOPs, 1-row connectors, and tiny 2-pin-side LGAs (`watchy` `U6`).
2. **Severe fine-pitch gap filter (`gap <= w_def_ + 1e-6`):** Escape a pad only when a track cannot pass between adjacent pads (`gap < pass`) and even a bare default track width cannot fit in the pad-to-pad gap (`gap <= w_def_`). Escapes `0.50 mm` pitch `200 um`-gap QFPs (`coldfire` `U102`, `U301`; `video` `U22`) while leaving `video`'s `0.65 mm` PQFPs (`U10`, `U11`, `U23`, `U24`, `250 um` gap > `200 um` `w_def_`) free for the router without giant frozen via walls.
3. **Dead-end 1-layer escape via omission and safe same-layer stub trimming (`finish_escapes()`):** Track same-layer vs other-layer hits across both routed connections and non-same-group overlapping pad terminals. Emit the escape via only when another layer touches the escape; when only the pad's own layer touches it, omit the dead-end via and trim the stub along the already-verified segment centerline to the farthest same-layer hit (strict geometric subset of `e.pts`, verified to cover all hit cells).
4. **Edge-clearance audit (`watchy`):** Confirmed `plan_escapes()` checks every candidate stub capsule and via circle with `detail::StaticChecker` (enforcing `edge_clearance_um` and outline containment). Skipping `watchy`'s 2-pin-side `LGA-12` (`U6`) restores `watchy` to `0` new KiCad 10.0.8 DRC violations (`158/192`). Default routing (`--escape-planner` OFF) is 100% bit-identical (`0` golden or baseline changes).

### Progress against Step C9 promotion bars (machine-independent checks)

| Step C9 bar | Target | Old C7 (`pc/0020` / `krt-boards/0013`) | New C8 (`--escape-planner`) | Status |
|---|---|---|---|---|
| `coldfire` reaches 534/534 (KiCad verified) | 534/534 | 534/534, 373 vias | **534/534, 354 vias** (`-19` vias, `PLANNER_BASELINES` PASS) | **PASS** |
| `<= +15%` extra vias across 8 KiCad demos vs `pc/0018` (`1,309`) | `<= 1,505` (`+15.0%`) | 1,791 (`+482` / `+36.82%`) **FAIL** | **1,452 (`+143` / `+10.92%`, `-339` vs C7)** | **PASS** |
| Zero new KiCad 10.0.8 DRC & zero timeouts on demos + key KRT | 0 new DRC, no timeout | `watchy` 7 DRC, `haasoscope` 1,200 s timeout **FAIL** | **0 new DRC on all 8 demos + all 5 key KRT; `haasoscope` completes (`318/544`)** | **PASS** |
| `video` speed vs default (Step M2 exclusive interleaved A/B) | `<= 1.00×` wall time | `2.60×` wall (`2.83×` exp = `3,307.0M`) **FAIL** | **`1,408.4M` exp (`-57.41%` vs C7, `1.20×` default; `+6` routed `1,435/1,458`)** | **Exclusive M2 A/B pending (Step C9)** |

## All 8 KiCad demos (`--escape-planner` C8 vs C7 vs default `pc/0018`)

| Board | Default (`pc/0018`) | Old C7 (`pc/0020`) | New C8 (`--escape-planner`) | Δ routed (C8 vs def / C7) | Vias (def / C7 / C8) | Expansions (def / C7 / C8) | New DRC (C8) | C8 escapes (vias+stubs / placed / fine) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20/20 | 20/20 | **20/20** | 0 / 0 | 0 / 0 / **0** | 51,955 / 51,955 / **51,955** | 0 | — |
| `interf_u` | 197/200 | 197/200 | **197/200** | 0 / 0 | 66 / 66 / **66** | 28,873,633 / 28,873,633 / **28,873,633** | 0 | — |
| `pic_programmer` | 125/125 | 125/125 | **125/125** | 0 / 0 | 1 / 1 / **1** | 6,681,417 / 6,681,417 / **6,681,417** | 0 | — |
| `StickHub` | 224/226 | 224/226 | **224/226** | 0 / 0 | 49 / 49 / **49** | 3,355,339 / 3,355,339 / **3,355,339** | 0 | — |
| `multichannel_mixer-unrouted` | 160/160 (40 off) | 160/160 (40 off) | **160/160 (40 off)** | 0 / 0 | 40 / 40 / **40** | 3,242,262 / 3,242,262 / **3,242,262** | 0 | — |
| `complex_hierarchy` | 112/112 | 112/112 | **112/112** | 0 / 0 | 0 / 0 / **0** | 1,026,405 / 1,026,405 / **1,026,405** | 0 | — |
| `kit-dev-coldfire-xilinx_5213` | 531/534 | 534/534 | **534/534** | **+3** / 0 | 251 / 373 / **354** | 119.40M / 230.07M / **230.07M** | 0 | `138v+19s / 175 / 183` |
| `video` | 1429/1458 | 1427/1458 | **1435/1458** | **+6** / **+8** | 902 / 1262 / **942** | 1,170.23M / 3,307.04M / **1,408.45M** | 0 | `68v+11s / 84 / 86` |
| **8 demos total** | **2798/2835** | **2799/2835** | **2807/2835** | **+9** / **+8** | **1309 / 1791 / 1452 (+10.92%)** | **1,332.86M / 3,580.34M / 1,681.75M** | **0** | — |

## Key KRT boards (`--escape-planner` C8 vs C7 vs default `krt-boards/0011`)

All 5 key KRT boards place `0` escapes (none has a severely fine-pitch 4-sided hollow QFP with `>= 3` pins per side), recovering every C7 completion, via, timeout, and DRC regression cleanly with fresh KiCad 10.0.8 DRC:

| Board | Default (`krt-boards/0011`) | Old C7 (`krt-boards/0013`) | New C8 (`--escape-planner`) | Vias (def / C7 / C8) | New DRC (def / C7 / C8) | C8 escapes placed |
|---|---:|---:|---:|---:|---:|---:|
| `watchy` | 158/192 | 159/192 (7 DRC) | **158/192** | 51 / 49 / **51** | 0 / **7** / **0** | 0 |
| `orangecrab_ext_pll` | 533/735 | 521/735 (-12) | **533/735** | 136 / 130 / **136** | 0 / 0 / **0** | 0 |
| `glasgow_revC` | 744/811 | 724/811 (-20) | **744/811** | 275 / 361 / **275** | 0 / 0 / **0** | 0 |
| `ulx3s` | 690/827 | 685/827 (-5) | **690/827** | 247 / 269 / **247** | 0 / 0 / **0** | 0 |
| `haasoscope_pro_max_test` | 318/544 | **TIMEOUT** (1,200 s) | **318/544** | 146 / — / **146** | 0 / — / **0** | 0 |

## Per-pad comparison on `coldfire` and `video` (planner off vs C7 vs C8)

### `kit-dev-coldfire-xilinx_5213`

| Metric | Default (`pc/0018`) | Old C7 (`pc/0020`) | New C8 (`--escape-planner`) |
|---|---:|---:|---:|
| Routed (KiCad 10.0.8) | 531/534 (3 open) | 534/534 (0 open) | **534/534 (0 open)** |
| New KiCad DRC violations | 0 | 0 | **0** |
| Total vias | 251 | 373 (`+122`) | **354 (`+103`, `-19` vs C7)** |
| Fine-pitch pins / escapes placed | — | 183 / 175 | 183 / 175 |
| Used with via / dead-end vias omitted | — | 157 / 0 | **138 / 19** (`-19` dead-end 1-layer vias) |
| Unused escapes dropped | — | 18 | 18 |
| Copper audit dangling stubs | — | 2 (before trimming) | **1** |
| Clean-up vias removed | 26 | 34 | 34 |
| Via-pair removal vias removed | 2 | 6 | 6 |
| Layer-change reroute vias removed | 57 (19 nets) | 49 (23 nets) | 49 (23 nets) |
| Coarse-corridor hit rate | — | 6,427 / 6,733 (95.5%) | 6,427 / 6,733 (95.5%) |
| Multi-layer / single-layer routed nets | — | — | 117 / 92 (122 nets with vias) |

All 3 default opens from C1/C7 (`+3.3V` `C116-1 <-> U102-68`, `+3.3V` `U102-68 <-> U102-57`, `Net-(U102-TCLK/PSTCLK/CLKOUT)` `R114-1 <-> U102-64`) remain closed (`0` opens), while omitting 19 dead-end 1-layer escape vias and trimming same-layer stubs cuts vias from `373 -> 354` (`-19`) and stubs from `2 -> 1`.

### `video`

| Metric | Default (`pc/0018`) | Old C7 (`pc/0020`) | New C8 (`--escape-planner`) |
|---|---:|---:|---:|
| Routed (KiCad 10.0.8) | 1429/1458 (29 open) | 1427/1458 (31 open) | **1435/1458 (23 open; `+6` vs def, `+8` vs C7)** |
| New KiCad DRC violations | 0 | 0 | **0** |
| Total vias | 902 | 1262 (`+360` / `+39.91%`) | **942 (`+40` / `+4.43%`, `-320` vs C7)** |
| A* expansions | 1,170,228,205 | 3,307,038,314 (`2.83×`) | **1,408,449,692 (`1.20×` def, `-57.41%` vs C7)** |
| Fine-pitch pins / escapes placed | — | 695 / 572 (`U10, U11, U22, U23, U24`) | **86 / 84 (`U22` only)** |
| Used with via / dead-end vias omitted | — | 506 / 0 | **68 / 11** (`-438` escape vias vs C7) |
| Unused escapes dropped | — | 66 | 5 |
| Copper audit dangling stubs | — | 3 (before trimming) | **2** |
| Clean-up vias removed | 114 | 101 | 102 |
| Via-pair removal vias removed | 14 | 26 | 26 |
| Layer-change reroute vias removed | 130 (51 nets) | 76 (29 nets) | **107 (38 nets, `+31` vs C7)** |
| Coarse-corridor hit rate | ~95.0% | 82.2% | **26,164 / 26,979 (97.0%)** |
| Open endpoints on `U22` (0.50 mm TQFP) | 10 | 5 | **5** (`-50%` vs default) |
| Open endpoints on `U11` (0.65 mm PQFP) | 5 | **16** (`+11` blowup) | **7** (`-9` vs C7) |
| Open endpoints on `U24` (0.65 mm PQFP) | 13 | 6 | **12** (`-1` vs default) |
| Open endpoints on `U23` (0.65 mm PQFP) | 7 | 6 | **3** (`-4` vs default) |
| Open endpoints on `U10` (0.65 mm PQFP) | 5 | 0 | **5** |
| Open endpoints on `BUS1` | 0 | **5** | **0** (`-5` vs C7) |
| Open churn vs default (`pc/0018`) | — | 28 closed, 30 opened, 1 shared | **26 closed, 20 opened, 3 shared** |

Removing the 480 frozen `889 um` escape vias from `video`'s 0.65 mm PQFPs (`U10`, `U11`, `U23`, `U24`) restores coarse-corridor hit rate to `97.0%`, unblocks `layer-change reroute` (`76 -> 107` vias removed), cuts `video` expansions by `57.41%`, cuts `video` vias by `320`, and turns a `-2` connection loss into a **`+6` connection gain over default (`1,435/1,458`)**.

## Determinism and verification

- **Compilers:** AMD Clang 24.0.0 (`Release -O3 -DNDEBUG -ffp-contract=off -DKR_WERROR=ON`) and MSVC 19.44 (`/W4 /permissive- /utf-8 /WX`, 0 warnings).
- **Default routing (`--escape-planner` OFF):** `test_golden` unchanged (32/32 assertions), full `tools/ci_regression.py` (`BASELINES`, all 8 boards including the 3 `-rules` boards) 100% bit-identical PASS.
- **Planner gate (`PLANNER_BASELINES`):** `tools/ci_regression.py --baselines escape-planner` PASS on `kit-dev-coldfire-xilinx_5213` (`534/534`, `230,066,614` expansions, `0` new DRC).
- **Determinism (`1t == 8t == 32t`):** PASS on both `kit-dev-coldfire-xilinx_5213` (`tools/determinism.py --threads 8 --project-rules`, SHA-256 `76d1c2f64507`, `230,066,614` expansions, `17,393` searches, `534/534`) and `video` (exact match across `1t`, `8t`, and `32t`, SHA-256 `6dea8a938199`, `1,408,449,692` expansions, `1,435/1,458`).
- **Full CTest suite:** 100% pass (488/488 tests, including all new Step C8 Catch2 regression tests and all Python checks).
