# Item 12: Saved-Evidence Upper Bounds and Conflict-Graph K-Coloring Experiment

**Date:** 2026-11-23  
**Base commit:** `origin/main` `9557422`  
**Decision:** Lee decided item 12 stays open for a materially different deterministic experiment rather than closing as a no-go after PR #75 (`--first-pass-at-once`) and PR #63 (`--snapshot-batch`). `--first-pass-at-once` remains opt-in; the item 12 bars (**>= 5x negotiation speedup at 8 threads on `video`**, **total expansions within +10%**, **no fewer routed connections**, **0 new KiCad DRC**, **deterministic across threads**) stay unchanged unless Lee changes them.

All figures below are computed strictly from saved repository artifacts via [`analyze.py`](analyze.py) (reproducible with `python bench/sweeps/2026-11-23_item12-conflict-coloring-design/analyze.py`; output saved in [`upper_bounds.json`](upper_bounds.json)). No local router or timing runs were executed while the 21-board KRT Windows baseline was running on Lee's PC.

---

## 1. Saved-Evidence Baseline (`video` & `coldfire`)

Sources: `bench/profiles/2026-11-22_video-single-thread/video_prof.json` (`--profile-nets`, `main` after item 9), `video_prof_run.json`, and PC benchmark records `bench/history/pc/0003`, `0005`, `0006` (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, Windows 11 Pro, `--large-pages`).

| Record | Board | Router (s) | Negotiation (s) | Neg % time | Total exp | Neg exp | Neg % exp | Passes |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| `pc/0003` | `video` | 171.86 | 113.69 | 66.2% | 715,031,871 | 510,705,762 | 71.4% | 15 |
| `pc/0005` | `video` | 120.15 | 77.06 | 64.1% | 715,031,871 | 510,705,762 | 71.4% | 15 |
| `pc/0006` | `video` | 121.82 | 78.01 | 64.0% | 715,031,871 | 510,705,762 | 71.4% | 15 |
| `pc/0005` | `coldfire` | 37.86 | 18.01 | 47.6% | 192,469,375 | 106,811,839 | 55.5% | 22 |
| `pc/0006` | `coldfire` | 50.04 | 23.46 | 46.9% | 192,469,375 | 106,811,839 | 55.5% | 22 |

Key properties from `video_prof.json` and `video_prof_run.json`:
- **15 negotiation passes**, **3,827 net tasks**, **2,619 batches** (average **1.46 nets/batch**).
- **Pass 1** is only **3.93%** of negotiation expansions (`20.1 M` of `510.7 M`).
- **Irreducible serial fraction inside negotiation:** in `video_prof_run.json` (`155.38 s` total), `stamp_net` is `3.22 s` (`~2.6%–3.0%` of negotiation CPU) and `conflicts()` is `0.72 s` (`~0.5%–0.7%`). Together with search-table commits and pool barriers (which shrink sharply when batch count drops from 2,619 to ~45–60), the irreducible serial fraction inside negotiation is **`s ≈ 3%–5%`**.
- **Memory budget requirement:** on `video`, each worker context takes `~0.42 GiB`, so default `--max-scratch-mb 2048` caps `video` at 4 workers (Amdahl ceiling `< 3.6x`). An 8-thread run on `video` requires `--max-scratch-mb >= 4096` (8192 recommended).

---

## 2. Admissible Upper Bounds: What Cannot Reach 5x

Replaying `video_prof.json` (using each net's exact recorded `expansions + solo_expansions`, `read` box, `route_old` box, and `route_new` box) yields tight **admissible upper bounds** (zero serial overhead, zero extra expansions, optimistic list scheduling):

| Model / Family | Batches (15 passes) | 8-worker exp speedup ceiling | ∞-worker exp speedup ceiling | Can reach 5.0x? |
|---|---:|---:|---:|---|
| Current disjoint `net_window()` batches | 2,619 | **1.08x** | 1.08x | No |
| `--first-pass-at-once` (PR #75; +1.04x incremental over current) | 2,426 | **1.12x** | 1.12x | No |
| Oracle Ternary Partition Tree (ParaDRo on `route_old ∪ route_new`) | — | **1.28x** | 1.28x | No |
| Exact keep-if-unchanged DAG (`read` vs `route_old ∪ route_new`) | — | **1.29x** | 1.29x | No |
| Oracle route-box dependence DAG (`route_old ∪ route_new`) | — | **1.30x** | 1.30x | No |
| DSATUR graph coloring of `route_old` 2D bounding boxes | 1,171 | **1.54x** | 1.55x | No |

**Conclusion 1:** Every serial-equivalent schedule, every disjoint-window schedule, every recursive spatial bisection (ParaDRo / Ternary Partition Tree), and even optimal 2D route-bounding-box coloring is mathematically capped at **`<= 1.55x`** on `video` negotiation — even with infinite cores and zero serial overhead. On a dense 4-layer board like `video`, 2D bounding boxes of multi-pin nets form a near-clique of size 82–87 on every pass (`dsatur_rbox_samples` in `upper_bounds.json`: 83 colors on pass 2, 87 on pass 3, 82 on pass 8, 84 on pass 15).

---

## 3. Required Batch Count `K` and LPT Dispatch to Clear 5.0x

To identify the **only regime that can clear 5.0x at 8 threads on `video`**, `analyze.py` simulates `K` balanced color classes per pass on passes 2–15 (with pass 1 as 1 free batch), comparing in-order dispatch (`todo` ascending HPWL) against **deterministic LPT dispatch** (heaviest nets dispatched first), and applying Amdahl's law at `s = 3%` and `s = 5%` serial fraction, at both `0%` and `+10%` extra negotiation expansions:

| `K` colors (passes 2–15) | Avg nets / batch | 8w exp (in-order) | 8w exp (LPT) | Wall ceiling (`s=3%`, `+0%` exp) | Wall ceiling (`s=5%`, `+0%` exp) | Wall ceiling (`s=3%`, `+10%` exp) | Wall ceiling (`s=5%`, `+10%` exp) |
|---:|---:|---:|---:|---:|---:|---:|---:|
| **1** | 246.9 | 6.35x | **8.00x** | **6.61x** | **5.92x** | **6.12x** | **5.54x** |
| **2** | 123.4 | 7.61x | **7.92x** | **6.56x** | **5.88x** | **6.07x** | **5.50x** |
| **3** | 82.3 | 7.09x | **7.42x** | **6.22x** | **5.62x** | **5.75x** | **5.24x** |
| **4** | 61.7 | 6.53x | **6.91x** | **5.87x** | **5.33x** | **5.42x** | **4.97x** |
| 5 | 49.4 | 6.16x | 6.53x | 5.60x | 5.12x | 5.17x | 4.76x |
| 6 | 41.1 | 5.77x | 6.23x | 5.39x | 4.94x | 4.97x | 4.59x |
| 8 | 30.9 | 5.38x | 5.69x | 4.99x | 4.61x | 4.60x | 4.28x |
| 10 | 24.7 | 4.87x | 5.01x | 4.47x | 4.17x | 4.11x | 3.86x |
| 12 | 20.6 | 4.36x | 4.44x | 4.02x | 3.79x | 3.70x | 3.50x |
| 16 | 15.4 | 3.67x | 3.69x | 3.42x | 3.26x | 3.14x | 3.00x |

**Conclusion 2:**
1. Clearing **5.0x wall speedup at 8 threads** on `video` requires **`K <= 4` macro-batches per pass** (average **>= 60 nets/batch**; at `K >= 8` even zero-overhead, zero-extra-expansion execution cannot reach 5.0x).
2. **Deterministic LPT dispatch** is essential in this regime: `todo` is sorted ascending by HPWL, so the heaviest multi-pin nets sit at the tail of every batch. Dispatching in descending previous-pass expansion order raises `K = 1` from `6.35x -> 8.00x` and `K = 4` from `6.53x -> 6.91x` with **zero change to routes**.

---

## 4. Why PR #63 `--snapshot-batch` Failed, and the Materially Different Mechanism

In PR #63 (`bench/sweeps/2026-11-22_item12-snapshot-experiment/`), fixed `--snapshot-batch` groups lost connections (`video` -21 at G=8, `coldfire` -11 at G=8) and `--snapshot-apart` collapsed back to 1.7–2.6 nets/batch (`<= 1.38x`). Two structural causes explain why:

1. **HPWL slicing clusters bus mates into the same batch:** `todo` is ordered by ascending HPWL, so parallel bus nets (which share endpoints and span) have nearly identical HPWL and land in the same consecutive slice. On `video` passes 2–15, HPWL slicing puts colliding route boxes in the same batch at **48.3%–52.0% pair overlap** (`0.141–0.232` mean IoU), whereas conflict/overlap-dispersed `K`-partitioning cuts mean IoU by **2x–3.5x** (`0.067–0.078`):

| `K` | Scheme | 8w LPT exp ceiling | Same-batch route-box overlap | Mean pair IoU |
|---:|---|---:|---:|---:|
| 2 | `hpwl_slice` (PR #63) | 7.98x | 48.3% | 0.141 |
| 2 | `min_iou` dispersion | 7.92x | 37.8% | **0.078** |
| 3 | `hpwl_slice` (PR #63) | 7.96x | 49.0% | 0.175 |
| 3 | `min_iou` dispersion | 7.36x | 37.5% | **0.076** |
| 4 | `hpwl_slice` (PR #63) | 7.85x | 48.3% | 0.174 |
| 4 | `min_iou` dispersion | 6.95x | 37.3% | **0.074** |
| 8 | `hpwl_slice` (PR #63) | 7.12x | 52.0% | 0.232 |
| 8 | `min_iou` dispersion | 5.69x | 36.2% | **0.067** |

2. **Vacuum stampede on directly colliding pairs:** `route_pass` unstamps every net in the batch before routing. When two nets that directly share conflicting copper (`count_[cell] > 1`) are unstamped together, both see `count_ == 0` in the vacated channel and stampede back onto the exact same cells.

### Selected Materially Different Deterministic Approach: Exact Copper Conflict-Graph `K`-Coloring + LPT Dispatch (`--conflict-color N`)

Instead of 2D bounding boxes (which create 82–87 false-positive cliques per pass) or HPWL slices (which cluster bus mates together), construct the **exact cell-level copper conflict graph** `G_conf = (todo, E_conf)` on every pass after pass 1:

1. **Exact cell-level conflict graph (`build_conflict_graph`):** Walk each net's exact stamped footprint (`tc.exact` / `vc->exact` / `stamp_segment_by_distance`) and record only cells where `count_[cell] > 1` (deduplicated per net with `stamp_mark_`). Any pair `(u, v)` in `todo` touching the same over-occupied cell gets an edge weighted by their shared conflicting cell count. This has **zero bounding-box false positives**, captures track-track, track-via, via-via, and wide/high-clearance conflicts alike, runs in `O(route vertices)` with no full-grid allocation, and is 100% deterministic.
2. **Coloring modes (`--conflict-color N`, opt-in, default `-1 = off`):**
   - `N = 0`: **Exact load-balanced DSATUR coloring** of `G_conf` (100% of conflict edges cut — while `u` routes, every net `v` it directly conflicted with stays stamped in `count_` with full `pres_ * occ` penalty; tie-breaks among conflict-free colors by minimum estimated color work). Tests the true chromatic number `chi(G_conf)` on real PCB boards (which is much smaller than the 82–87 2D bounding-box chromatic number).
   - `N = 1`: **Full-pass control** (1 macro-batch per pass with LPT dispatch; reports `G_conf` edge count).
   - `N = K >= 2` (specifically `K = 2, 3, 4`): **Bounded min-conflict `K`-coloring (weighted max-`K`-cut)** — assigns vertices in descending `(conflict_weight, degree, est_work, -u)` order to the color `c in [0, K)` minimizing `(clash_weight[c], clash_edges[c], color_work[c], color_count[c], c)`, followed by 1 deterministic local-improvement pass that moves vertices only when `(clash_weight, clash_edges)` strictly decreases. Directly probes the `K = 2..4` admissible upper-bound window (`5.3x–6.6x` wall ceiling at 8 threads).
3. **Pass 1 (`pres_ == 0`):** All nets run in 1 unclipped macro-batch with LPT dispatch.
4. **Deterministic LPT worker dispatch:** Within each color batch, `run_batch` dispatches nets to `WorkerPool` in descending order of previous-pass expansions (`prev_net_exp_`, fallback `pads * hpwl` on pass 1), while `commit_search_tables()` and `stamp_net(+1)` remain in canonical `todo` order — guaranteeing **byte-identical sessions and work counts for any `--threads` and any `pool_shuffle`**.
5. **Report telemetry (`PhaseProfile` / `--report`):** Each phase reports `conflict_graph: {edges, cut, colors}`, so Stage 1 directly measures `chi(G_conf)` (`N=0`), conflict cut fraction (`cut / edges` for `K=2,3,4`), convergence, and expansion overhead.

---

## 5. Discriminating Two-Stage Experiment Specification

### Stage 1: Functional, Chromatic-Number, and Expansion Screen (Zero PC Contention)

Run on an isolated cloud/CI host (or on Lee's PC **only after** the KRT baseline finishes):

- **Boards:**
  1. Synthetic bus-like board (already added to `tests/test_scheduler.cpp` for unit/CI checks)
  2. `pic_programmer`, `StickHub`, `interf_u`, `kit-dev-coldfire-xilinx_5213`, `video` (using `--profile-nets --max-scratch-mb 8192`)
- **Variants:**
  - `main` baseline (`--conflict-color -1`)
  - `--conflict-color 0` (exact DSATUR: measures true `chi(G_conf)` per pass and tests whether `chi(G_conf) <= 4` naturally!)
  - `--conflict-color 1` (control: full-pass snapshot + LPT)
  - `--conflict-color 2`, `--conflict-color 3`, `--conflict-color 4` (bounded max-`K`-cut)
- **Metrics recorded per board and variant:**
  - KiCad routed connections and new KiCad DRC violations (must be `0`).
  - Total expansions vs baseline (ratio; bar `<= 1.10x`), negotiation passes, negotiation expansions.
  - Per-pass `conflict_graph.edges`, `conflict_graph.cut`, `conflict_graph.colors` (and cut ratio `cut / edges`).
  - 8-worker expansion-work speedup ceiling from `tools/ready_set.py` / makespan over actual batches with LPT dispatch.
  - Determinism check: byte-identical `.ses` and equal expansions at `--threads 1` vs `--threads 8`.
- **Explicit Stop / Go Rule after Stage 1:**
  - **Go to Stage 2** iff at least one setting `N in {0, 1, 2, 3, 4}` simultaneously satisfies:
    1. `0` new KiCad DRC violations on all tested demos;
    2. Routed connections `>= main` on `video`, `coldfire`, `interf_u`, `StickHub`, `pic_programmer`;
    3. Total expansions `<= 1.10x` of `main` on `video` and `coldfire`;
    4. Predicted 8-worker LPT expansion speedup on `video` negotiation `>= 5.5x` (leaving headroom for 3%–5% serial fraction to clear 5.0x wall time).
  - **No-Go / Stop** if **no** `N in {0, 1, 2, 3, 4}` meets (1)–(4): record the exact chromatic numbers `chi(G_conf)`, cut ratios, expansion ratios, and routed counts, and report to Lee that exact copper conflict-graph coloring + bounded `K`-cut cannot clear the 5x / +10% bar without relaxing either the bar or the sequential negotiation model (e.g. intra-search parallelism or a lower target).

### Stage 2: Wall-Clock Timing on Lee's PC (Gated on Stage 1 Go + KRT Baseline Complete)

Run on Lee's PC (`AMD Ryzen 9 9950X3D2`, Windows 11 Pro, `--large-pages --max-scratch-mb 8192`) with `tools/ab_bench.py`:
1. Winning `--conflict-color N` at `--threads 1` vs `--threads 8` (3+ interleaved rounds, `--require-identical`) across **all 8 KiCad demos** and **all 21 KRT boards** (`bench/corpus/krt`).
2. Winning `--conflict-color N` at `--threads 8` vs `main` at `--threads 8` (3+ interleaved rounds) across all 29 boards to verify end-to-end speedup, routed counts, and DRC.
3. Verify item 12's **Done when**: `video` negotiation `>= 5.0x` faster at 8 threads than at 1, total expansions within `+10%`, routed counts not lower, 0 new DRC, determinism green.
