# Why `video` runs on one thread: concurrency and active-CPU profile on Lee's PC (2026-11-22)

Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, Windows 11 Pro, Clang 23.1.6 `-O3 -DNDEBUG -g -gcodeview -ffp-contract=off`, `--large-pages`, KiCad 10.0.8 `video.dsn` with project rules `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0`), against `main` at `54edc04` (no router code changes).

Raw files in this folder:
- [video_prof.json](video_prof.json) — `hyperroute --profile-nets --profile-searches 50 --large-pages` (`131.83 s`, `1360/1471`, `715,031,871` expansions; all `3,827` `(pass, batch, net)` tasks across 15 negotiation passes).
- [video_cpu_prof.json](video_cpu_prof.json) — 1 ms per-thread cycle-gated stack & concurrency sample of `video` (`155.57 s` wall, `32,769` ticks, `34,541` active samples across 4 threads).
- [video_prof_run.json](video_prof_run.json) — router JSON report of the profiled run.
- [win_video_prof.cpp](win_video_prof.cpp) — Windows profiler source (`QueryThreadCycleTime` + `StackWalk64`; build with `cl /O2 /std:c++17 /EHsc /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS win_video_prof.cpp /link dbghelp.lib winmm.lib`).
- [analyze_video.py](analyze_video.py) — reproduces the batch-ceiling and concurrency tables from the committed JSONs (and leaf symbolization when given the matching PDB/binary).

**Two cautions on scope:**
1. Every ceiling below is computed from **one profiled run of one board (`video`)**.
2. The `19.90x` full-pass ceiling assumes **zero synchronization/memory overhead and zero conflicts between concurrent nets**, so it is an upper bound on what net-level parallelism can ever reach, not a forecast.

## 1. Live concurrency histogram (`video_cpu_prof.json`, default 4 workers)

| active threads per 1 ms tick | ticks | share of wall time |
|---|---:|---:|
| `0` active threads | 15 | 0.05% |
| **`1` active thread** | **31,411** | **95.86%** |
| `2` active threads | 1,032 | 3.15% |
| `3` active threads | 178 | 0.54% |
| `4` active threads | 133 | 0.41% |

- **Cycles:** routing thread (`main_tid`) executed **90.13%** of all CPU cycles; workers 1–3 combined executed **9.87%** (`total / main = 1.109x`).
- **By phase:** even inside `negotiate 1..15` (`66.84%` of active CPU), **89.8%** of ticks had only 1 thread active (`main_tid` held `87.1%` of samples). Post-negotiation (`second chance` `15.76%`, `cleanup` `7.83%`, `endgame` `6.82%`, `static_build` `0.22%`) ran **100.0%** single-threaded (`30.6%` of active CPU, `32.4%` of wall time; `repair` spent `0` because `second chance` exhausted the work budget).

## 2. Structural cause: why 4 workers and 32 workers give the same ~1.03x

From all `3,827` net tasks across `2,619` batches in [video_prof.json](video_prof.json):

- **Amdahl ceiling of the current disjoint `net_window()` batches (zero overhead):**
  - `4` workers: **1.0786x** on negotiation, **1.0549x** whole-run.
  - `32` workers: **1.0792x** on negotiation, **1.0553x** whole-run (**+0.040% difference** — ~60 ms out of 148 s).
  - `inf` workers: **1.0792x** on negotiation, **1.0553x** whole-run.
- **Batch size distribution:**
  - `size = 1`: `2,081 / 2,619` batches (`79.5%`), **`391,040,002 / 510,705,762` exp (`76.6%`)**.
  - `size = 2..4`: `453` batches, `108,569,470` exp (`21.3%`) — so **`97.8%` of negotiation expansions sit in batches of size `<= 4`**, leaving workers 5..32 almost nothing to run.
  - `size >= 5`: `85` batches, `11,096,290` exp (`2.2%`).
- **Within-batch straggler skew:** across the `538` multi-net batches (`size >= 2`, `23.4%` of negotiation expansions), **`68.7%` of expansions belong to the single heaviest net** (`119.7M` sum -> `82.2M` critical path = `1.46x` ceiling within multi-net batches).
- **The `net_window()` + `2.92:1` aspect-ratio trap:** `video`'s grid is `3445 x 1181` cells (`4,068,545` cells/layer). `net_window()` (`src/router_negotiate.cpp`) inflates every pad bounding box by `max(30, 0.5 * span)` in **both** X and Y, so any horizontal bus net spanning half the board explodes to 100% of board height and width. **All 15 costliest nets in negotiation have `net_window() = 100.0%` of the board** — even `/X_CLK`, whose actual route is `9.8%` and actual search read box is `12.0%`. Across all 3,827 tasks, `net_window()` averages `39.9%` of the board (`p75 = 81.0%`, `p90 = 100.0%`; median `2.63x` and `p90 = 5.96x` larger than the actual `read` box). `kLookahead = 256` is not the bottleneck (infinite lookahead produces the exact same `2,619` batches).
- **Item 12 `--first-pass-at-once` CPU overhead (from PR #75's 32-worker PC A/B, `bench/sweeps/2026-11-22_item12-first-pass/`):** giving `video` 32 workers (`--max-scratch-mb 16384 --first-pass-at-once`) made 31 workers lazily allocate and first-touch full-grid `Ctx` buffers during `negotiate 1`, raising `negotiate 1` `worker_busy_seconds` sum from `4.25 s` to `21.38 s` (`+17 s` CPU) for a `2.08 s` wall reduction on pass 1 (`4.08 s -> 2.00 s`), while passes 2–15 stayed at `1.02x–1.05x`.

## 3. Counterfactual batching ceilings on `video` (feeds items 12 and 13)

| strategy across all 15 negotiation passes (`3,827` net tasks) | batches | avg nets/batch | neg ceiling (upper bound) | whole-run ceiling (1t post-neg) |
|---|---:|---:|---:|---:|
| 1. Current `net_window()` (`kLookahead = 256`) | 2,619 | 1.46 | 1.08x | 1.06x |
| 2. Current `net_window()` (infinite lookahead) | 2,619 | 1.46 | 1.08x | 1.06x |
| 3. Oracle exact `read ∪ route_old ∪ route_new` box | 1,639 | 2.33 | 1.30x | 1.20x |
| 4. Oracle `route_old ∪ route_new` box only | 1,374 | 2.79 | 1.39x | 1.25x |
| 5. No box check (all nets of a pass concurrently) | 15 | 255.1 | **19.90x** | **3.11x** |

Even a perfect oracle for disjoint boxes reaches only `1.30x` on negotiation (`1.20x` whole-run) because `video`'s PCI/RAM/video buses genuinely cross the same central corridor (`mean read = 13.9%`, `p75 = 28.7%` of board). Conversely, no single net dominates a pass (`+5V` `4.93%`, `GND` `3.23%`, `/GREEN_OUT` `1.54%`), so overlapping-net parallelism across passes 2–15 has a `19.90x` upper bound on negotiation (and `3.11x` whole-run until item 13 covers `second chance`, `cleanup`, and `endgame`).

## 4. Active-CPU breakdown of the hot thread (`video_cpu_prof.json`, `34,541` samples)

| component | all phases | `negotiate` (`66.8%`) | `second chance` (`15.8%`) | `cleanup` (`7.8%`) | `endgame` (`6.8%`) |
|---|---:|---:|---:|---:|---:|
| `search_window` A* core | 33.77% | 38.60% | 25.25% | 22.73% | 32.41% |
| `RadixHeap` open list | 17.43% | 18.54% | 15.32% | 16.04% | 19.94% |
| `route_connection` `dist_to_pad` (`std::max({...})` + tree scan) | **14.42%** | **19.63%** | 2.04% | 10.64% | 1.99% |
| `via_check` (`site_occ_` span scan) | 11.94% | 11.01% | 17.39% | 14.12% | 10.73% |
| `CoarseHeuristic` + `FineBackwardHeuristic` (`build` + `lookup`) | 9.31% | 0.00% | **34.18%** | **28.68%** | **24.53%** |
| `FastDiv` (`decode` / `div_cf_`) | 2.30% | 3.01% | 0.55% | 1.48% | 1.15% |
| Obstacle legality (`edge_blocker`, `exact_ok`, `static_ok`) | 2.25% | 3.01% | 0.28% | 0.92% | 0.42% |
| `stamp_net` | 2.19% | 2.64% | 0.92% | 2.22% | 1.40% |
| `WorkerPool` sync / OS / external CRT | 2.50% | 0.05% | — | — | — |
| `via_walk`, `make_corridor`, `batch_driver`, `search_memo`, `conflicts`, other | 3.89% | 3.51% | 4.07% | 3.17% | 7.43% |

- **Windows `std::max(std::initializer_list<double>)` hotspot (`10.38%` + `0.68%`):** `src/router_search.cpp:2121-2122` (`dist_to_pad`, called twice per vertex across the entire growing `tree` of `GND`/`+5V`) and `:1927` (`make_corridor`) call `std::max({0.0, ...})`. Under MSVC's STL, that overload dispatches to a non-inlined library routine (`__std_max_element_8` / `_Byte_length` in `vector_algorithms.cpp`), accounting for `10.38%` of `video`'s total active CPU (`+0.68%` in `make_corridor`) and explaining the `10–15%` `vector_algorithms.cpp` side finding earlier seen on `coldfire`.
- **Single hottest line:** `src/router_search.cpp:661` (`via_check`'s `site_occ_` span max loop) at `4.65%` of total active CPU (`7.07%` of `second chance`).
- **Post-negotiation heuristic cost:** `CoarseHeuristic` + `FineBackwardHeuristic` build and lookup account for `34.2%` of `second chance`, `28.7%` of `cleanup`, and `24.5%` of `endgame` (`9.31%` overall).
