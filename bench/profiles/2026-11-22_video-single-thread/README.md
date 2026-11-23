# Why `video` runs on one thread: concurrency and active-CPU profile on Lee's PC (2026-11-22)

Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, Windows 11 Pro, Clang 23.1.6 `-O3 -DNDEBUG -g -gcodeview -ffp-contract=off`, `--large-pages`, KiCad 10.0.8 `video.dsn` with project rules `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0`). `video_prof.json` ran on `main` `54edc04` (`1360/1471`, `715,031,871` expansions); `video_cpu_prof.json` and `video_prof_run.json` ran the `RelWithDebInfo` build of `archive/item-30-integer-costs` (`f4d2310`) with `-DKR_INT_COSTS=OFF` (exact same `float` code path, `1360/1471`, `715,031,871` expansions; inactive `#ifdef KR_INT_COSTS` blocks shift line numbers in `src/router_search.cpp`, noted below).

Raw files in this folder:
- [video_prof.json](video_prof.json) — `hyperroute --profile-nets --profile-searches 50 --large-pages` (`131.83 s` wall: `89.90 s` / `68.2%` negotiation, `41.94 s` / `31.8%` non-negotiation including `0.50 s` in zero-expansion phases; `1360/1471`, `715,031,871` expansions; all `3,827` `(pass, batch, net)` tasks across 15 negotiation passes).
- [video_cpu_prof.json](video_cpu_prof.json) — cycle-gated stack & concurrency sample of `video` (`155.57 s` wall, `32,769` profiler ticks averaging `4.75 ms/tick`, `34,541` active samples across 4 threads).
- [video_prof_run.json](video_prof_run.json) — router JSON report of the profiled run.
- [win_video_prof.cpp](win_video_prof.cpp) — Windows profiler source (`QueryThreadCycleTime` + `StackWalk64`; build with `cl /O2 /std:c++17 /EHsc /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS win_video_prof.cpp /link dbghelp.lib winmm.lib`). Updated after capture to also emit per-bucket elapsed microseconds (`concurrency_wall_us`) beside tick counts (`concurrency_hist`) and to record cumulative `QueryThreadCycleTime` directly on discovery, every poll (including exited threads), and process exit rather than accumulating only `> 50,000`-cycle poll deltas.
- [analyze_video.py](analyze_video.py) — reproduces the expansion-work estimates and concurrency tables from the committed JSONs (and leaf symbolization when given the matching PDB/binary).

**Three cautions on scope and methodology:**
1. Every estimate below is computed from **one profiled run of one board (`video`)**.
2. The batch and counterfactual ratios (`1.08x`, `1.30x`, `19.90x`, `3.11x`) are **expansion-work speedup estimates assuming uniform wall cost per A* expansion**, not exact wall-time bounds. In `video_prof.json`, negotiation averages `176.0 ns/exp` (`89.90 s` / `510.7M` exp) while post-negotiation averages `202.8 ns/exp` (`41.43 s` / `204.3M` exp, plus `0.50 s` in zero-expansion phases), and the CPU breakdown below shows `13.83%` of active CPU in `route_connection` tree scanning outside the expansion loop. In addition, the `19.90x` full-pass estimate assumes **zero synchronization/memory overhead and zero conflicts between concurrent nets**, so it is an upper-bound expansion-work estimate, not a forecast.
3. In [video_cpu_prof.json](video_cpu_prof.json), each poll counts threads that accumulated `> 50,000` cycles since the previous check, then performs synchronous stack walks for every active thread before calling `Sleep(1)` (averaging `4.75 ms/poll` over `155.57 s`). Because each poll measures cycle activity over a variable-length polling window rather than simultaneous instantaneous execution, and multi-thread polls span slightly longer intervals due to more stack walks, the histogram percentages below are **per-poll cycle-activity shares**, not exact wall-time or instantaneous-concurrency shares (they slightly under-represent multi-thread intervals). The recorded `QueryThreadCycleTime` totals in [video_cpu_prof.json](video_cpu_prof.json) (`90.13%` on `main_tid`, `total / main = 1.109x`) were likewise accumulated only from poll deltas above `50,000` cycles on live threads (omitting sub-50k-cycle bursts per poll, cycles before thread discovery, and cycles after the last live-thread poll); they therefore weight active intervals by hardware cycles rather than poll duration, though they are not exact full-lifetime totals (`win_video_prof.cpp` now records cumulative `QueryThreadCycleTime` directly for future runs).

## 1. Per-poll thread cycle activity (`video_cpu_prof.json`, default 4 workers)

| threads active in poll window (`> 50k` cycles since previous poll) | polls | share of polls |
|---|---:|---:|
| `0` active threads | 15 | 0.05% |
| **`1` active thread** | **31,411** | **95.86%** |
| `2` active threads | 1,032 | 3.15% |
| `3` active threads | 178 | 0.54% |
| `4` active threads | 133 | 0.41% |

- **Hardware CPU cycles (`QueryThreadCycleTime`, `> 50k`-cycle active poll deltas in this capture):** routing thread (`main_tid`) accounted for **90.13%** of recorded active CPU cycles; workers 1–3 combined accounted for **9.87%** (`total / main = 1.109x`; see caution 3 above).
- **By phase (per-poll samples):** even inside `negotiate 1..15` (`68.22%` of active CPU samples), **88.0%** of samples came from 1-active-thread polls (`main_tid` held `85.3%` of samples). Post-negotiation (`second chance` `15.76%`, `cleanup` `7.83%`, `endgame` `6.82%`, `static_build` `0.22%`) ran **100.0%** in 1-active-thread polls (`30.6%` of active CPU samples; non-negotiation phases are `41.94 s` / `31.8%` of wall time in `video_prof.json`, with `repair` spending `0` because `second chance` exhausted the work budget).

## 2. Structural cause: why 4 workers and 32 workers give the same ~1.03x

From all `3,827` net tasks across `2,619` batches in [video_prof.json](video_prof.json):

- **Expansion-work speedup estimates of the current disjoint `net_window()` batches (uniform cost/expansion, zero overhead):**
  - `4` workers: **1.0786x** on negotiation expansions, **1.0549x** on total expansions.
  - `32` workers: **1.0792x** on negotiation expansions, **1.0553x** on total expansions (**+0.040% difference** in critical-path expansion work).
  - `inf` workers: **1.0792x** on negotiation expansions, **1.0553x** on total expansions.
- **Batch size distribution:**
  - `size = 1`: `2,081 / 2,619` batches (`79.5%`), **`391,040,002 / 510,705,762` exp (`76.6%`)**.
  - `size = 2..4`: `453` batches, `108,569,470` exp (`21.3%`) — so **`97.8%` of negotiation expansions sit in batches of size `<= 4`**, leaving workers 5..32 almost nothing to run.
  - `size >= 5`: `85` batches, `11,096,290` exp (`2.2%`).
- **Within-batch straggler skew:** across the `538` multi-net batches (`size >= 2`, `23.4%` of negotiation expansions), **`68.7%` of expansions belong to the single heaviest net** (`119.7M` sum -> `82.2M` critical path = `1.46x` expansion-work ratio within multi-net batches).
- **The `net_window()` + `2.92:1` aspect-ratio trap:** `video`'s grid is `3445 x 1181` cells (`4,068,545` cells/layer). `net_window()` (`src/router_negotiate.cpp`) inflates every pad bounding box by `max(30, 0.5 * span)` in **both** X and Y, so any horizontal bus net spanning half the board explodes to 100% of board height and width. **All 15 costliest nets in negotiation have `net_window() = 100.0%` of the board** — even `/X_CLK`, whose actual route is `9.8%` and actual search read box is `12.0%`. Across all 3,827 tasks, `net_window()` averages `39.9%` of the board (`p75 = 81.0%`, `p90 = 100.0%`; median `2.63x` and `p90 = 5.96x` larger than the actual `read` box). `kLookahead = 256` is not the bottleneck (infinite lookahead produces the exact same `2,619` batches).
- **Item 12 `--first-pass-at-once` CPU overhead (from PR #75's 32-worker PC A/B, `bench/sweeps/2026-11-22_item12-first-pass/`):** giving `video` 32 workers (`--max-scratch-mb 16384 --first-pass-at-once`) made 31 workers lazily allocate and first-touch full-grid `Ctx` buffers during `negotiate 1`, raising `negotiate 1` `worker_busy_seconds` sum from `4.25 s` to `21.38 s` (`+17 s` CPU) for a `2.08 s` wall reduction on pass 1 (`4.08 s -> 2.00 s`), while passes 2–15 stayed at `1.02x–1.05x`.

## 3. Counterfactual batching expansion-work estimates on `video` (feeds items 12 and 13)

Computed on expansion counts under a uniform cost-per-expansion assumption (not exact wall-time bounds; see caution 2 above):

| strategy across all 15 negotiation passes (`3,827` net tasks) | batches | avg nets/batch | neg exp-work estimate | whole-run exp-work estimate (1t post-neg) |
|---|---:|---:|---:|---:|
| 1. Current `net_window()` (`kLookahead = 256`) | 2,619 | 1.46 | 1.08x | 1.06x |
| 2. Current `net_window()` (infinite lookahead) | 2,619 | 1.46 | 1.08x | 1.06x |
| 3. Oracle exact `read ∪ route_old ∪ route_new` box | 1,639 | 2.33 | 1.30x | 1.20x |
| 4. Oracle `route_old ∪ route_new` box only | 1,374 | 2.79 | 1.39x | 1.25x |
| 5. No box check (all nets of a pass concurrently) | 15 | 255.1 | **19.90x** | **3.11x** |

Even a perfect oracle for disjoint boxes reaches only `1.30x` on negotiation expansion work (`1.20x` whole-run) because `video`'s PCI/RAM/video buses genuinely cross the same central corridor (`mean read = 13.9%`, `p75 = 28.7%` of board). Conversely, no single net dominates a pass (`+5V` `4.93%`, `GND` `3.23%`, `/GREEN_OUT` `1.54%`), so overlapping-net parallelism across passes 2–15 has a `19.90x` expansion-work estimate on negotiation (and `3.11x` on total expansions until item 13 covers `second chance`, `cleanup`, and `endgame`).

## 4. Active-CPU breakdown of the hot thread (`video_cpu_prof.json`, `34,541` samples)

| component | all phases | `negotiate` (`68.2%`) | `second chance` (`15.8%`) | `cleanup` (`7.8%`) | `endgame` (`6.8%`) |
|---|---:|---:|---:|---:|---:|
| `search_window` A* core | 33.91% | 37.81% | 25.99% | 22.99% | 32.50% |
| `RadixHeap` open list | 17.43% | 18.17% | 15.32% | 16.04% | 19.94% |
| `route_connection` `dist_to_pad` (`std::max({...})` + tree scan) | **13.83%** | **18.66%** | 1.21% | 10.31% | 1.44% |
| `via_check` (`site_occ_` span scan) | 11.94% | 10.78% | 17.39% | 14.12% | 10.73% |
| `CoarseHeuristic` + `FineBackwardHeuristic` (`build` + `lookup`) | 9.31% | 0.00% | **34.18%** | **28.68%** | **24.52%** |
| `FastDiv` (`decode` / `div_cf_`) | 2.30% | 2.95% | 0.55% | 1.48% | 1.15% |
| Obstacle legality (`edge_blocker`, `exact_ok`, `static_ok`) | 2.33% | 3.03% | 0.31% | 0.92% | 0.68% |
| `stamp_net` | 2.19% | 2.58% | 0.92% | 2.22% | 1.40% |
| `WorkerPool` sync / OS / external CRT | 2.50% | 2.09% | 0.11% | 0.04% | 0.00% |
| `via_walk`, `make_corridor`, `batch_driver`, `search_memo`, `conflicts`, other | 4.27% | 3.93% | 4.02% | 3.22% | 7.64% |

- **Windows `std::max(std::initializer_list<double>)` hotspot (`10.41%` + `0.68%`):** `src/router_search.cpp:2121-2122` (`dist_to_pad`, two expressions called per vertex across the growing `tree` of `GND`/`+5V`; lines `2603–2604` in the `f4d2310 -DKR_INT_COSTS=OFF` binary) and `:1927` (`make_corridor`, two expressions on one line; line `2408` in that binary) contain four `std::max({0.0, ...})` calls. Under MSVC's STL, that overload dispatches to a non-inlined library routine (`__std_max_element_8` / `_Byte_length` in `vector_algorithms.cpp`), accounting for `10.41%` (`5.22% + 5.19%`) of `video`'s total active CPU in `dist_to_pad` plus `0.68%` in `make_corridor`, explaining the `10–15%` `vector_algorithms.cpp` side finding earlier seen on `coldfire`.
- **Single hottest line:** `src/router_search.cpp:661` (`via_check`'s `site_occ_` span max loop; line `670` in the `f4d2310 -DKR_INT_COSTS=OFF` binary) at `4.65%` of total active CPU (`7.07%` of `second chance`).
- **Post-negotiation heuristic cost:** `CoarseHeuristic` + `FineBackwardHeuristic` build and lookup account for `34.2%` of `second chance`, `28.7%` of `cleanup`, and `24.5%` of `endgame` (`9.31%` overall).
- **Reproducing Section 4:** `analyze_video.py --exe PATH_TO_PROF_EXE` contains the exact `classify_phase`, `classify_func`, and `vector_algorithms` caller rules and reproduces the phase shares, the component-by-phase table above, and the `dist_to_pad` / `make_corridor` / `via_check` line shares from `video_cpu_prof.json`.
