# Step C6: Via Rise After #112 and Plan Item 16 Follow-Up

**Date:** 2026-12-14  
**PR:** #157 (branch `step-c6-via-rise-item16`, rebased/merged on `main` at `b63bff81`)  
**Tooling:** KiCad 10.0.8 DRC, Clang 24 & MSVC 19.52 (`/W4`), `--large-pages`  
**Timing note:** Measured while concurrent workers were active on the PC; no wall-clock timing claims are made here. All counts below (routed connections, vias, KiCad 10.0.8 DRC violations, A* expansions, and `#144` copper-audit metrics) are deterministic. Exclusive-slot `bench/history/pc/` and `bench/history/krt-boards/` records and `FULL_BASELINES` updates will be filed right before merging #157 (one output-changing PR at a time).

## 1. Root Cause of the `#112` Via Rise (`1,049 -> 1,407`, `+358` vias)

Comparing `#113` (`pc/0014`, `d65d7b4`) against `#112` (`pc/0015`, `95482ad`) with `--no-cleanup` and at default settings shows two independent effects:

### 1.1 Pre-cleanup copper already had `+408` more vias (`1,299 -> 1,707`)

| Board | `#113` `--no-cleanup` | `#112` `--no-cleanup` | Δ pre-cleanup | `#113` default | `#112` default | Δ final | `#112` `vp` exp (coarse%) | `#112` `lr` exp (coarse%) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| interf_u | 87 | 99 | +12 | 72 | 88 | +16 | 160,363 (84.2%) | 746,883 (78.3%) |
| pic_programmer | 17 | 14 | −3 | 2 | 5 | +3 | 14,442 (48.9%) | 137,516 (71.0%) |
| StickHub | 67 | 61 | −6 | 59 | 51 | −8 | 709 (27.8%) | 72,859 (47.5%) |
| multichannel_mixer-unrouted | 43 | 51 | +8 | 29 | 41 | +12 | 106,634 (82.5%) | **0** (starved) |
| complex_hierarchy | 5 | 3 | −2 | 0 | 0 | 0 | 0 | 9,787 (82.4%) |
| kit-dev-coldfire-xilinx_5213 | 300 | 336 | +36 | 249 | 287 | +38 | 305,456 (74.8%) | 1,992,337 (78.9%) |
| video | 780 | 1,143 | +363 | 638 | 935 | +297 | 1,015,336 (82.1%) | 5,949,052 (81.6%) |
| **Total (8 demos)** | **1,299** | **1,707** | **+408** | **1,049** | **1,407** | **+358** | — | — |

### 1.2 Net-by-net decomposition of the `+358` final via rise

- **Nets that gained connections (`+106` connections: `video` +89, `coldfire` +15, `interf_u` +2): `+219` vias (`61.2%`)** (`video` +194, `coldfire` +25, `interf_u` 0). Top examples on `video`: `/ACCES_RAM-` (+1 conn, 2→12v), `/PTWR` (+1, 0→8v), `/IRQ_SRL` (+1, 0→8v), `/DQ2` (+1, 8→16v), `/graphic/RESERV1` (+1, 0→7v), `/SYSRST-` (+1, 4→11v), `/ACQ_ON` (+1, 0→7v); on `coldfire`: `/PWM1` (+1, 0→5v), `/PST2` (+1, 0→3v), `/PST1` (+1, 0→3v), `/AN4` (+1, 0→3v).
- **Nets with unchanged routed connections: `+158` vias (`44.1%`)** (`video` +118, `interf_u` +21, `coldfire` +12, `multichannel_mixer` +12, `pic_programmer` +3, `StickHub` −8). Tighter exact-copper rim/diagonal checks and longer negotiation (`video` 15→38 passes, `coldfire` 16→23 passes) forced trunks to weave across layers (`video` `GND` 64→75v, `/DQ13` 4→14v, `/PTNUM1` 2→10v; `interf_u` `/PC-A6` 1→5v, `/MA0` 0→4v, `/DIR` 0→4v).
- **Nets that lost connections (`−18` connections: `video` −12, `coldfire` −3, `interf_u` −3): `−19` vias (`−5.3%`)** (`video` −15, `interf_u` −5, `coldfire` +1).

### 1.3 Did `#113`'s two via passes still run? Four bottlenecks identified

`#113`'s two passes still ran on 7 of 8 demos (removing 208 vias on `video` vs 142 in `#113`, and 49 on `coldfire` vs 51), **except on `multichannel_mixer-unrouted`**, where `via pair removal` burned `106,634` expansions (`82.5%` coarse B=4 builds) and exhausted the `3.5%` shared work budget (`107.6k`) before `layer-change reroute` ran a single search (`0` exp vs `87,712` in `#113`). Four structural limits held `#113`'s passes back across all boards:

1. **Coarse-heuristic overhead:** B=4 backward builds triggered at 512 expansions (`cmax = 16,000`) spent `74.8%`–`84.2%` of total via-reduction work on `interf_u`, `coldfire`, `multichannel_mixer`, and `video`.
2. **Stale negotiation `hist_`:** Post-negotiation history values remained active on free cells, distorting same-layer detours during via reduction.
3. **Power/bus nets skipped by small-via threshold:** `few_vias` (`v0 <= 8`) skipped multi-via power/bus nets (`GND` 75v, `+5V` 56v, `/DQ0..13` 9–16v) before trying same-layer daisy-chaining.
4. **Single-net reroute only:** Dense 2-layer crossings (`interf_u`, `coldfire`, `video`) require pushing 1–3 blocking nets aside cleanly to drop vias.

## 2. Changes Implemented

- **Post-route via reduction (`src/router_cleanup.cpp`, `src/router_internal.hpp`, `src/router_search.cpp`):**
  - Temporarily clears and restores stale negotiation `hist_` via an RAII `HistGuard` (using `blk_nz_h_`) during `reduce_layer_changes`.
  - Bounds `via pair removal` to 45% of the deterministic expansion budget (`kViaReduceWorkShare = 0.055`, `kViaReduceWorkFloor = 100,000`, `kViaReduceWorkCap = 12,000,000`) with a span-scaled local return-pair window margin (`clamp(span / 2 + 48, 48, 180)`).
  - Replaces O(N²) vertex-usage scans in `next_return_pair`, `via_stretches`, and `swap_tail` with O(N) hash-map lookups.
  - Four-tier `reroute_layer_changes`:
    - **Tier 1:** Fast zero-coarse sweep (`exp_limit = 500 < 512`) + whole-net `0-via` retries on 2–4-conn through-hole nets (10% budget share).
    - **Tier 1b:** Same-layer power daisy-chaining on `>= 8`-pad nets ordered most-vias-first (`GND`, `+5V`, `+3.3V` first) (30% budget share).
    - **Tier 2:** Dirty-tracked multi-net push-aside swaps (`swap_pair`, `swap_tail`, `swap_0via`, `swap_whole_th`, up to 4 rounds) with `no_heur = true` on penalised searches and `heur_cap = 3500` on blocker retries, accepting only strict net-via reductions with zero conflicts and full pad retention (`keeps_joined_pads`).
    - **Tier 3:** Deep single-net `conn_0via`/`conn_elev` and disjoint `swap_1via` on remaining budget.
  - **`foreign_pour_mask` guard:** Prevents post-route via reduction from moving foreign signal tracks onto a layer carrying a retained copper pour (`b_.planes`), preserving `StickHub --keep-pours` ground-plane connectivity (`0` lost GND pad pairs after zone refill) with zero effect on stripped-pour boards.
- **Four-stage pull-tight and `#144` copper audit (`src/smooth.cpp`, `src/obstacles.hpp`, `src/router.cpp`, `include/kr/router.hpp`, `src/cli.cpp`, `tools/bench_history.py`):**
  - Stage 1 merges degree-2 same-layer, same-width wire-to-wire splices; Stage 2 straightens runs; Stage 3 pulls tight across degree-3 T-junctions when strictly shorter; Stage 4 slides interior parallel segments away from close-running foreign tracks where room exists on the opposite side (preserving exact clearance, octilinear geometry, and same-net pad/fixed-copper contacts).
  - Fixes `sync_smoothed_copper()` in `src/router.cpp` to track per-net post-smoothing wire counts recorded before `finish_escapes`.
  - Adds `CopperAudit` (`RouteResult::audit`, computed by `detail::audit_copper()` after exact verification), emitted as `"copper_audit"` in `--report` JSON and condensed/rendered by `quality_table()` in `tools/bench_history.py`.
- **MSVC `/W4` clean build:** Resolved variable shadowing (`C4456` in `src/smooth.cpp`) and narrowing fill (`C4244` in `src/router_cleanup.cpp`).

## 3. Results on All 29 Boards (KiCad 10.0.8 DRC)

### 3.1 Eight KiCad Demos (vs `pc/0013`, `pc/0014`, `pc/0015`)

| Board | Routed | `pc/0013` | `pc/0014` (#113) | `pc/0015` (#112) | **This PR** | Δvias vs `pc/0015` | Δexp vs `pc/0015` | New DRC | Segs | 90° | Acute | Stubs | Via-in-SMD | Width Δ (n/o) | Close-run (mm) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20/20 | 0 | 0 | 0 | **0** | 0 | +0.00% | **0** | 36 | 0 | 0 | 0 | 0 | 0/0 | 0.0 |
| interf_u | 197/200 | 77 | 72 | 88 | **66** | **−22 (−25.0%)** | +2.04% | **0** | 962 | 4 | 1 | 0 | 0 | 0/0 | 0.0 |
| pic_programmer | 125/125 | 7 | 2 | 5 | **1** | **−4 (−80.0%)** | +2.83% | **0** | 338 | 4 | 0 | 0 | 0 | 0/0 | 2.7 |
| StickHub | 224/226 | 65 | 59 | 51 | **49** | **−2 (−3.9%)** | +3.16% | **0** | 508 | 4 | 4 | 0 | 22 | 0/0 | 27.7 |
| multichannel_mixer-unrouted | 160/160 | 34 | 29 | 41 | **40** | **−1 (−2.4%)** | +1.86% | **0** | 430 | 0 | 1 | 0 | 5 | 0/0 | 41.5 |
| complex_hierarchy | 112/112 | 3 | 0 | 0 | **0** | 0 | +0.36% | **0** | 280 | 1 | 0 | 0 | 0 | 0/0 | 15.4 |
| kit-dev-coldfire-xilinx_5213 | 530/534 | 284 | 249 | 287 | **251** | **−36 (−12.5%)** | +2.91% | **0** | 2,222 | 13 | 7 | 2 | 26 | 0/31 | 107.7 |
| video | 1424/1458 | 707 | 638 | 935 | **866** | **−69 (−7.4%)** | +0.43% | **0** | 7,125 | 62 | 31 | 2 | 30 | 0/0 | 762.6 |
| **Total (8 demos)** | **2792/2835** | **1,177** | **1,049** | **1,407** | **1,273** | **−134 (−9.52%)** | **+0.71%** | **0** | **11,901** | **88** | **44** | **4** | **83** | **0/31** | **957.6** |

- **7 demos excluding `video`:** `472 -> 407` vias (**−65, −13.8%**).
- **Every single demo** improved or tied `pc/0015` in vias, lost **0 connections**, added **0 new KiCad 10.0.8 DRC violations**, and stayed strictly inside the **5% expansion gate** (`+0.00%` to `+3.16%`).
- `coldfire` (`251`) and `interf_u` (`66`) are both below the original human-routed boards' via counts (`253` and `84`).

### 3.2 Twenty-One KRT Corpus Boards (vs `krt-boards/0008`)

| Board | Routed | `krt-boards/0008` vias | **This PR** | Δvias | Δexp | New DRC | Segs | 90° | Acute | Stubs | Via-in-SMD | Close-run (mm) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| cap_chain | 4/4 | 0 | **0** | 0 | +0.00% | **0** | 8 | 0 | 0 | 0 | 0 | 0.0 |
| esp_prog | 45/46 | 16 | **14** | −2 | +8.43% | **0** | 128 | 4 | 0 | 0 | 5 | 0.8 |
| fb_t2q_fresh | 120/139 | 116 | **112** | −4 | +0.59% | **0** | 703 | 8 | 1 | 0 | 31 | 5.1 |
| fb_t2q_human | 115/139 | 78 | **75** | −3 | +0.35% | **0** | 542 | 4 | 0 | 0 | 21 | 2.1 |
| fb_t2q_pairs | 120/139 | 116 | **112** | −4 | +0.59% | **0** | 703 | 8 | 1 | 0 | 31 | 5.1 |
| fb_t2q_pairs2 | 118/139 | 103 | **98** | −5 | +0.42% | **0** | 597 | 8 | 2 | 0 | 30 | 6.3 |
| flat_hierarchy | 127/127 | 2 | **1** | −1 | −0.36% | **0** | 309 | 3 | 2 | 0 | 0 | 0.0 |
| glasgow_revC | 701/811 | 308 | **278** | −30 | +0.52% | **0** | 2,303 | 34 | 7 | 1 | 80 | 130.9 |
| haasoscope_pro_max_test | 258/544 | 74 | **67** | −7 | −0.02% | **0** | 569 | 3 | 4 | 1 | 24 | 2.9 |
| lvds_converter_dualclk | 54/54 | 21 | **12** | −9 | +2.86% | **0** | 159 | 1 | 1 | 0 | 1 | 0.0 |
| orangecrab_ext_pll | 521/735 | 131 | **117** | −14 | +0.32% | **0** | 1,272 | 27 | 6 | 1 | 22 | 11.1 |
| qfn_csi_underpad_diff | 4/4 | 3 | **3** | 0 | +2.69% | **0** | 16 | 0 | 0 | 0 | 0 | 0.2 |
| qfn_diffpair_escape | 1/1 | 0 | **0** | 0 | +0.00% | **0** | 1 | 0 | 0 | 0 | 0 | 0.0 |
| qfn_interior_pads | 3/3 | 0 | **0** | 0 | +0.00% | **0** | 3 | 0 | 0 | 0 | 0 | 0.0 |
| qfn_underpad_coupling | 0/0 | 0 | **0** | 0 | +0.00% | **0** | 0 | 0 | 0 | 0 | 0 | 0.0 |
| rp2350_fpga_eensy_prePlane | 148/227 | 37 | **28** | −9 | +0.38% | **0** | 403 | 5 | 1 | 0 | 3 | 2.4 |
| sonde_u | 66/66 | 3 | **3** | 0 | +8.23% | **0** | 148 | 0 | 0 | 0 | 0 | 0.0 |
| splitflap_driver | 201/201 | 122 | **106** | −16 | +1.91% | **0** | 631 | 4 | 1 | 0 | 30 | 15.5 |
| tigard | 267/290 | 105 | **97** | −8 | +2.90% | **0** | 800 | 8 | 1 | 0 | 26 | 13.2 |
| ulx3s | 613/827 | 177 | **163** | −14 | +0.22% | **0** | 1,455 | 12 | 2 | 0 | 30 | 36.8 |
| watchy | 157/192 | 52 | **47** | −5 | +1.77% | **0** | 367 | 6 | 0 | 0 | 21 | 0.0 |
| **Total (21 KRT)** | **3643/4688** | **1,464** | **1,333** | **−131 (−8.95%)** | **+0.41%** | **0** | **10,920** | **135** | **29** | **3** | **355** | **232.4** |

- **Combined 29 boards:** `6,435/7,523` routed (**0 connections lost on 29/29 boards**), **0 new KiCad 10.0.8 DRC violations on 29/29 boards**, vias **`2,871 -> 2,606` (−265, −9.23%)**, 0 boards increased in vias.

## 4. Additional Verification Gates

- **Rule-fidelity corpus (3 boards):** `pic_programmer-rules` `125/125` (`1v`, `0` DRC), `complex_hierarchy-rules` `112/112` (`0v`, `0` DRC), `StickHub-rules` `216/226` (`51v`, `0` DRC).
- **`tools/ci_regression.py`:** PASSED on both default (`5 demos + 3 rule boards`) and `--baselines full` (`all 8 demos`).
- **`coldfire --escape-planner`:** `534/534`, `373` vias, `0` new DRC, `230,066,614` expansions — PASSED `tools/ci_regression.py --baselines escape-planner`.
- **`StickHub --keep-pours` (`tests/python/check_stickhub_refill.py`):** `0 previously connected GND pad pairs lost` — PASSED.
- **Determinism (`tools/determinism.py --threads 4 --project-rules`):** 5/5 CI demos byte-identical (`1t` vs `4t`) — PASSED.
- **Incremental check (`tools/incremental_check.py`, `pic_programmer`, `Q1`, `dy=3`):** `0` unrouted, `0` new DRC, `25,390` exp — PASSED.
- **Unit & tool suites:** Clang 24 Release `ctest` **459/459** PASSED; MSVC 19.52 Release `/W4` `ctest` **459/459** PASSED (0 warnings, bit-identical `[golden]` hashes with Clang 24); `unittest` **904** tests OK; `check_options.py` (68 options), `check_version.py` (0.1.0), `bench_history.py check` all OK.
- **Coverage (`llvm-cov` on focused 80-test subset alone):** `smooth.cpp` **96.20%**, `cli.cpp` **95.52%**, `router_cleanup.cpp` **89.64%** (full suite > 93%).

## 5. Why `interf_u <= 48` and `<= 1,071` Total Demo Vias Remain Open

Per `AGENTS.md`, we record what was not reached and why:

1. **`interf_u` (`88 -> 66`, −25.0%, vs `<= 48` target):** Even elevating `--via-cost` during negotiation itself (`15`, `25`, `40`) only yields `73`, `84`, `73` vias (`198/200` routed). In post-route push-aside swaps, the remaining `66` vias belong to 3+-net crossing cliques and bus inversions across the central DIP rows where pushing 1–3 blockers hits `blocker_failed`. Reaching `<= 48` requires global topological/planar layer assignment before detailed routing rather than local post-route search within a 5% work budget.
2. **8-demo total vias (`1,407 -> 1,273`, −9.52% vs `pc/0015`, against the pre-`#113` `<= 1,071` bar):** `#112` closed `+88` net connections (`+106` connections on gaining nets alone added `+219` vias, with `video` closing `+77` net connections from `1,347` to `1,424`). Comparing `1,273` vias on `2,792` connections against `1,071` vias on `2,704` connections mixes unequal routed totals; on the 7 demos excluding `video` (same routed total except +12 on `coldfire` and −1 on `interf_u`), vias fell `−13.8%` (`472 -> 407`), and across all 29 boards vias fell `−9.23%` (`2,871 -> 2,606`) with zero connections lost and zero new DRC.
