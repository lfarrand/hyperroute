# StudyPC Overnight Slot 2, Block B — Routing Core & Wide-Batch Timing (31 December 2026)

**Exclusive StudyPC Step M1/M2 timing sweep** covering routing core and wide-batch items `291`, `290`, `206`, `208`, `230`, `81`, `82`, `298`, `836`, and `853` on frozen Release binary `hyperroute.exe` (`42e19c1289a8b89e789c64ddaf40f9186fc13993`, SHA-256 `1e5ccb750224ec6998d6fedf2110705790736a139c6717e61302252081aa9026`).

All timed blocks ran strictly sequentially (one router process at a time, zero builds or KiCad invocations during timing), using **ordinary pages** (`large_pages.status == off`), AC power, `High performance` power scheme (`STANDBYIDLE == 0`, `HIBERNATEIDLE == 0`), `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)`, pre-exported KiCad `10.0.9` (`KR_NO_SWIG=0`, `(host_version "10.0.9")`) DSNs + `project_rules`, and `tools/ab_bench.py --idle --warmup 1 --rounds 3`. Post-timing KiCad `10.0.9` DRC verified **0 new violations across all 20/20 unique routed sessions**.

> **Scope note (per `AGENTS.md`):** Every timed block below tests a subset of the full 29-board benchmark corpus (`8` KiCad demos in Block 1; `3`–`5` board subsets in Blocks 2A, 2B, and 3) and is therefore labelled honestly as a **screen**. Full 29-board records (`pc/` + `krt-boards/`) are not modified by this sweep.

## Results at a glance

| Item | CLI / Status at `42e19c128` | Scope | Key Finding / Gate Verdict |
| --- | --- | --- | --- |
| **291** | `--profile-corridors` | All 8 KiCad demos (screen of 29) | **FAILS `< 2%` overhead gate**: resolved slower by **+6.0% to +22.3%** on all 6 resolved demos (`video` **+14.79%**, `0.871x`; `coldfire` **+8.64%**, `0.920x`); 2 sub-second demos `not resolved`. 100% negotiation pass coverage, 8/8 byte-identical `.ses`, 0 new DRC. |
| **290** | C++ API only (`DruEngineConfig::precompute_pair_clearance`) | Audit only (`item290_dru_static_table.json`) | **Not exposed on `hyperroute.exe` CLI** (`include/kr/dru_rules.hpp:522`). Recorded honestly without rebuilding frozen binary. |
| **206** | `--profile-nets --profile-searches 100` | 5-board screen | Profiling overhead is **not resolved** (`0.984x–1.000x`, 5/5 byte-identical). `repair` is the #1 phase on all 5 boards (`26.2%–54.6%` of route time), with the busiest worker occupying `57.8%–92.1%` of phase wall time. |
| **208** (wave occ) | `--wave-occupancy-bound` | 5-board screen | **FAILS `>= 1.15x` negotiation speedup kill bar**: 3/5 boards build `0` wide-disk tables (`0.998x–1.010x`, `not resolved`); `interf_u` excl-build is `1.042x` (`not resolved`); `coldfire` excl-build is `1.043x` (`resolved faster`, total wall `0.775x` slower). 5/5 byte-identical `.ses`, 0 new DRC. |
| **208** (static dist) | `--static-distance-bound` | 3-board M2 screen + 2-board `n=1` ext | **3/5 boards pass `<= 0.50x` negotiation expansion kill bar**: `ecc83-pp` `0.208x` (`-79.2%`), `StickHub` `0.236x` (`-76.4%`), `tigard` (`n=1`) `0.399x` (`-60.1%`); `complex_hierarchy` `0.560x` (`-44.0%`), `interf_u` (`n=1`) `0.922x` (`-7.8%`, `+1` clean connection `198->199/200`). `splitflap_driver` timed out at `180s`. 0 new DRC across all 5. |
| **230** | C++ API only (`RouterOptions::bga_power_reserve`) | Audit only (`item230_bga_power_reserve.json`) | **Not exposed on `hyperroute.exe` CLI** (`include/kr/router.hpp:334-335`: `// Item 230, C++ API only.`). Recorded honestly without rebuilding. |
| **81** | `--parallel-endgame`, `--rnd-decompose` | 4-board screen (`video-4x` deferred) | Below RND's `>= 500`-net split threshold (`rnd_regions=0`), both are **resolved slower** (`0.74x–0.88x`) on `interf_u`, `orangecrab_ext_pll`, `ulx3s` (`StickHub`: `par_endgame` `0.99x` not resolved, `rnd` `0.95x` slower); saves `3` vias on `interf_u` (`86->83`), 0 new DRC. `video-4x` (`2.94B–4.11B` exp) needs ~60–85 min for a 3-arm M2 block and was deferred. |
| **82** | Track B: `--conflict-repair`; Track A: AMD uProf IBS | 4-board screen + tool check | Track B is **resolved slower** on all 4 boards (`0.58x–0.93x`) and gained **+1 clean connection on `StickHub`** (`222->223/226`, `50->51` vias, 0 new DRC). Track A blocked: `AMDuProfCLI.exe` is **not installed** on StudyPC. |
| **298** | Depends on Item 82 Track A (AMD uProf IBS) | Tool check | Blocked: `AMDuProfCLI.exe` is **not installed** on StudyPC (checked `PATH` and `C:/Program Files/AMD`). No IBS counters fabricated. |
| **836** | Standalone library (`src/wave_longtail_accel.cpp`) | Audit only | Commit `a2c768d21` implements LPT/bidirectional/bitplane primitives as a standalone Catch2-tested library module; **not wired into `GridRouter` or `hyperroute.exe` CLI**. |
| **853** | Standalone library (`src/search_efficiency_guards.cpp`) | Audit only | Commit `3cff344c1` implements crowded-source reversal, 100k reachability abort, and `SearchMemoryBudget` as a standalone Catch2-tested module; **not wired into `GridRouter` or `hyperroute.exe` CLI**. |

## Host & Step M1/M2 Controls

- **Host:** StudyPC — AMD Ryzen 9 9950X3D2 (`16` cores / `32` logical CPUs), `134,877,642,752` bytes physical RAM (`128` GB installed / `125.6` GiB Windows `TotalPhys`), Windows 11 Pro (`10.0.26300`).
- **Frozen Binary:** `hyperroute.exe` from `overnight-m2-release` (zero rebuilds; preserved intact for Slots 3 and 4). Verified identical SHA-256 before and after all blocks: `1e5ccb750224ec6998d6fedf2110705790736a139c6717e61302252081aa9026` (`25,691,648` bytes, `hyperroute 0.1.0`, commit `42e19c1289a8b89e789c64ddaf40f9186fc13993`).
- **KiCad:** `kicad-cli` `10.0.9` and bundled `pcbnew` `10.0.9` (`KR_NO_SWIG=0`). All 14 DSNs were exported once prior to `env_before.json` and verified `(host_version "10.0.9")`. All DRC checks ran strictly after `env_after.json`.
- **Power, Memory, and Background Load (`env_before.json` -> `env_after.json`):**
  - Power plan: `High performance` (`8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c`), AC power `true`, `STANDBYIDLE = 0x0`, `HIBERNATEIDLE = 0x0` (unchanged across all blocks; every block reported `timing.valid == true`).
  - Uptime: `150913.1 s` -> `155628.7 s`; `CommitTotal / TotalPhys`: `0.3690` -> `0.3690`.
  - Persistent Windows background load (2.0 s `Win32_PerfRawData_PerfProc_Process` samples): `WmiPrvSE` (PID 26592) `2.724%` before -> `2.604%` after (of 32-thread host CPU); `MsMpEng` (PID 9024) `0.976%` before -> `1.507%` after. Zero competing builds, compilers, routers, benchmarks, or KiCad processes during timing.
- **Calibration & Spread:** On `video` in Block 1 (`default` arm), spread was **2.27%** (`107.49 s [105.81..108.25]`), well within the 5% Step M2 bar, and session SHA-256 (`5e52180394bc67de021d06a6c9975354c356375927e3bf643f283c9cde9f2dd4`) matched Slot 1's `calibration_video.json` byte for byte.
- **Ratio & Verdict Convention:** Ratios are `default_median / variant_median` (values `< 1.0` are slower than `default`; values `> 1.0` are faster). Any pair whose `[min..max]` wall-time ranges touch or overlap is marked **`not resolved`**.

## Block 1 — Item `291`: `--profile-corridors` (`< 2%` Overhead Gate, All 8 KiCad Demos)

- **Artifact:** [`item291_corridor_profile.json`](item291_corridor_profile.json) (`timing.valid = true`, `--require-identical`, 1 warmup + 3 interleaved AB/BA rounds, ordinary pages).
- **Scope:** All 8 KiCad `10.0.9` demos (screen relative to full 29-board corpus).
- **Verdict:** **FAILS `< 2%` overhead gate.** Wide-batch corridor recording achieved 100% pass coverage (`passes == total negotiation passes` on all 8 demos) and 8/8 byte-identical `.ses` / expansion counts (`0` new KiCad `10.0.9` DRC violations), but added **+6.03% to +22.33%** wall time on all 6 resolved demos, including **+14.79%** on `video` (`0.871x`, resolved slower) and **+8.64%** on `kit-dev-coldfire-xilinx_5213` (`0.920x`, resolved slower).

| Board | `default` median `[min..max]` (ms) | `default` spread | `corridor` median `[min..max]` (ms) | `corridor` spread | Ratio & Verdict | Overhead | Corridor Passes | Expansions | Session SHA-256 (12) | KiCad 10.0.9 Routed / Vias / DRC |
| --- | --- | ---: | --- | ---: | --- | ---: | ---: | ---: | --- | --- |
| `ecc83-pp` | 114.9 [105.0..142.7] | 32.81% | 123.6 [120.9..161.2] | 32.61% | 0.930x (not resolved) | +7.57% | 2/2 | 51,955 | `db4ccc615c96` | 20/20 (0 vias, +0 DRC) |
| `interf_u` | 4308.1 [4025.5..4411.4] | 8.96% | 4565.0 [4505.6..4605.8] | 2.19% | 0.944x (resolved slower) | +5.96% | 16/16 | 32,889,047 | `e1d82c435c76` | 198/200 (86 vias, +0 DRC) |
| `pic_programmer` | 1388.3 [1355.2..1409.3] | 3.90% | 1577.1 [1557.3..1598.2] | 2.59% | 0.880x (resolved slower) | +13.60% | 7/7 | 3,247,439 | `b69ba62d89ea` | 125/125 (4 vias, +0 DRC) |
| `StickHub` | 2362.1 [2330.6..2459.1] | 5.44% | 2839.0 [2821.5..2922.3] | 3.55% | 0.832x (resolved slower) | +20.19% | 20/20 | 8,840,897 | `3eaa59b4ff47` | 222/226 (50 vias, +0 DRC) |
| `multichannel_mixer-unrouted` | 1030.7 [1016.3..1034.5] | 1.77% | 1255.1 [1169.4..1278.7] | 8.71% | 0.821x (resolved slower) | +21.77% | 12/12 | 4,342,918 | `74072440fddc` | 160/160 (38 vias, +0 DRC) |
| `complex_hierarchy` | 606.8 [593.5..618.0] | 4.04% | 644.7 [596.9..687.3] | 14.02% | 0.941x (not resolved) | +6.25% | 5/5 | 1,029,658 | `76cb6a891b3e` | 112/112 (1 vias, +0 DRC) |
| `kit-dev-coldfire-xilinx_5213` | 38518.2 [38413.1..38992.6] | 1.50% | 41849.8 [41587.3..42632.0] | 2.50% | 0.920x (resolved slower) | +8.65% | 20/20 | 251,654,514 | `dd8dfaaf8f52` | 534/534 (359 vias, +0 DRC) |
| `video` | 107491.8 [105812.5..108247.4] | 2.27% | 123391.1 [122309.0..124394.5] | 1.69% | 0.871x (resolved slower) | +14.79% | 20/20 | 1,003,230,893 | `5e52180394bc` | 1434/1458 (927 vias, +0 DRC) |

## Block 2A — Item `206` (Wave/Search Census) & Item `208` (`--wave-occupancy-bound`)

- **Artifact:** [`item206_208_census_wave_occ.json`](item206_208_census_wave_occ.json) (`timing.valid = true`, `--require-identical`, 3-arm interleaved `default` / `census` (`--profile-nets --profile-searches 100`) / `wave_occ` (`--wave-occupancy-bound`), 1 warmup + 3 rounds, ordinary pages).
- **Scope:** 5-board screen (`StickHub`, `interf_u`, `orangecrab_ext_pll`, `glasgow_revC`, `kit-dev-coldfire-xilinx_5213`; subset of 29-board corpus).

### Total Wall-Time Comparison (All 3 Arms Byte-Identical, 0 New KiCad 10.0.9 DRC)

| Board | `default` median `[min..max]` (ms) | `default` spread | `census` median `[min..max]` (ms) | `census` vs `default` | `wave_occ` median `[min..max]` (ms) | `wave_occ` vs `default` | Expansions | Session SHA-256 (12) | KiCad 10.0.9 Routed / Vias / DRC |
| --- | --- | ---: | --- | --- | --- | --- | ---: | --- | --- |
| `StickHub` | 2469.1 [2457.3..2534.3] | 3.12% | 2485.8 [2434.2..2603.6] | 0.993x (not resolved) | 2521.8 [2453.9..2547.7] | 0.979x (not resolved) | 8,840,897 | `3eaa59b4ff47` | 222/226 (50 vias, +0 DRC) |
| `interf_u` | 4207.3 [4122.6..4432.5] | 7.37% | 4279.1 [4129.4..4321.3] | 0.983x (not resolved) | 4996.1 [4782.6..5161.6] | 0.842x (resolved slower) | 32,889,047 | `e1d82c435c76` | 198/200 (86 vias, +0 DRC) |
| `orangecrab_ext_pll` | 20086.0 [19690.7..20381.1] | 3.44% | 20126.3 [19786.2..20576.2] | 0.998x (not resolved) | 20029.8 [19855.0..20404.0] | 1.003x (not resolved) | 220,780,953 | `b54107887c7b` | 542/735 (124 vias, +0 DRC) |
| `glasgow_revC` | 33906.9 [33612.9..34015.2] | 1.19% | 33815.8 [33467.6..33899.9] | 1.003x (not resolved) | 33490.3 [33397.6..33665.4] | 1.012x (not resolved) | 233,218,779 | `2961bd7f7892` | 739/811 (266 vias, +0 DRC) |
| `kit-dev-coldfire-xilinx_5213` | 38614.8 [38287.2..39078.8] | 2.05% | 38604.1 [38325.5..38680.6] | 1.000x (not resolved) | 49832.7 [49371.5..50091.5] | 0.775x (resolved slower) | 251,654,514 | `dd8dfaaf8f52` | 534/534 (359 vias, +0 DRC) |

### Item `206` Wave & Search Census (Extracted from `--profile-nets --profile-searches 100`)

| Board | Neg Passes | Total Waves | Nets/Wave (min / med / max) | #1 Phase (Share, Busiest Worker) | #2 Phase (Share) | #3 Phase (Share) | Class Occ Lookups | Class Occ Misses |
| --- | ---: | ---: | --- | --- | --- | --- | ---: | ---: |
| `StickHub` | 20 | 140 | 1 / 1.0 / 45 | `repair` (26.2%, busy 85.6%) | `static build` (11.34%) | `layer-change reroute` (5.82%) | 0 | 0 |
| `interf_u` | 16 | 61 | 5 / 12 / 110 | `repair` (26.73%, busy 72.0%) | `endgame` (12.38%) | `second chance` (8.99%) | 6,376,765 | 3,398,302 |
| `orangecrab_ext_pll` | 17 | 65 | 17 / 24 / 154 | `repair` (54.64%, busy 82.2%) | `second chance` (9.24%) | `negotiate 1` (3.64%) | 0 | 0 |
| `glasgow_revC` | 20 | 77 | 11 / 22 / 226 | `repair` (39.38%, busy 57.8%) | `negotiate 1` (9.69%) | `layer-change reroute` (6.74%) | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 20 | 77 | 6 / 13 / 209 | `repair` (31.13%, busy 92.1%) | `second chance` (9.39%) | `layer-change reroute` (8.03%) | 67,600,542 | 39,063,380 |

### Item `208` Wave Occupancy Bound (Negotiation Time Excluding Table Build vs `1.15x` Kill Bar)

| Board | `default` neg median `[min..max]` (s) | `wave_occ` excl-build median `[min..max]` (s) | Wave Build (s) | Excl-Build Ratio & Verdict | Passes `>= 1.15x`? | Wave Tables | Peak Table MiB | Wave Lookups | Own Corrections |
| --- | --- | --- | ---: | --- | --- | ---: | ---: | ---: | ---: |
| `StickHub` | 0.993 [0.981..1.000] | 0.983 [0.963..1.022] | 0.000 | 1.010x (not resolved) | **FAIL** | 0 | 0.00 | 0 | 0 |
| `interf_u` | 1.323 [1.271..1.340] | 1.269 [1.224..1.301] | 0.729 | 1.042x (not resolved) | **FAIL** | 16 | 5.76 | 5,003,960 | 2,017,986 |
| `orangecrab_ext_pll` | 5.478 [5.464..5.622] | 5.492 [5.464..5.755] | 0.000 | 0.998x (not resolved) | **FAIL** | 0 | 0.00 | 0 | 0 |
| `glasgow_revC` | 10.904 [10.839..10.949] | 10.900 [10.563..10.922] | 0.000 | 1.000x (not resolved) | **FAIL** | 0 | 0.00 | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 13.714 [13.322..13.882] | 13.152 [12.972..13.210] | 11.613 | 1.043x (resolved faster) | **FAIL** | 23 | 46.31 | 61,251,444 | 15,891,901 |

## Block 2B — Item `208`: `--static-distance-bound` (`<= 0.50x` Negotiation Expansion Kill Bar)

- **Artifact:** [`item206_208_static_distance_bound.json`](item206_208_static_distance_bound.json) (`timing.valid = true` on 3-board M2 screen `ecc83-pp`, `complex_hierarchy`, `StickHub`; plus clearly separated `n=1` deterministic warmup captures on `interf_u` and `tigard`; `splitflap_driver` exceeded the 180s per-run cap during warmup due to unamortized full-grid reverse Dijkstra per connection).
- **Note:** Per `docs/PLAN.md` item 208, the distance-bound kill criterion evaluates **negotiation expansion reduction** (`<= 0.50x`, excluding CPU Dijkstra build time). Wall-time ratios are reported for completeness under M2 protocol; full-grid CPU reverse Dijkstra adds `2.6x–30x` wall time on the 3 timed boards.

### M2 Timed 3-Board Screen (`--idle --warmup 1 --rounds 3`)

| Board | `default` median `[min..max]` (ms) | `default` spread | `static_dist` median `[min..max]` (ms) | `static_dist` spread | Wall Ratio & Verdict | Neg Expansions (`def` -> `sd`) | Neg Exp Ratio (`<= 0.50x`?) | Tables (MiB/tbl) | `static_dist` SHA-256 (12) | KiCad 10.0.9 Routed / Vias / DRC |
| --- | --- | ---: | --- | ---: | --- | --- | --- | --- | --- | --- |
| `ecc83-pp` | 121.6 [113.9..142.3] | 23.36% | 312.5 [309.4..352.3] | 13.73% | 0.389x (resolved slower) | 51,955 -> 10,798 | **0.2078x** (-79.2%, PASS) | 35 (0.86) | `ef787d158081` | 20/20 (0 vias, +0 DRC) |
| `complex_hierarchy` | 574.6 [560.3..634.6] | 12.93% | 17090.9 [16683.4..17829.7] | 6.71% | 0.034x (resolved slower) | 787,848 -> 441,049 | **0.5598x** (-44.0%, FAIL) | 377 (4.98) | `dba31a3e1b1b` | 112/112 (0 vias, +0 DRC) |
| `StickHub` | 2534.4 [2461.6..2700.4] | 9.42% | 40257.4 [39973.5..41864.9] | 4.70% | 0.063x (resolved slower) | 4,314,302 -> 1,017,049 | **0.2357x** (-76.4%, PASS) | 1835 (2.04) | `eb392cf98608` | 222/226 (51 vias, +0 DRC) |

### Deterministic `n=1` Warmup Extension (No M2 Speed Claim; Exact Expansion & KiCad 10.0.9 DRC Counts Only)

| Board | Neg Expansions (`def` -> `sd`) | Neg Exp Ratio (`<= 0.50x`?) | Total Expansions (`def` -> `sd`) | Tables (MiB/tbl) | `static_dist` SHA-256 (12) | `default` KiCad 10.0.9 | `static_dist` KiCad 10.0.9 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `interf_u` | 17,227,943 -> 15,882,598 | **0.9219x** (-7.8%, FAIL) | 32,889,047 -> 39,294,161 | 2465 (7.68) | `4dd53364cda2` | 198/200 (86 vias, +0 DRC) | 199/200 (86 vias, +0 DRC) |
| `tigard` | 13,514,379 -> 5,396,784 | **0.3993x** (-60.1%, PASS) | 16,395,620 -> 7,964,828 | 2359 (6.60) | `c43c20430db4` | 290/290 (108 vias, +0 DRC) | 290/290 (117 vias, +0 DRC) |

- `splitflap_driver`: timed out at the `180s` per-run limit during `--static-distance-bound` warmup (no session produced).

## Block 3 — Item `81` (`--parallel-endgame`, `--rnd-decompose`) & Item `82` (`--conflict-repair`)

- **Artifact:** [`items_81_82_836_853_rnd_conflict.json`](items_81_82_836_853_rnd_conflict.json) (`timing.valid = true`, 4-arm interleaved `default`, `par_endgame`, `rnd`, `conflict_repair`, 1 warmup + 3 rounds, ordinary pages).
- **Scope:** 4-board screen (`StickHub`, `interf_u`, `orangecrab_ext_pll`, `ulx3s`; subset of 29-board corpus).

| Board | Arm | Median `[min..max]` (ms) | Spread | vs `default` | Expansions | Session SHA-256 (12) | KiCad 10.0.9 Routed / Vias / DRC | Report Notes |
| --- | --- | --- | ---: | --- | ---: | --- | --- | --- |
| `StickHub` | `default` | 2430.7 [2430.0..2535.9] | 4.36% | baseline | 8,840,897 | `3eaa59b4ff47` | 222/226 (50 vias, +0 DRC) |  |
| `StickHub` | `par_endgame` | 2443.0 [2348.5..2454.1] | 4.32% | 0.995x (not resolved) | 8,840,897 | `3eaa59b4ff47` | 222/226 (50 vias, +0 DRC) | waves=21, nets=21, deferred=0 |
| `StickHub` | `rnd` | 2553.3 [2547.4..2632.0] | 3.31% | 0.952x (resolved slower) | 8,840,897 | `3eaa59b4ff47` | 222/226 (50 vias, +0 DRC) | regions=0, waves=21, deferred=0 |
| `StickHub` | `conflict_repair` | 2929.8 [2806.4..2935.9] | 4.42% | 0.830x (resolved slower) | 9,565,523 | `c3e8cb2ff678` | 223/226 (51 vias, +0 DRC) | probes=3, zones=3, commits=1, gained=1 |
| `interf_u` | `default` | 4240.8 [4195.4..4393.6] | 4.67% | baseline | 32,889,047 | `e1d82c435c76` | 198/200 (86 vias, +0 DRC) |  |
| `interf_u` | `par_endgame` | 4797.6 [4774.0..4939.0] | 3.44% | 0.884x (resolved slower) | 35,277,166 | `1d88b1ed6479` | 198/200 (83 vias, +0 DRC) | waves=40, nets=67, deferred=26 |
| `interf_u` | `rnd` | 4931.6 [4792.2..4933.5] | 2.87% | 0.860x (resolved slower) | 35,277,166 | `1d88b1ed6479` | 198/200 (83 vias, +0 DRC) | regions=0, waves=40, deferred=26 |
| `interf_u` | `conflict_repair` | 4730.4 [4656.3..4775.2] | 2.51% | 0.896x (resolved slower) | 34,477,904 | `e1d82c435c76` | 198/200 (86 vias, +0 DRC) | probes=2, zones=1, commits=0, gained=0 |
| `orangecrab_ext_pll` | `default` | 20107.3 [19685.9..20388.2] | 3.49% | baseline | 220,780,953 | `b54107887c7b` | 542/735 (124 vias, +0 DRC) |  |
| `orangecrab_ext_pll` | `par_endgame` | 23793.8 [23611.1..24024.1] | 1.74% | 0.845x (resolved slower) | 223,866,039 | `b54107887c7b` | 542/735 (124 vias, +0 DRC) | waves=308, nets=579, deferred=152 |
| `orangecrab_ext_pll` | `rnd` | 24030.7 [23852.1..24033.7] | 0.76% | 0.837x (resolved slower) | 223,866,039 | `b54107887c7b` | 542/735 (124 vias, +0 DRC) | regions=0, waves=308, deferred=152 |
| `orangecrab_ext_pll` | `conflict_repair` | 34693.5 [34227.8..35431.9] | 3.47% | 0.580x (resolved slower) | 221,110,690 | `b54107887c7b` | 542/735 (124 vias, +0 DRC) | probes=16, zones=0, commits=0, gained=0 |
| `ulx3s` | `default` | 23847.9 [23423.9..23948.7] | 2.20% | baseline | 502,891,487 | `d260eba1756c` | 689/827 (256 vias, +0 DRC) |  |
| `ulx3s` | `par_endgame` | 31360.8 [31119.1..31650.0] | 1.69% | 0.760x (resolved slower) | 506,981,392 | `d260eba1756c` | 689/827 (256 vias, +0 DRC) | waves=322, nets=696, deferred=209 |
| `ulx3s` | `rnd` | 32159.6 [31457.1..32799.3] | 4.17% | 0.742x (resolved slower) | 506,981,392 | `d260eba1756c` | 689/827 (256 vias, +0 DRC) | regions=0, waves=322, deferred=209 |
| `ulx3s` | `conflict_repair` | 25731.9 [24902.4..26150.3] | 4.85% | 0.927x (resolved slower) | 504,900,337 | `d260eba1756c` | 689/827 (256 vias, +0 DRC) | probes=14, zones=1, commits=0, gained=0 |

- **Item `81` `video-4x` note:** `tools/tiled_video.py` is present and matches KiCad `10.0.9`'s `video` demo SHA-256 pins (`b8ff7a949e6b...`, `3ae869985688...`). However, `bench/sweeps/2026-12-21_item81-pc-functional/results.json` shows `2.94B–4.11B` expansions per `video-4x` run; at StudyPC's measured `107.5 s / 1.003B` expansions on `video`, a 3-arm 1w+3r M2 block on `video-4x` takes ~60–85 minutes on its own, exceeding Slot 2's ~35–55 minute total budget. Deferred to a dedicated slot.

## CLI-Unexposed & Tool-Blocked Items Audit (`290`, `230`, `82 Track A`, `298`, `836`, `853`)

Per Slot 2 protocol, `hyperroute.exe` was inspected via `--help` and `src/cli.cpp` and reused frozen without rebuilding. The following items are not exposed on `hyperroute.exe` CLI at `42e19c1289a8b89e789c64ddaf40f9186fc13993` or depend on tools absent from StudyPC:

| Item | Status | Exact Source / System Evidence | Artifact |
| --- | --- | --- | --- |
| **290** | C++ API only (no CLI flag) | `kr::DruEngineConfig::precompute_pair_clearance = false` at `include/kr/dru_rules.hpp:521-522` (`// Item 290 experiment. Leave off until the PC timing gate is settled.`); `0` references in `src/cli.cpp`. | [`item290_dru_static_table.json`](item290_dru_static_table.json) |
| **230** | C++ API only (no CLI flag) | `kr::RouterOptions::bga_power_reserve = false` at `include/kr/router.hpp:334-335` (`// Item 230, C++ API only.`); implemented in `src/bga_power_reserve.cpp` and called from `src/router_escape.cpp:515,775`, with `0` references in `src/cli.cpp`. | [`item230_bga_power_reserve.json`](item230_bga_power_reserve.json) |
| **82 (Track A)** & **298** | Blocked: `AMDuProfCLI.exe` absent | Checked `PATH` and `C:/Program Files/AMD` (only `AMDInstallManager`, `CIM`, `CNext`, `Performance Profile Client`, `RyzenMaster`, `WVR` exist). No IBS stall counters collected or fabricated. | [`env_before.json`](env_before.json), [`items_81_82_836_853_rnd_conflict.json`](items_81_82_836_853_rnd_conflict.json) |
| **836** | Standalone library module only | Commit `a2c768d21` (`include/kr/wave_longtail_accel.hpp`, `src/wave_longtail_accel.cpp`, `tests/test_phase_cq_zen5_longtail.cpp`): `0` references in `src/cli.cpp` or `src/router*.cpp`. | [`items_81_82_836_853_rnd_conflict.json`](items_81_82_836_853_rnd_conflict.json) |
| **853** | Standalone library module only | Commit `3cff344c1` (`include/kr/search_efficiency_guards.hpp`, `src/search_efficiency_guards.cpp`, `tests/test_phase_cs_routing_p1.cpp`): `0` references in `src/cli.cpp` or `src/router*.cpp` (`--max-scratch-mb` is the worker-pool scratch cap, not Item 853). | [`items_81_82_836_853_rnd_conflict.json`](items_81_82_836_853_rnd_conflict.json) |
