# Step M5: Profile the router after `#112` (2026-12-14)

Evidence for **Step M5** ([docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md), Plan item 40): measure the true cost of `#112` under the **Step M2 PC timing protocol** (exclusive quiet PC slot, ordinary pages, untimed warm-up, alternating interleaved rounds, High performance power plan with idle sleep disabled), decompose wall time into expansions, per-phase `ns/expansion`, peak memory, and symbolized active-CPU call stacks across `video`, `kit-dev-coldfire-xilinx_5213`, `multichannel_mixer-unrouted`, and `glasgow_revC`, and produce a ranked list of where the router's time goes.

## Environment and protocol provenance

- **Machine:** AMD Ryzen 9 9950X3D2 (16 cores / 32 threads), 125.6 GiB RAM (Windows-reported), Windows 11 Pro.
- **Compiler & flags:** AMD clang `24.0.0git` (`522f87a2`, `x86_64-pc-windows-msvc`), Ninja `1.13.2`, CMake `4.5.1`, Release `-O3 -DNDEBUG -ffp-contract=off` (separate `-O3 -DNDEBUG -g -gcodeview` + `/DEBUG:FULL` builds used solely for CPU stack sampling). All builds completed outside the clone before timing started.
- **KiCad oracle:** KiCad `10.0.8` (`tools/kicad_roundtrip.py` DSN exports with exact per-project rules matching `pc/0015` and `krt-boards/0008`).
- **Step M2 timing controls:** Exclusive quiet PC slot (`0` competing processes detected before or after every run), ordinary pages (`--large-pages` off), default threads (`--threads 0` = all 32 hardware threads, capped by default 2048 MiB scratch budget to `4` workers on `video`, `9` on `coldfire`, `32` on `glasgow_revC` and `multichannel_mixer-unrouted`), untimed warm-up per board, power plan verified before and after every suite (`High performance`, `STANDBYIDLE=0`, `HIBERNATEIDLE=0`, `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)`), max wall-vs-monotonic clock drift `<= 0.0072 s` (`sleep_suspected = false` on all runs).
- **Arms compared:**
  - `d65d7b4`: after `#113`, before `#112` (`pc/0014` & `krt-boards/0007` baseline; binary SHA-256 `be7697fe0979`).
  - `95482ad`: after `#112` (`pc/0015` & `krt-boards/0008` baseline; binary SHA-256 `36ef049a3556`).
  - `main` (`5785ea15`): `origin/main` adding Step H5 bounded clearance memory + Step M1 large-page diagnostic (binary SHA-256 `df53e3cb892e`; 3 interleaved rounds alongside `d65d7b4` and `95482ad` on `multichannel_mixer-unrouted`, `coldfire`, and `glasgow_revC`, plus 1 warm-up/parity/memory reference run on `video`).

## Headline findings

1. **The `#112` slowdown is real, clean, and decomposes into two distinct factors — both now measured:**
   - Between busy-PC records `pc/0014` and `pc/0015`, `video` appeared to jump `4.33x` (`129.6 s -> 561.6 s`) and `multichannel_mixer-unrouted` `5.59x` (`0.69 s -> 3.86 s`). Under the quiet M2 protocol (ordinary pages), `video` went **`172.35 s -> 534.02 s` (`3.099x` wall / `3.102x` router)**, `glasgow_revC` **`50.43 s -> 107.52 s` (`2.132x`)**, `coldfire` **`51.01 s -> 58.64 s` (`1.150x`)**, and `multichannel_mixer-unrouted` **`1.003 s -> 0.990 s` (`0.987x`, not resolved)**.
   - Every single board shows a sharp jump in **cost per expansion (`ns/exp`)**: `video` `238.8 -> 459.3 ns/exp` (**`1.923x`**), `coldfire` `266.9 -> 503.6 ns/exp` (**`1.887x`**), `glasgow_revC` `199.3 -> 310.4 ns/exp` (**`1.557x`**), `multichannel_mixer-unrouted` `187.6 -> 262.9 ns/exp` (**`1.402x`**).
   - On `video`, `3.10x` = **`1.613x` more expansions** (38 negotiation passes vs 15, priced in Step S11) **x `1.923x` slower per expansion** (`S1` exact-copper rim & diagonal checks). Fixing both independently multiplies: cutting `S1` recovers ~44% of `video` time, and Step S11's zero-loss stop rule (`M = 40M`, `K = 25`) cuts another ~28% of `video` time.
2. **Step S1 (`#112` exact-copper rim & diagonal checks) is the #1 hotspot by an overwhelming margin — `44.20%` of `video`, `41.98%` of `coldfire`, `26.10%` of `glasgow_revC`, `11.82%` of `multichannel_mixer-unrouted` (`41.17%` / `284.5 s` of the 4-board total):**
   - Accounts for **~93%** of the entire `+214 ns/exp` slowdown on `video` (`44.20% * 452.9 = 200.2 ns/exp`) and **~93%** of `+219 ns/exp` on `coldfire` (`41.98% * 485.6 = 203.9 ns/exp`).
   - **Critical discovery for Step S1:** It is **not** only `via_check`'s padded rim (`vertex_exact_conflict`). **`search_window`'s diagonal track check (`segment_exact_conflict`, `src/router_search.cpp:1572-1581`) is `18.44%` of all CPU on `video` (`41.7%` of S1), `16.18%` on `glasgow_revC` (`62.0%` of S1, larger than `via_check`!), and `10.82%` on `coldfire` (`25.8%` of S1).** On multi-class `coldfire`, `track_occupancy` adds another `8.53%` (`20.3%` of S1). Building `exact_items_` during `stamp_net` is negligible (`0.03%–0.04%`).
   - **Second discovery inside S1:** `src/geometry.cpp:94` (`orient`) and `src/geometry.cpp:120` (`dist_segment_segment`) still call `std::max({...})` / `std::min({...})` with `std::initializer_list<double>`, dispatching to MSVC STL's non-inlined `vector_algorithms.cpp` (`2.33%` of `video`, `2.74%` of `glasgow_revC`, `1.79%` of `coldfire`).
3. **Step H5 (`origin/main` `5785ea15` vs `95482ad`) is byte-identical on all 4 boards and measurably speeds up multi-class `coldfire`:**
   - Exact identical expansions and byte-identical `.ses` SHA-256 on all 4 boards.
   - `coldfire` wall time improves **3.6%** (`58.64 s -> 56.56 s`, non-overlapping ranges, `0.77%` spread) thanks to `RowSpan` disk deduplication; single-class `glasgow_revC` (`107.52 s` vs `107.72 s`, not resolved) and `video` (`534.02 s` median vs `526.60 s` single reference, matching Step M2's `523.95 s`) show no regression.
   - Peak memory on these 4 standard-rule boards is essentially unchanged (`video` `2,795 MiB` peak WS / `2,842 MiB` peak commit, `coldfire` `2,079 MiB` / `2,087 MiB`, `multichannel_mixer-unrouted` `840 MiB` / `837 MiB`, `glasgow_revC` `480 MiB` / `480 MiB`).
4. **Step S2 (`route_connection` tree scans) is now small (`1.03%–4.11%`); Step S3 (`RadixHeap`) is `8.93%–14.09%` (`16.4%–20.6%` pre-`#112`):**
   - Because PR #78 already eliminated MSVC `std::max({...})` in `dist_to_pad`, S2's total share is now only `1.03%` on `video`, `2.46%` on `coldfire`, `4.11%` on `glasgow_revC`, and `1.36%` on `multichannel_mixer-unrouted`.
   - Inside S3 (`RadixHeap`), `pop` refill is ~67% of heap time (`5.97%` of `video`, `9.86%` of `glasgow_revC`), split between `pop` min-scan (`1.56%` `video`, `1.54%` `coldfire`, `2.72%` `glasgow_revC`) and `pop` redistribution (`4.41%` `video`, `4.51%` `coldfire`, `7.14%` `glasgow_revC`).

---

## 1. Interleaved A/B timing and peak memory (`d65d7b4` vs `95482ad` vs `main`)

Every run within each arm produced exact identical expansions and byte-identical `.ses` SHA-256 (`3/3` on every 3-round arm; `main` matched `95482ad` byte-for-byte on all 4 boards). Spread is `(max - min) / median`. Memory values are median `PeakWorkingSetSize` and `PeakPagefileUsage` (`GetProcessMemoryInfo`, in MiB).

| board | arm | runs | workers | expansions | wall median `[min..max]` (s) | spread | router med (s) | `ns/exp` (router) | CPU/wall | peak WS / commit (MiB) | `.ses` SHA-256 (12) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `multichannel_mixer-unrouted` | `d65d7b4` | 3 | 32 | 4,565,846 | 1.0031 `[0.9908..1.0416]` | 5.06% | 0.857 | 187.6 | 1.26x | 841.5 / 838.5 | `db65b47a695d` |
| | `95482ad` | 3 | 32 | 3,183,005 | 0.9898 `[0.8895..0.9908]` | 10.23% | 0.837 | 262.9 | 1.15x | 893.1 / 890.7 | `8f98f4276df9` |
| | `main` (`5785ea15`) | 3 | 32 | 3,183,005 | 0.9366 `[0.9218..0.9745]` | 5.63% | 0.784 | 246.4 | 1.23x | 839.8 / 837.1 | `8f98f4276df9` |
| `kit-dev-coldfire-xilinx_5213` | `d65d7b4` | 3 | 9 | 190,314,177 | 51.0117 `[49.8350..52.5910]` | 5.40% | 50.805 | 266.9 | 1.01x | 2,110.6 / 2,128.0 | `7e16cd74813b` |
| | `95482ad` | 3 | 9 | 116,027,594 | 58.6420 `[57.7516..58.7647]` | 1.73% | 58.435 | 503.6 | 1.01x | 2,079.2 / 2,087.5 | `a1c141b289a3` |
| | `main` (`5785ea15`) | 3 | 9 | 116,027,594 | 56.5557 `[56.3682..56.8039]` | 0.77% | 56.344 | 485.6 | 1.01x | 2,079.0 / 2,086.9 | `a1c141b289a3` |
| `glasgow_revC` | `d65d7b4` | 3 | 32 | 252,093,954 | 50.4347 `[50.3063..50.4530]` | 0.29% | 50.255 | 199.3 | 1.02x | 481.7 / 483.1 | `fdf882fb809e` |
| | `95482ad` | 3 | 32 | 345,891,501 | 107.5166 `[106.9815..108.4178]` | 1.34% | 107.374 | 310.4 | 1.00x | 480.0 / 479.4 | `c0d3b0ce1e22` |
| | `main` (`5785ea15`) | 3 | 32 | 345,891,501 | 107.7225 `[107.2199..108.1814]` | 0.89% | 107.548 | 310.9 | 1.00x | 480.1 / 479.5 | `c0d3b0ce1e22` |
| `video` | `d65d7b4` | 3 | 4 | 720,519,426 | 172.3462 `[171.9595..174.2028]` | 1.30% | 172.098 | 238.8 | 1.04x | 2,755.8 / 2,791.5 | `a7ab713935c0` |
| | `95482ad` | 3 | 4 | 1,162,163,375 | 534.0166 `[528.2381..539.2201]` | 2.06% | 533.770 | 459.3 | 1.04x | 2,795.3 / 2,841.8 | `38f6f42d43e8` |
| | `main` (`5785ea15`) | 1* | 4 | 1,162,163,375 | 526.5986 | — | 526.354 | 452.9 | 1.04x | 2,795.1 / 2,842.1 | `38f6f42d43e8` |

*\*Single warm-up/parity/memory reference run on `video`; consistent with Step M2's 5-run quiet ordinary-page calibration of `5785ea15` (`523.95 s [523.46..525.38]`).*

### Pairwise ratios (`95482ad / d65d7b4` across `#112`, and `main / 95482ad` across Step H5)

| board | `95482ad / d65d7b4` wall | verdict | exp ratio | `ns/exp` ratio | paired wall ratios | `main / 95482ad` wall | verdict |
|---|---:|---|---:|---:|---|---:|---|
| `multichannel_mixer-unrouted` | 0.987x | not resolved | 0.697x | **1.402x** | 0.898, 0.988, 0.950 | 0.946x | not resolved |
| `kit-dev-coldfire-xilinx_5213` | **1.150x** | resolved slower | 0.610x | **1.887x** | 1.115, 1.152, 1.159 | **0.964x** | resolved faster (-3.6%) |
| `glasgow_revC` | **2.132x** | resolved slower | 1.372x | **1.557x** | 2.120, 2.150, 2.137 | 1.002x | not resolved |
| `video` | **3.099x** | resolved slower | 1.613x | **1.923x** | 3.072, 3.095, 3.099 | 0.986x | single-run ref |

*(Note: peak memory on `multichannel_mixer-unrouted` varies by ~53 MiB between runs (`787–894 MiB`) because 32 lazy worker `Ctx` structs are touched only when a worker wins a multi-net batch task; `video` and `coldfire` hit their 2048 MiB scratch cap deterministically and stay within `< 1 MiB` across rounds.)*

---

## 2. Expansions and `ns/expansion` by phase (`d65d7b4` -> `95482ad` -> `main`)

Median phase seconds and `ns/exp` across the interleaved runs (`phase_breakdown.json` has min/max, searches, work counters, and pass-by-pass `negotiate 1..N` for every board and arm).

### `video` (`172.10 s -> 533.77 s` / `main 526.35 s`)

| phase | `d65d7b4` exp | `d65d7b4` s (`ns/exp`) | `95482ad` exp | `95482ad` s (`ns/exp`) | `ns/exp` ratio | `main` s (`ns/exp`) |
|---|---:|---:|---:|---:|---:|---:|
| `static build` | 0 | 0.659 (—) | 0 | 0.736 (—) | — | 0.704 (—) |
| `negotiate` (15 -> 38 passes) | 510,705,762 | 103.551 (**202.8**) | 913,937,936 | 370.200 (**405.1**) | **1.998x** | 365.509 (399.9) |
| `endgame` | 58,963,135 | 14.491 (**245.8**) | 59,679,573 | 30.574 (**512.3**) | **2.084x** | 30.150 (505.2) |
| `second chance` | 93,837,078 | 32.409 (**345.4**) | 110,362,431 | 75.704 (**686.0**) | **1.986x** | 73.991 (670.4) |
| `cleanup` | 51,528,292 | 14.137 (**274.4**) | 71,219,047 | 42.306 (**594.0**) | **2.165x** | 41.855 (587.7) |
| `via pair removal` | 559,657 | 0.458 (819.1) | 1,015,336 | 0.859 (845.9) | 1.033x | 0.825 (812.9) |
| `layer-change reroute` | 4,925,502 | 6.161 (1,250.8) | 5,949,052 | 13.638 (2,292.4) | **1.833x** | 13.150 (2,210.4) |
| `smoothing` + `verify` + `export` | 0 | 0.141 (—) | 0 | 0.178 (—) | — | 0.170 (—) |
| **Total router** | **720,519,426** | **172.098 (238.8)** | **1,162,163,375** | **533.770 (459.3)** | **1.923x** | **526.354 (452.9)** |

### `kit-dev-coldfire-xilinx_5213` (`50.81 s -> 58.44 s` / `main 56.34 s`)

| phase | `d65d7b4` exp | `d65d7b4` s (`ns/exp`) | `95482ad` exp | `95482ad` s (`ns/exp`) | `ns/exp` ratio | `main` s (`ns/exp`) |
|---|---:|---:|---:|---:|---:|---:|
| `static build` | 0 | 0.391 (—) | 0 | 0.417 (—) | — | 0.391 (—) |
| `negotiate` (16 -> 23 passes) | 100,970,932 | 22.020 (**218.1**) | 91,432,287 | 41.820 (**457.4**) | **2.097x** | 40.334 (441.1) |
| `endgame` | 5,463,532 | 1.318 (241.2) | 1,779,859 | 0.784 (440.7) | 1.827x | 0.681 (382.6) |
| `second chance` | 26,871,276 | 8.293 (308.6) | 1,674,380 | 1.604 (**957.8**) | **3.104x** | 1.496 (893.2) |
| `repair` | 41,961,775 | 13.338 (317.9) | 3,910,759 | 3.455 (**883.5**) | **2.779x** | 3.156 (807.0) |
| `cleanup` | 13,108,799 | 3.280 (250.2) | 13,498,919 | 6.038 (447.3) | 1.788x | 5.912 (438.0) |
| `cleanup second chance` | 0 | — | 1,433,597 | 1.274 (888.7) | — | 1.255 (875.7) |
| `via pair removal` | 291,617 | 0.242 (828.6) | 305,456 | 0.183 (599.8) | 0.724x | 0.196 (642.8) |
| `layer-change reroute` | 1,646,246 | 1.518 (922.0) | 1,992,337 | 2.737 (1,373.9) | 1.490x | 2.897 (1,454.1) |
| **Total router** | **190,314,177** | **50.805 (266.9)** | **116,027,594** | **58.435 (503.6)** | **1.887x** | **56.344 (485.6)** |

### `glasgow_revC` (`50.26 s -> 107.37 s` / `main 107.55 s`)

| phase | `d65d7b4` exp | `d65d7b4` s (`ns/exp`) | `95482ad` exp | `95482ad` s (`ns/exp`) | `ns/exp` ratio | `main` s (`ns/exp`) |
|---|---:|---:|---:|---:|---:|---:|
| `negotiate` | 169,811,201 | 30.659 (**180.6**) | 270,980,306 | 76.986 (**284.1**) | **1.573x** | 76.981 (284.1) |
| `endgame` | 5,780,564 | 1.031 (178.4) | 690,414 | 0.211 (305.9) | 1.715x | 0.205 (296.4) |
| `second chance` | 25,505,996 | 5.503 (215.8) | 12,117,725 | 3.748 (309.3) | 1.433x | 3.825 (315.7) |
| `repair` | 47,085,883 | 10.886 (**231.2**) | 55,835,359 | 23.181 (**415.2**) | **1.796x** | 23.013 (412.2) |
| `cleanup` | 3,020,538 | 0.831 (275.2) | 5,322,212 | 1.512 (284.0) | 1.032x | 1.575 (296.0) |
| `layer-change reroute` | 857,313 | 0.921 (1,074.0) | 905,723 | 1.379 (1,522.3) | 1.417x | 1.351 (1,491.7) |
| **Total router** | **252,093,954** | **50.255 (199.3)** | **345,891,501** | **107.374 (310.4)** | **1.557x** | **107.548 (310.9)** |

### `multichannel_mixer-unrouted` (`0.857 s -> 0.837 s` / `main 0.784 s`)

| phase | `d65d7b4` exp | `d65d7b4` s (`ns/exp`) | `95482ad` exp | `95482ad` s (`ns/exp`) | `ns/exp` ratio | `main` s (`ns/exp`) |
|---|---:|---:|---:|---:|---:|---:|
| `static build` | 0 | 0.086 (—) | 0 | 0.091 (—) | — | 0.091 (—) |
| `negotiate` | 3,858,093 | 0.604 (156.6) | 2,592,899 | 0.560 (215.8) | 1.378x | 0.547 (210.9) |
| `cleanup` | 556,207 | 0.108 (193.6) | 483,472 | 0.137 (282.8) | 1.461x | 0.128 (265.2) |
| `via pair removal` | 63,834 | 0.019 (300.1) | 106,634 | 0.025 (230.2) | 0.767x | 0.025 (237.5) |
| **Total router** | **4,565,846** | **0.857 (187.6)** | **3,183,005** | **0.837 (262.9)** | **1.402x** | **0.784 (246.4)** |

---

## 3. Step S11 / Decision 32 stop-rule menu translated to exclusive-slot PC seconds

Using M5's exact cumulative measured median negotiation seconds for passes `1..K` on `95482ad` (exact because S11's pure stop rule executes byte-identical passes `1..K`) plus M5's measured per-phase `ns/exp` on `95482ad` for post-negotiation phases (`phase_breakdown.json` holds all 22 verified menu entries and all 20 `video` + 12 `coldfire` checkpoints). At baseline `K = 38`, the estimator predicts `532.8 s` against measured `533.8 s` (`0.2%` calibration residual).

| representative rule (`W=4, P_min=10` unless noted) | `video` stop pass | `video` KiCad routed (Δ) | `video` est. router s (`neg + post`) | `video` est. saved s (%) | est. PC s / traded conn | `coldfire` impact |
|---|---:|---:|---:|---:|---:|---|
| `yield_w3_m8M_p10` | 11 | 1416/1458 (-8) | 267.0 s (`132.2 + 134.8`) | 266.7 s (50.0%) | 33.3 s | untouched |
| `yield_w4_m12M_p10` (`M=12M..15M`) | 15 | 1415/1458 (-9) | 310.8 s (`172.1 + 138.7`) | 223.0 s (41.8%) | 24.8 s | untouched |
| `yield_w4_m25M_p10` (`M=25M..30M`) | 17 | 1419/1458 (-5) | 311.5 s (`190.5 + 121.0`) | 222.2 s (41.6%) | 44.5 s | untouched |
| `yield_w4_m20M_p10` (`M=20M`) | 16 | 1422/1458 (-2) | 324.0 s (`181.5 + 142.5`) | 209.8 s (39.3%) | 104.9 s | untouched |
| **`yield_w4_m40M_p10` (`M=40M`, zero-loss)** | **25** | **1424/1458 (+0)** | **384.1 s (`261.7 + 122.4`)** | **149.7 s (28.0%)** | — | untouched |
| `yield_w5_m40M_p10` (`W=5, M=40M`, Pareto+) | 29 | 1428/1458 (+4) | 443.8 s (`295.3 + 148.4`) | 90.0 s (16.9%) | — | untouched |
| `yield_w4_m50M_p10` (`M=50M..80M`, Pareto+) | 30 | 1425/1458 (+1) | 448.9 s (`303.2 + 145.7`) | 84.9 s (15.9%) | — | untouched |
| `baseline_default` (`M=100M`) | 38 | 1424/1458 (+0) | 532.8 s (meas. 533.8 s) | 0.0 s (0.0%) | — | untouched |

---

## 4. Symbolized active-CPU stack profiles (`d65d7b4` vs `main` `5785ea15`)

Captured using `win_video_prof` (`QueryThreadCycleTime > 50k` cycles active-thread gate + `StackWalk64`) and symbolized with `llvm-symbolizer --inlining=true --demangle` on `-O3 -DNDEBUG -g -gcodeview` `/DEBUG:FULL` builds (`1 ms` interval on `mixer`/`coldfire`/`glasgow_revC`, `2 ms` interval on `video`). Unclassified `other_in_exe` is `0.69%–1.82%` across all 4 boards (`98.2%–99.3%` attributed).

### Component shift across `#112` (`d65d7b4` -> `main` `5785ea15`, % of active CPU samples)

| component | `video` `d65d7b4 -> main` | `coldfire` `d65d7b4 -> main` | `glasgow_revC` `d65d7b4 -> main` | `mixer` `d65d7b4 -> main` |
|---|---:|---:|---:|---:|
| *Active samples* | *39,174 -> 118,743* | *14,349 -> 16,064* | *14,727 -> 30,893* | *223 -> 220* |
| **S1: `#112` exact-copper checks (total)** | **0.00% -> 44.20%** | **0.00% -> 41.98%** | **0.00% -> 26.10%** | **0.00% -> 11.82%** |
| `search_window` core A* loop | 42.73% -> 26.02% | 38.79% -> 24.38% | 46.23% -> 35.08% | 39.91% -> 26.82% |
| **S3: `RadixHeap` open list** | 16.93% -> **8.93%** | 16.36% -> **9.11%** | 20.17% -> **13.71%** | 20.63% -> **14.09%** |
| `via_check` disk occupancy scan | 12.63% -> 6.36% | 6.85% -> 3.85% | 5.29% -> 4.45% | 5.83% -> 7.73% |
| Obstacle-aware heuristics (build + lookup) | 12.14% -> 5.45% | 14.70% -> 4.12% | 3.74% -> 2.29% | 1.35% -> 4.09% |
| **S2: `route_connection` tree scans** | 1.50% -> **1.03%** | 2.57% -> **2.46%** | 3.62% -> **4.11%** | 1.79% -> **1.36%** |
| Static obstacle legality | 1.47% -> 0.93% | 2.64% -> 1.89% | 5.80% -> 4.32% | 1.35% -> 2.73% |
| `track_occ_disk` (multi-class track disk) | 0.53% -> 0.01% | 3.60% -> 2.63% | 0.00% -> 0.00% | 0.45% -> 0.00% |
| `stamp_net` | 2.63% -> 1.62% | 3.71% -> 2.12% | 1.98% -> 1.33% | 6.73% -> 3.18% |
| `FastDiv` coordinate decoding | 1.93% -> 1.16% | 2.37% -> 1.89% | 2.97% -> 2.40% | 1.35% -> 2.73% |
| `via_walk` (`recent_via_near`) | 1.32% -> 0.79% | 0.43% -> 0.31% | 0.65% -> 0.42% | 0.00% -> 0.00% |
| `make_corridor` | 0.74% -> 0.47% | 1.19% -> 0.82% | 1.71% -> 1.26% | 0.00% -> 0.91% |
| OS / CRT / `WorkerPool` sync | 2.58% -> 1.65% | 2.31% -> 1.88% | 3.09% -> 2.39% | 17.04% -> 20.91% |
| Other (`search_memo`, `conflicts`, misc) | 2.88% -> 1.36% | 4.49% -> 2.57% | 4.75% -> 2.14% | 3.59% -> 3.63% |

### Inside S1 (`#112` exact-copper checks) on `main`: sub-components and callers

| S1 breakdown (% of all active CPU on `main`) | `video` | `coldfire` | `glasgow_revC` | `mixer` |
|---|---:|---:|---:|---:|
| **Total S1** | **44.20%** | **41.98%** | **26.10%** | **11.82%** |
| *Sub-component:* `s1_exact_rim_geom` (`kr::norm`, `dist_point_segment`, `dist_segment_segment`, item lambdas) | **20.98%** | **24.03%** | **14.96%** | 8.64% |
| *Sub-component:* `s1_exact_rim_index` (`std::lower_bound` / `any_exact_item` per-net 16x16 scan) | **13.45%** | **10.73%** | **4.56%** | 1.82% |
| *Sub-component:* `s1_exact_rim_netloop` (`O(N_nets)` loop + `boxes_overlap` + `net_stamped_`) | **7.40%** | **5.39%** | **3.80%** | 0.91% |
| *Sub-component:* `s1_exact_rim_vec_alg` (MSVC `vector_algorithms.cpp` from `std::min/max({...})` in `geometry.cpp`) | **2.33%** | **1.79%** | **2.74%** | 0.45% |
| *Sub-component:* `s1_build_exact_items` (index build in `stamp_net`) | 0.03% | 0.04% | 0.03% | 0.00% |
| *Caller:* `via_check` -> `vertex_exact_conflict` (`router_search.cpp:776,807`) | **25.30%** | **21.96%** | **9.12%** | 10.91% |
| *Caller:* `search_window` diagonal move -> `segment_exact_conflict` (`router_search.cpp:1577`) | **18.44%** | **10.82%** | **16.18%** | 0.45% |
| *Caller:* `track_occupancy` -> `vertex_exact_conflict` (`router_search.cpp:687,692`) | 0.03% | **8.53%** | 0.00% | 0.00% |
| *Caller:* `vertex_conflict` + `build_exact_items` + other | 0.42% | 0.67% | 0.80% | 0.45% |

**S1 share by routing phase on `main`:**
- `video`: `negotiate` **44.3%**, `endgame` **46.3%**, `second_chance` **41.0%**, `cleanup` **53.2%**, `via_reduce` **46.4%**.
- `coldfire`: `negotiate` **42.4%**, `endgame` **38.0%**, `second_chance` **45.1%**, `repair` **45.8%**, `cleanup` **42.0%**, `via_reduce` **42.3%**.
- `glasgow_revC`: `negotiate` **28.0%**, `second_chance` **21.9%**, `repair` **21.8%**, `cleanup` **20.9%**, `via_reduce` **22.5%**.

### Inside S3 (`RadixHeap`) on `main` (% of all active CPU)

| `RadixHeap` sub-part | `video` | `coldfire` | `glasgow_revC` | `mixer` |
|---|---:|---:|---:|---:|
| **Total `RadixHeap`** | **8.93%** | **9.11%** | **13.71%** | **14.09%** |
| `pop` refill: bucket redistribution (`vector::_Emplace` + loop) | 4.41% | 4.51% | 7.14% | 5.91% |
| `pop` refill: minimum scan (`astar_heap.hpp:171-176`) | 1.56% | 1.54% | 2.72% | 1.82% |
| `push` (`RadixHeap::push`) | 1.69% | 1.81% | 2.07% | 2.73% |
| `pop` fast-path + other | 1.27% | 1.24% | 1.78% | 3.64% |

### Top 10 hottest source lines on `video / main` (`118,743` samples)

| rank | % CPU | samples | source line | component |
|---:|---:|---:|---|---|
| 1 | 6.58% | 7,819 | `xutility:7835` (`std::lower_bound` in `any_exact_item`) | S1 (`s1_exact_rim_index`) |
| 2 | 4.70% | 5,580 | `geometry.hpp:36` (`kr::norm` via `dist_point_segment` / `dist_segment_segment`) | S1 (`s1_exact_rim_geom`) |
| 3 | 3.19% | 3,789 | `router_search.cpp:1789` (`cx.nodes[nb].seen == cx.search_gen`, destination layer check) | `search_window_core` |
| 4 | 2.35% | 2,785 | `router_repair.cpp:234` (`boxes_overlap` inside `O(N_nets)` loop) | S1 (`s1_exact_rim_netloop`) |
| 5 | 2.08% | 2,472 | `xutility:7832` (`std::lower_bound` in `any_exact_item`) | S1 (`s1_exact_rim_index`) |
| 6 | 2.06% | 2,449 | `router_search.cpp:790` (`via_check` `site_occ_` span scan) | `via_check_disk` |
| 7 | 1.85% | 2,199 | `router_search.cpp:1554` (`nr.seen == sgen`, 8-neighbor track loop) | `search_window_core` |
| 8 | 1.62% | 1,923 | `vector:871` (`RadixHeap` bucket `push_back`) | S3 (`radix_heap`) |
| 9 | 1.44% | 1,713 | `vector:846` (`RadixHeap` bucket `push_back`) | S3 (`radix_heap`) |
| 10 | 1.40% | 1,666 | `router_search.cpp:1779` (`cx.sites[c].own` check before via expansion) | `search_window_core` |

---

## 5. Ranked list of where the router's time goes on `main` (`5785ea15`)

Ranked by total estimated router seconds across the 4 profiled boards (`video 526.35 s + glasgow_revC 107.55 s + coldfire 56.34 s + multichannel_mixer-unrouted 0.78 s = 691.03 s`):

| rank | component | 4-board est. s (% of 691.0 s) | `video` | `glasgow_revC` | `coldfire` | `mixer` | actionable next step |
|---:|---|---:|---:|---:|---:|---:|---|
| **1** | **S1: `#112` exact-copper rim & diagonal checks** | **284.46 s (41.17%)** | **44.20%** | **26.10%** | **41.98%** | **11.82%** | **Step S1 (highest priority):** replace `O(N_nets)` + per-net `lower_bound` with a board-wide block index (eliminating `20.85%` on `video` / `16.12%` on `coldfire`), add integer-cell AABB / squared-distance pre-reject before `kr::norm`/`dist_segment_segment` (attacking `20.98%` / `24.03%`), and replace `std::min/max({...})` in `src/geometry.cpp:94,120` (free `1.8%–2.7%` on Windows). Must cover **both** `vertex_exact_conflict` and `segment_exact_conflict`! |
| **2** | **`search_window` core A* loop (`NodeRec` DRAM/LLC)** | **188.63 s (27.30%)** | 26.02% | 35.08% | 24.38% | 26.82% | Memory-latency bound (`NodeRec` random loads on `router_search.cpp:1554,1789`). Best attacked by **cutting expansions** (Step S11/S12 negotiation stop rule: `-28%` to `-39%` on `video`; **Step R1** conflict-graph path reuse; **Step R2** long segments / free rectangles) and **parallelism** (Steps S5–S8 `--wide-batch` + S6 parallel repair). |
| **3** | **S3: `RadixHeap` open list** | **66.99 s (9.69%)** | 8.93% | 13.71% | 9.11% | 14.09% | **Step S3 (medium priority; rises to ~16–20% after S1):** tracking bucket minimum on insertion targets `1.54%–2.72%` today (~`2.5%–4.5%` post-S1). Bigger piece (`4.41%–7.14%`) is bucket redistribution `push_back` during `pop()` refill. |
| **4** | **`via_check` disk occupancy scan** | **40.49 s (5.86%)** | 6.36% | 4.45% | 3.85% | 7.73% | Scanning `site_occ_` / `count_m_` over the via disk (`router_search.cpp:784-803`). Rises to ~11% on `video` post-S1. |
| **5** | **Obstacle-aware heuristics (`Coarse` + `FineBackward`)** | **33.50 s (4.85%)** | 5.45% | 2.29% | 4.12% | 4.09% | Mostly heuristic build (`4.56%` on `video`), concentrated in post-negotiation `second_chance`/`cleanup`/`endgame` (rises to ~10% post-S1). |
| **6** | **OS / CRT / `WorkerPool` sync & external** | **12.48 s (1.81%)** | 1.65% | 2.39% | 1.88% | 20.91% | Negligible on large boards (`< 2.4%`); startup/worker-wake share on 1-second `mixer`. |
| **7** | **S2: `route_connection` tree scans & `dist_to_pad`** | **11.24 s (1.63%)** | 1.03% | 4.11% | 2.46% | 1.36% | **Step S2 (low priority):** only `1.03%` on `video` (`2.46%` `coldfire`, `4.11%` `glasgow_revC`) since PR #78 fixed `std::max({...})`. Worth doing only if trivially clean and after S1. |
| **8** | **`stamp_net`** | **11.18 s (1.62%)** | 1.62% | 1.33% | 2.12% | 3.18% | Grid stamping & history updates; `build_exact_items` inside it is only `0.03%–0.04%`. |
| **9** | **Other (`search_memo`, `conflicts`, `batch_driver`, misc)** | **10.94 s (1.58%)** | 1.36% | 2.14% | 2.57% | 3.63% | Distributed across minor bookkeeping paths. |
| **10** | **Static obstacle legality (`edge_blocker` / `exact_ok`)** | **10.63 s (1.54%)** | 0.93% | 4.32% | 1.89% | 2.73% | Highest on fine-pitch/dense `glasgow_revC` (`4.32%`). |
| **11** | **`FastDiv` coordinate decoding** | **9.77 s (1.41%)** | 1.16% | 2.40% | 1.89% | 2.73% | Corridor/grid coordinate division (`astar_heap.hpp:218`). |
| **12** | **`via_walk` (`recent_via_near`)** | **4.78 s (0.69%)** | 0.79% | 0.42% | 0.31% | 0.00% | Already shrunk by O(1) `since_via` guard. |
| **13** | **`make_corridor`** | **4.30 s (0.62%)** | 0.47% | 1.26% | 0.82% | 0.91% | Coarse corridor construction. |
| **14** | **`track_occ_disk` (multi-class track disk)** | **1.53 s (0.22%)** | 0.01% | 0.00% | 2.63% | 0.00% | Multi-class boards only (`coldfire` `2.63%`). |

### Implications for downstream roadmap steps

- **Step S1 (do first!):** Exact, byte-identical optimization with a **41%–44% ceiling on `video` and `coldfire`** and **26% on `glasgow_revC`** (nearly **2x faster** on the big boards with zero routing change!). Must optimize the shared spatial lookup + geometry fast-reject + `geometry.cpp` `std::min/max` for **both** `vertex_exact_conflict` and `segment_exact_conflict` (not `via_check` alone). Notice also that on larger future boards (2x–16x tiled `video`, Step S14), `vertex_exact_conflict` and `segment_exact_conflict`'s current `O(N_nets)` net loop scales linearly with net count `N` — replacing it with an `O(1)` spatial block lookup prevents super-linear slowdown on multi-thousand-net boards.
- **Step S11 -> S12 (second, parallel with S1):** `video`'s negotiation tail (`passes 16..38`) burns `150 s` (`M = 40M`, zero lost connections) to `210 s` (`M = 20M`, `-2` connections) in exclusive-slot PC seconds; combined with S1, `video` drops from `526 s` into the `~180–230 s` range even before `--wide-batch` (Steps S5–S8).
- **Step S3 (third, after S1):** Worth prototyping only after S1 lands (when `RadixHeap` returns to ~16–20%); target both bucket-min tracking (`1.5%–2.7%` today) and `pop()` refill redistribution (`4.4%–7.1%` today).
- **Step S2 (deprioritize):** At `1.03%` on `video` and `1.63%` overall, S2 cannot move total runtime significantly; keep low priority.
- **Steps R1 / R2 / R3 (research screens):** Once S1 removes the `#112` overhead, `search_window` core + `RadixHeap` + `via_check_disk` + `heuristics` (~88% of remaining time) all scale directly with A* expansions. R1 (conflict-graph path reuse across repeated negotiation passes: `negotiate` is `69%–72%` of router time on all 4 boards!) and R2 (long segments / free rectangles in costly windows) directly attack that expansion volume.

## Files in this folder

- `ab_timing.json`: complete M2-protocol per-run and summary timing, power-plan verification, peak memory (`PeakWorkingSetSize`, `PeakPagefileUsage`), `.ses` SHA-256 hashes, and pairwise ratios across all 4 boards.
- `phase_breakdown.json`: per-board, per-arm, per-phase expansions, searches, median/min/max seconds, `ns/expansion`, pass-by-pass `negotiate 1..N` timing, work counters, and Step S11 / Decision 32 PC-seconds translation.
- `stacks_summary.json`: symbolized active-CPU stack profiles (`d65d7b4` vs `main` `5785ea15`) for all 4 boards, S1 sub-components and callers, S3 `RadixHeap` sub-breakdown, top 30 leaf lines, top 35 inclusive functions, and the 4-board ranked hotspot table.
- `README.md`: this report.
