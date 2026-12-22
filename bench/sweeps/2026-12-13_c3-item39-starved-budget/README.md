# Step C3: Starved post-cleanup budget recovery (Plan item 39, 2026-12-13)

Serves **plan item 39** (*Post-negotiation phases share one work budget*) and executes **Step C3** of `docs/NEXT_STEPS.md`.

## Summary

- **Root causes found on `main` (`25380761`, matching `pc/0015` and `krt-boards/0008`):**
  1. **All-or-nothing rollback on multi-open-pad nets in penalised `second_chance`:** on `kit-dev-coldfire-xilinx_5213`, the shared budget was **not** exhausted (`6,294,561 / 65,000,000` used, `0` denials in every phase). `+3.3V` had three open pads (`C115-1` clear, `C116-1` and `U102-68` blocked). Penalised `second_chance` routed `C115-1` cleanly alongside conflicting routes for the two blocked pads, then rolled back the entire net.
  2. **Starved `cleanup second chance` when `extra_budget_` is exhausted:** on `video`, `second chance` charged `89,710,762` against an `88,599,307` shared limit (`44` admitted, `11` denied), starving `repair` (`0` searches, `29` unvisited) and `cleanup second chance` (`0` searches, `28` denied). On KRT, `repair` exhausted the `65,000,000` floor on six boards (`fb_t2q_human`, `fb_t2q_pairs2`, `fb_t2q_fresh`, `fb_t2q_pairs`, `glasgow_revC`, `orangecrab_ext_pll`), leaving `cleanup second chance` with `0` searches (`19` to `114` denied units) and `29` `no-blocker` connections across the four `fb_t2q_*` boards.
- **Changes implemented (two surgical additions):**
  1. **Clean-component retention (`GridRouter::keep_clean_part` in `src/router_endgame.cpp`):** when a penalised `second_chance` search increases `routed` but introduces conflicts, extract its clean connected component via `clean_seed(..., /*need_conflict=*/true)` and keep it if it still adds connections with zero introduced conflicts. Zero extra A* searches.
  2. **Bounded strict 0-conflict clear-path recovery (`GridRouter::starved_clear_pass` in `src/router_endgame.cpp`, with `exact_hard_` support in `src/router_search.cpp`):** when `cleanup second chance` finishes with budget-denied nets, run a sequential, deterministic strict 0-conflict search on the exact occupancy map (`hard_ = true`, `exact_hard_ = true`, `pres_ = 0`, full-board `fallback_window`, reverse-conflict barring) over the denied nets only, capped at `kStarvedCleanupShare = 25%` of `extra_budget_` (`16.25M` at the `65M` floor; `22.15M` on `video`) with per-search `cx.exp_limit` enforcement. Blocked pads fail inside small free pockets instead of flooding the board under `hard_ = false`. Non-starved boards run zero searches.
- **Outcome across all 29 benchmark boards:**
  - **+17 KiCad-verified connections recovered (`+6` demos, `+11` KRT), zero lost connections on any board, and `0` new KiCad 10.0.8 DRC violations on all 29 boards.**
  - **8 KiCad demos (`2,792 -> 2,798 / 2,835`):**
    - `kit-dev-coldfire-xilinx_5213`: `530 -> 531/534` (`+1`), `0` new DRC, `no-blocker` `1 -> 0`, routing expansions `-1,927` (`-0.002%`).
    - `video`: `1,424 -> 1,429/1,458` (`+5`), `0` new DRC, pre-`pull_tight` `no-blocker` `7 -> 1`, routing expansions `+3,026,459` (`+0.260%`, `605,292` exp/recovered connection — 38x below the `+10%` item 39 ceiling, 19x below the `+5%` full-gate ceiling, and 12.4x cheaper per connection than step 18's rejected `#106` reserve at `7,503,654` exp/connection and `+5.247%`).
    - **All 6 other demos (`ecc83-pp`, `interf_u`, `pic_programmer`, `StickHub`, `multichannel_mixer-unrouted`, `complex_hierarchy`):** `+0` expansions (`+0.000%`) and byte-identical `.ses` to `main`.
  - **21 KRT boards (`3,643 -> 3,654 / 4,688`):**
    - `fb_t2q_human` `+6` (`+1.797%` exp), `fb_t2q_pairs2` `+2` (`+1.550%` exp), `fb_t2q_fresh` `+1` (`+2.344%` exp), `fb_t2q_pairs` `+1` (`+2.344%` exp), `orangecrab_ext_pll` `+1` (`+0.039%` exp), `glasgow_revC` `+0` (`+0.217%` exp).
    - Pre-`pull_tight` `no-blocker` on all four `fb_t2q_*` boards: `29 -> 0`.
    - All 15 non-starved KRT boards: `+0` expansions (`+0.000%`).

## Provenance and timing disclaimer

- **Base commit:** `25380761` (`origin/main`, matching `pc/0015` and `krt-boards/0008`); branch merged with `origin/main` at `14dee0d3` (Steps H1, H2, C2, M1 — zero routing changes).
- **Baselines:**
  - Demos: `bench/history/pc/0015_2026-12-13_pr-112-item-40-check-agreement-on-windows_1e6664f.json` (`2,792/2,835`, `1,320,493,801` exp, `0` new DRC).
  - KRT: `bench/history/krt-boards/0008_2026-12-13_pr-112-item-40-check-agreement-on-krt-boards_1e6664f.json` (`3,643/4,688`, `1,814,344,760` exp, `0` new DRC).
- **Toolchain & environment:** AMD clang 24.0.0git (`x86_64-pc-windows-msvc`), Ninja, `Release` (`-O3 -DNDEBUG -std=c++20 -ffp-contract=off`), KiCad `10.0.8` (`pcbnew` + `kicad-cli`), Windows 11 Pro on AMD Ryzen 9 9950X3D2 (16 cores, 32 threads, 128 GB RAM).
- **Non-timing disclaimer:** All runs executed while Lee's PC was shared with parallel agent sessions. Wall-clock times are omitted and **no speed-up or timing claim is made**. All work comparisons use machine-independent A* routing expansions (excluding `--explain-unrouted` diagnostic searches in `export`/`explain`). Final `bench/history/pc/` and `bench/history/krt-boards/` records and `FULL_BASELINES` updates are deferred to an exclusive PC slot on merge, per `AGENTS.md`.

## Before/after `--profile-budget` audit on the 8 demos

### Baseline `main` (`25380761`)

| Demo | Shared limit | `second chance` (exp / used / ad / dn) | `repair` (exp / ad / uv) | `cleanup second chance` (exp / used_after / ad / dn) | Pre-smooth `no-blocker` |
|---|---:|---:|---:|---:|---:|
| `ecc83-pp` | 65,000,000 | 0 / 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 / 0 | 0 |
| `interf_u` | 65,000,000 | 4,065,114 / 3,469,077 / 9 / 0 | 5,961,358 / 11 / 0 | 1,016,521 / 10,428,783 / 4 / 0 | 0 |
| `pic_programmer` | 65,000,000 | 0 / 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 / 0 | 0 |
| `StickHub` | 65,000,000 | 79,584 / 58,172 / 4 / 0 | 436,123 / 2 / 0 | 10,457 / 504,752 / 3 / 0 | 0 |
| `multichannel_mixer-unrouted` | 65,000,000 | 0 / 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 / 0 | 0 |
| `complex_hierarchy` | 65,000,000 | 0 / 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 / 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 65,000,000 | 1,674,380 / 1,111,288 / 4 / 0 | 3,910,759 / 5 / 0 | 1,433,597 / 6,294,561 / 3 / 0 | 1 |
| `video` | 88,599,307 | 110,362,431 / 89,710,762 / 44 / 11 | 0 / 0 / 29 | 0 / 89,710,762 / 0 / 28 | 7 |

### Candidate (Step C3)

- On the six unaffected demos, every phase budget counter is identical to `main`.
- On `kit-dev-coldfire-xilinx_5213`, `keep_clean_part` recovers `+3.3V C115-1` during `second chance` (`1,674,380` exp, identical charge `1,111,288`); `repair` drops slightly (`3,910,759 -> 3,908,062`) and `cleanup second chance` drops slightly (`1,433,597 -> 1,432,924`), ending at `6,291,974 / 65,000,000` with `0` denials and `0` `no-blocker` connections.
- On `video`, `second chance` (`110,362,431` exp, `89,710,762` charged against `88,599,307`) and `repair` (`0` exp, `29` unvisited — reported by `--profile-budget`) are unchanged; `cleanup second chance` records its `28` denied shared-pool units and then runs `starved_clear_pass` over those `28` nets using `3,027,329` expansions (`117` searches, `13.7%` of its `22,149,826` reserve cap), recovering `+5` KiCad connections (`/graphic/IA7` +1, `/DQ10` `U11-83` & `U24-34` +2, `/DQ12` +1, `/CLKCDA` `U24-76` +1).

## 8 KiCad demos: before vs after

| Board | Routed (KiCad 10.0.8) | Δ Routed | New DRC | Pre-smooth `no-blocker` | Base routing exp (`pc/0015`) | Cand routing exp | Δ Exp | Δ Exp % | Exp / recovered conn | `.ses` = `main` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | 20 → 20 / 20 | +0 | 0 | 0 → 0 | 51,955 | 51,955 | +0 | +0.000% | — | YES |
| `interf_u` | 197 → 197 / 200 | +0 | 0 | 0 → 0 | 28,295,293 | 28,295,293 | +0 | +0.000% | — | YES |
| `pic_programmer` | 125 → 125 / 125 | +0 | 0 | 0 → 0 | 6,497,388 | 6,497,388 | +0 | +0.000% | — | YES |
| `StickHub` | 224 → 224 / 226 | +0 | 0 | 0 → 0 | 3,252,462 | 3,252,462 | +0 | +0.000% | — | YES |
| `multichannel_mixer-unrouted` | 160 → 160 / 160 | +0 | 0 | 0 → 0 | 3,183,005 | 3,183,005 | +0 | +0.000% | — | YES |
| `complex_hierarchy` | 112 → 112 / 112 | +0 | 0 | 0 → 0 | 1,022,729 | 1,022,729 | +0 | +0.000% | — | YES |
| `kit-dev-coldfire-xilinx_5213` | 530 → 531 / 534 | +1 | 0 | 1 → 0 | 116,027,594 | 116,025,667 | −1,927 | −0.002% | −1,927 | NO |
| `video` | 1,424 → 1,429 / 1,458 | +5 | 0 | 7 → 1 | 1,162,163,375 | 1,165,189,834 | +3,026,459 | +0.260% | 605,292 | NO |
| **Total (8 demos)** | **2,792 → 2,798 / 2,835** | **+6** | **0** | **8 → 1** | **1,320,493,801** | **1,323,518,333** | **+3,024,532** | **+0.229%** | **504,089** | 6/6 untouched |

### Note on the 1 remaining pre-smooth `video` pad and post-`pull_tight` openings

- **Why `video` retains 1 pre-smooth `no-blocker` pad (`/DQ10` `U4-4`) and gained `+5` rather than `+7`:**
  1. Two of `main`'s 7 pre-smooth `no-blocker` pads (`/TVI1` `U24-107` and `/DQ6` `U10-99`) competed for corridors consumed when `/DQ12`, `/DQ10`, `/graphic/IA7`, and `/CLKCDA` routed ahead of them in net order (becoming legitimately blocked by `/DQ12` et al.).
  2. `/DQ10` `U4-4` was still blocked during `cleanup second chance` (verified: `starved_clear_pass`'s retry-on-progress loop retried `/DQ10` after routing `U11-83` + `U24-34` and found `U4-4` blocked), and was opened **after** `cleanup second chance` when `via pair removal` (24 vias) and `layer-change reroute` (71 vias on 25 nets) ran.
- **Interaction with Step C2 (`30798399`, post-`pull_tight` `--explain-unrouted`):** after merging `14dee0d3`, `--explain-unrouted` checks post-`pull_tight` copper. Straightening wires after all routing phases finish opens additional channels (e.g., `interf_u` `BUS1-59` where `cleanup second chance` had `54.6M` spare budget, and `fb_t2q_fresh` `SA13 U1-V12`). Running a post-via-reduction or post-smoothing pass on all boards would touch the six unaffected demos and violate item 39's zero-expansion-change bar on those six boards; any post-smoothing recovery is a separate follow-up outside item 39's starved-budget scope.
- **Comparison with step 18 (`#106`):** giving `repair` an uncapped penalised reserve was rejected in step 18 at `+5.247%` (`+37.5M` expansions, `7.50M` exp/connection) on `video` while still leaving 7 clear misses. Keeping `repair`'s cut explicitly reported (`--profile-budget`: `29` unvisited on `video`) and giving the starved post-cleanup phase a bounded `exact_hard_` clear-path reserve achieves `+0.260%` (`605k` exp/connection) on `video` and `−0.002%` on `coldfire`.

## 21 KRT boards: before vs after

| Board | Routed (KiCad 10.0.8) | Δ Routed | New DRC | `no-blocker` (K1 → post-smooth) | Base routing exp (`krt/0008`) | Cand routing exp | Δ Exp | Δ Exp % | Exp / recovered conn |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `cap_chain` | 4 → 4 / 4 | +0 | 0 | 0 → 0 | 3,252 | 3,252 | +0 | +0.000% | — |
| `esp_prog` | 45 → 45 / 46 | +0 | 0 | 0 → 0 | 811,564 | 811,564 | +0 | +0.000% | — |
| `fb_t2q_fresh` | 120 → 121 / 139 | +1 | 0 | 1 → 0 pre / 1 post-smooth | 165,186,639 | 169,059,139 | +3,872,500 | +2.344% | 3,872,500 |
| `fb_t2q_human` | 115 → 121 / 139 | +6 | 0 | 17 → 0 pre / 2 post-smooth | 134,491,893 | 136,909,304 | +2,417,411 | +1.797% | 402,902 |
| `fb_t2q_pairs` | 120 → 121 / 139 | +1 | 0 | 1 → 0 pre / 1 post-smooth | 165,186,639 | 169,059,139 | +3,872,500 | +2.344% | 3,872,500 |
| `fb_t2q_pairs2` | 118 → 120 / 139 | +2 | 0 | 10 → 0 pre / 0 post-smooth | 131,317,767 | 133,352,625 | +2,034,858 | +1.550% | 1,017,429 |
| `flat_hierarchy` | 127 → 127 / 127 | +0 | 0 | 0 → 0 | 5,616,402 | 5,616,402 | +0 | +0.000% | — |
| `glasgow_revC` | 701 → 701 / 811 | +0 | 0 | 0 → 1 post-smooth | 345,891,501 | 346,641,712 | +750,211 | +0.217% | — |
| `haasoscope_pro_max_test` | 258 → 258 / 544 | +0 | 0 | 0 → 0 | 171,484,923 | 171,484,923 | +0 | +0.000% | — |
| `lvds_converter_dualclk` | 54 → 54 / 54 | +0 | 0 | 0 → 0 | 1,491,217 | 1,491,217 | +0 | +0.000% | — |
| `orangecrab_ext_pll` | 521 → 522 / 735 | +1 | 0 | 0 → 0 | 182,433,253 | 182,505,222 | +71,969 | +0.039% | 71,969 |
| `qfn_csi_underpad_diff` | 4 → 4 / 4 | +0 | 0 | 0 → 0 | 1,471,486 | 1,471,486 | +0 | +0.000% | — |
| `qfn_diffpair_escape` | 1 → 1 / 1 | +0 | 0 | 0 → 0 | 4 | 4 | +0 | +0.000% | — |
| `qfn_interior_pads` | 3 → 3 / 3 | +0 | 0 | 0 → 0 | 38 | 38 | +0 | +0.000% | — |
| `qfn_underpad_coupling` | 0 → 0 / 0 | +0 | 0 | 0 → 0 | 0 | 0 | +0 | +0.000% | — |
| `rp2350_fpga_eensy_prePlane` | 148 → 148 / 227 | +0 | 0 | 0 → 0 | 48,158,071 | 48,158,071 | +0 | +0.000% | — |
| `sonde_u` | 66 → 66 / 66 | +0 | 0 | 0 → 0 | 1,088,695 | 1,088,695 | +0 | +0.000% | — |
| `splitflap_driver` | 201 → 201 / 201 | +0 | 0 | 0 → 0 | 8,826,666 | 8,826,666 | +0 | +0.000% | — |
| `tigard` | 267 → 267 / 290 | +0 | 0 | 0 → 0 | 14,068,434 | 14,068,434 | +0 | +0.000% | — |
| `ulx3s` | 613 → 613 / 827 | +0 | 0 | 0 → 0 | 431,538,635 | 431,538,635 | +0 | +0.000% | — |
| `watchy` | 157 → 157 / 192 | +0 | 0 | 0 → 0 | 5,277,681 | 5,277,681 | +0 | +0.000% | — |
| **Total (21 KRT)** | **3,643 → 3,654 / 4,688** | **+11** | **0** | **29 → 0 pre** | **1,814,344,760** | **1,827,364,209** | **+13,019,449** | **+0.718%** | **1,183,586** |

## Verification receipts

- **CI regression gate (`tools/ci_regression.py`):** passed all 5 small demos (`ecc83-pp`, `complex_hierarchy`, `pic_programmer`, `StickHub`, `interf_u`) and all 3 custom-rule boards (`pic_programmer-rules`, `complex_hierarchy-rules`, `StickHub-rules`) with `0` new DRC violations and exact `0`-expansion difference from `BASELINES`.
- **Determinism (`tools/determinism.py`, `1t` vs `4t-a` vs `4t-b`, `--project-rules`):** verified byte-identical `.ses`, identical `connections_routed`, `expansions`, and `searches` across all 6 unaffected demos, `kit-dev-coldfire-xilinx_5213` (exercising `keep_clean_part`), and `fb_t2q_human` (exercising `starved_clear_pass`). Cross-run byte-identity also confirmed on `coldfire` (`4t` vs `8t`), `fb_t2q_human` / `fb_t2q_pairs2` / `fb_t2q_fresh` (`8t/2GB` vs `16t/4GB`). Exact digests are recorded in [results.json](results.json).
- **Unit and tool tests:** `tests/test_endgame_budget.cpp` (6 new Catch2 test cases, 92 assertions, covering `verify_routes()` + `copper_connected()` + `self_check` on `starved_clear_pass`, reverse-conflict barring, expansion cap enforcement, `keep_clean_part` in default and `--wide-batch` modes, zero-change when unstarved, vias, and `1t` vs `4t --speculate 3` determinism), full `kr_tests.exe` (363 test cases, 3,798,210 assertions), `test_briefs.py`, `test_checks.py`, `test_tools.py`, `test_gap_report.py`, `test_corpus_krt.py`, `test_capture.py`, `test_reserve.py`, `test_dev_dashboard.py`, `test_hidden_windows.py`, `check_options.py`, `check_version.py --sources`, and `-Wall -Wextra -Wpedantic -Werror` syntax checks on all touched C++ files.
