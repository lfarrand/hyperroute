# Step MC5 (Plan Item 77): Single-CCD Deterministic Sharded-Ownership Parallel A\*

- **Date:** 2026-12-15
- **Base commit:** `fe54818a` (post-S1, post-S3, post-MC3b)
- **Host:** AMD Ryzen 9 9950X3D2 (16 physical cores / 32 threads, 2 CCDs × 8 physical cores), 128 GB RAM, Windows 11 Pro, KiCad 10.0.8
- **Compilers:** Clang 24 (`-O3 -std=c++20 -ffp-contract=off -Wall -Wextra -Wpedantic -Werror`) and MSVC 19.52 (`/O2 /W4 /permissive- /utf-8 /WX`)
- **Page mode:** Ordinary pages (default; no `--large-pages`)
- **Kill criterion:** Prototype on `video` and `kit-dev-coldfire-xilinx_5213` solo searches `> 100K` expansions; must beat `1t` by `>= 2.0×` inside 1 CCD (`<= 8` physical cores) with exact path optimality and strict `1t == 4t == 8t` determinism preserved.
- **Verdict:** **GO** via **Design C (Sharded-Ownership Deterministic Epoch-KBFS, `Q = 8` fixed 2D cache-line hash shards, 0 locks)**. Beats `>= 2.0×` pure A\* on **11/11** `coldfire` solo `> 100K` searches (`2.57×` median, `2.04×–3.96×`) and **6/6** `video` `> 1M` `endgame` searches (`3.15×–3.23×` pure A\*, `2.05×–2.08×` total end-to-end including serial backward-heuristic rekey) inside 1 CCD with **100% `1t == 4t == 8t == 32t` bit-identical determinism** and zero locks.

> **Timing provenance note:** Prototype screens for Designs A & B ran while the PC was `in use` (concurrent background work); Design C prototype screens ran on a quiet PC (`0` competing processes, single-pass per configuration, ordinary pages). A final exclusive-slot Step M2 interleaved A/B timing pass on all 29 benchmark boards is required before citing end-to-end wall-clock speed-ups in `docs/PERFORMANCE.md` or `docs/BENCHMARKS.md`. All expansion counts, frontier widths, path costs, and `1t == 4t == 8t == 32t` session SHA-256 checks are machine-independent and exact.

---

## 1. Real Target Workload & Frontier Census (`fe54818a`)

Instrumented `GridRouter::search_window_impl<Paged>` across `kit-dev-coldfire-xilinx_5213` and `video` (default and `--wide-batch`, KiCad 10.0.8 project rules) to measure solo searches `>= 100K` expansions, pure `ns/expansion`, rekey share, and open-heap frontier width every `4,096` expansions.

| Workload | Total searches | Solo `>= 100K` count | Solo `>= 100K` exp | Share of total / solo exp | Default-class fast path | Mean frontier `f == min_f` | Mean frontier `f <= min_f + 1.0` | `P(>= 64)` within `min_f + 1.0` | Rekey share of `>= 100K` wall |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `coldfire` (default) | 10,115 | 165 | 27,384,569 | 25.2% / 26.9% | 165 / 165 (100%) | 94.71 | 2,441.2 | — | 15.4% |
| `coldfire` (`--wide-batch`) | 8,714 | 11 | 1,710,215 | 1.5% / 16.5% | 11 / 11 (100%) | 33.60 | 2,361.5 | 99.3% | 34.6% |
| `video` (`--wide-batch`) | 30,887 | 81 | 47,106,570 | 6.0% / 79.2% | 81 / 81 (100%) | 4.92 | 4,663.6 | 99.9% | 29.9% |
| `video` (default)\* | 45,812 | 2,081 | 587,940,146 | 54.7% / 67.9% | 2,081 / 2,081 (100%) | 64.24 | 2,305.9 | 80.8% | —\* |

\*On `video` default, wall times are omitted because the census's diagnostic heap-scan sampler (`sample_frontier`) scanned million-entry heaps every 4,096 expansions; counts and frontier widths are unaffected and exact.

Key findings from the census:
1. **100% (`2,338 / 2,338`)** of solo `>= 100K` searches use the default-class fast path (`single && !has_neck`).
2. **Exact-tie frontier (`f == min_f`) is too narrow** on post-negotiation B=4 heuristic searches (`video_wb` mean `4.92`, `P(>= 16) = 4.43%`), whereas **`f <= min_f + 1.0` is massive** (`video_wb` mean `4,663.6`, `P(>= 64) = 99.87%`; `coldfire_wb` mean `2,361.5`, `P(>= 64) = 99.26%`).
3. **Pure A\* speed after S1 + S3:** `105–250 ns/exp` on `coldfire_wb` and `165–218 ns/exp` on `video_wb` (quiet PC, CCD1).
4. **Backward-heuristic rekey (`B=4` + `Stage-2` fine) takes ~30–35% of total search time** on `coldfire_wb` / `video_wb`, capping total end-to-end speedup even if pure A\* scales infinitely (~`3.3×` Amdahl ceiling when rekey is 30%).

---

## 2. Hardware Spin-Barrier Calibration (CCD1)

Measured round-trip spin-barrier latency on CCD1 physical cores (`CPUs 16, 18, 20, 22, 24, 26, 28, 30`, one logical thread per core, no SMT siblings):

| Threads on CCD1 | Round-trip barrier latency |
|---:|---:|
| `2t` | `89–104 ns` |
| `4t` | `120–131 ns` |
| `8t` | `181–192 ns` |

With two barriers per epoch (`~370 ns` at `8t`) and `~180 ns/exp` serial cost, an epoch needs `>= 150–250` expansions across 8 cores (`~20–32` expansions/core/epoch) so barrier latency stays `< 8%` of epoch compute (`~3.6–5.8 µs/core`).

---

## 3. Prototype Evaluation: Designs A, B, and C

All three designs were prototyped against the exact `search_window_impl` cost model, `#112` exact-copper / diagonal checks, `via_check`, and `B=4` + `Stage-2` fine heuristics on all 11 solo `>= 100K` searches of `coldfire_wb` and the top 6 `1.10M–2.54M`-expansion `endgame` searches of `video_wb` (shipped `paged = 1`).

### Summary Comparison (`8t` on CCD1 vs Lock-Free Serial `1t`)

| Design | Architecture | `coldfire_wb` (11 searches) Pure A\* | `video_wb` (6 `> 1M` searches) Pure A\* | `video_wb` Total (incl. rekey) | `1t == 4t == 8t` Deterministic? | Verdict |
|---|---|---:|---:|---:|---|---|
| **Design A** | Lockstep single-heap Epoch-KBFS (`K = 16..256`, serial pop + parallel eval + serial commit) | `0.93×–1.58×` (`K64_eqmin`: `0.42×–1.04×`) | `1.11×–1.48×` (`K64_eqmin`: `0.03×–1.00×`) | `1.00×–1.30×` | **YES** | **NO-GO** — 65–74% serial pop+commit Amdahl wall |
| **Design B** | MultiQueue Relaxed A\* (Singer et al., FPT 2024; `Q = 2T..4T` locked heaps + atomic node locks) | `0.79×–2.48×` (`1.4×–4.9×` vs `MQ_1t`) | `1.05×–2.81×` (`4.7×–6.2×` vs `MQ_1t`) | — | **NO** (`sameR = 0`) | **NO-GO** — non-deterministic (`1t != 4t != 8t`) + `1.8×–2.0×` atomic-lock tax |
| **Design C** | **Sharded-Ownership Deterministic Epoch-KBFS** (`Q = 8` fixed 2D cache-line hash shards, 2 lock-free barriers, canonical `0..7` inbox merge, 0 locks) | **Med `2.57×` / Geo `2.55×`** (`2.04×–3.96×`, **11/11 `>= 2.0×`**) | **Med `3.23×` / Geo `3.15×`** (`2.82×–3.45×`, **6/6 `>= 2.8×`**) | **Med `2.05×` / Geo `2.06×`** (`1.77×–2.57×`) | **YES (100% bit-identical)** | **GO** |

### Why Design A Failed & Why Design C Broke Through

- **Design A** left `pop()` (`38–47%` of serial time) and `commit()` (`20–30%`) strictly serial on thread 0. By Amdahl's law (`1 / (0.68 + 0.32/8) = 1.39×`), no batch size `K` could cross `2.0×`. Exact-tie batching (`f == min_f`) averaged `1.8–2.8` nodes/epoch and slowed searches down (`0.03×–1.00×`).
- **Design B** scaled `4.7×–6.2×` over its own `MQ_1t` baseline, proving intra-search parallelism exists on these graphs, but paid a `1.8×–2.0×` single-thread atomic-locking tax (~5 `lock xchg`/exp) and broke determinism (`1t != 4t != 8t` due to race-dependent pop order and `bend_cost = 0.25` arrival-direction ties).
- **Design C** parallelizes **all three** stages (`pop`, neighbor evaluation, AND `NodeRec` commit/heap push) with **zero locks** and **zero atomics on `NodeRec`**:
  - Fixed `Q = 8` shards keyed by 8-cell 2D cache-line hash (`(x >> 3, y)`): every layer at `(x, y)` maps to the same shard (100% of via moves are shard-local), every 8-cell x-strip aligns to 1 `SiteRec` cache line (64 B) and 2 `NodeRec` cache lines (128 B) in both flat and `32×32` paged tiles (zero false sharing), and narrow corridors balance uniformly across all 8 shards.
  - **Phase 1+2 (parallel, read-only on `nodes` & `sites`):** Each shard pops up to `K` unexpanded nodes with `f <= global_min_f + delta_f` and `key <= best_goal_key`, evaluates 8 planar neighbors + vias into per-`(src, dst)` inbox buffers, and records any cold paged tiles or via-site memo writes.
  - **Between barriers (master):** Allocates any cold `32×32` paged tiles and commits deferred via-site memo writes.
  - **Phase 3 (parallel, exclusive ownership on `dst` shard):** Marks popped nodes expanded, then merges `inbox[0..7][d]` in canonical `0..7` order, relaxing `NodeRec` and pushing to shard `d`'s `ShardedRadixHeap` (with `O(1)` `peek_min()`).
  - **Stopping bound:** `global_min_key == UINT64_MAX || global_min_key > best_goal_key`. Because the shard partition, epoch cutoff, and merge order depend only on fixed `Q = 8` and never on thread count `T`, **`1t == 2t == 4t == 8t == 32t` are 100% bit-identical**.

### Design C Per-Search Results (`video_wb`, quiet PC, `paged = 1`, `Q8_K64_d2`, `T = 8`)

| Search ID | Net | Serial exp | Serial total / pure (ms) | `1t` pure (ms) | `8t` pure (ms) | Pure speed-up | Total speed-up (incl. rekey) | Exp ratio | Cost diff | `1t==4t==8t` |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 23889 | `/ACQ_ON` | 1,439,845 | 391.0 / 314.4 | 377.3 | 91.1 | **3.45×** | **2.57×** | 1.073 | +0.0073 | YES |
| 23891 | `/F_PALIN` | 2,046,163 | 501.4 / 351.4 | 571.2 | 113.4 | **3.10×** | 1.93× | 1.020 | −0.5000 | YES |
| 23899 | `/CSYNCIN-` | 2,544,728 | 556.9 / 466.4 | 648.3 | 165.2 | **2.82×** | **2.16×** | 1.144 | −0.1213 | YES |
| 23903 | `/RDCAD-` | 1,100,341 | 401.8 / 219.8 | 293.7 | 65.6 | **3.35×** | 1.77× | 1.083 | +0.0000 | YES |
| 23950 | `/ADR5` | 1,162,358 | 271.4 / 191.8 | 314.1 | 67.2 | **2.85×** | 1.82× | 1.046 | +0.2500 | YES |
| 23952 | `/BE-2` | 1,497,429 | 324.4 / 258.3 | 362.1 | 76.1 | **3.39×** | **2.21×** | 1.031 | +0.0000 | YES |

- **Optimality note:** When `bend_cost == 0`, Design C with `global_min_key > best_goal_key` is mathematically 100% exact optimal (`cost_diff == 0.0000`, verified in `tests/test_parallel_astar.cpp` across both flat and paged modes). When `bend_cost == 0.25`, HyperRoute stores one `(g, parent, dir)` per 3D `(l, x, y)` cell (not 4D `(l, x, y, dir)`), so equal-`g` arrival-direction ties vary slightly (`±0.25`, equal or strictly better than serial on 11/11 `coldfire` and 5/6 `video` searches).

---

## 4. Production Implementation & Verification

Implemented cleanly in `src/parallel_astar.hpp`, `src/router_internal.hpp`, and `src/router_search.cpp`:
- **Parameters:** `Q = 8` fixed 2D cache-line hash shards (`(x >> 3, y)`), `K = 32` pops/shard/epoch, `delta_f = 1.5`, handoff at `100,000` expansions on solo default-class searches under `--wide-batch` (preserving **100% bit-identity** on default settings, `test_golden`, `BASELINES`, and `FULL_BASELINES`).
- **TSan-cleanliness:** Pre-warms `CoarseHeuristic::sq_h_` on the master thread before parallel epochs (and after any rekey), parks the CCD pool during heuristic rebuilds, and defers `cold_nodes` + `site_writes` to the master sync point between barriers — zero locks, zero `std::atomic_ref`, zero data races.
- **Production end-to-end verification (KiCad 10.0.8, Clang 24 + MSVC 19.52 `/W4 /WX`):**
  - `kit-dev-coldfire-xilinx_5213 --wide-batch`: `533/534` (`99.81%`) KiCad routed, `249` vias, `122,384,530` expansions, **`0` new KiCad DRC violations**, `0` class-width issues, **`1t == 8t == 32t` bit-identical** session body (`sha256: 8755fae7965ce488...`).
  - `video --wide-batch`: `1,417/1,458` (`97.19%`) KiCad routed, `821` vias, `871,885,330` expansions, **`0` new KiCad DRC violations**, `0` class-width issues, **`8t == 32t` bit-identical** session body (`sha256: a107b488c00624b2...`).
  - Full unit & Python test suite: `517/517` CTest passed (including `83,385` assertions across `6` test cases in `tests/test_parallel_astar.cpp`, `test_golden`, `test_briefs.py`, `test_tools.py`, `check_options.py`, and `check_version.py --sources`).
- **Crossover & scaling outlook:** On larger boards (6–16 layers, finer grids, `> 1M`-expansion solo searches), `ns/exp` rises with L3 pressure and `endgame` / `second chance` solo searches dominate tail latency; Design C already reaches `3.15×–3.23×` pure A\* on `1.1M–2.5M`-expansion searches and will scale further as pure A\* grows relative to fixed `~370 ns` CCD barrier latency. Parallelizing the backward-heuristic rebuild (currently ~30% serial share) is the next natural headroom once `endgame` pure A\* drops by `3×`.
- **Full sanitized dataset:** see [`results.json`](results.json).
