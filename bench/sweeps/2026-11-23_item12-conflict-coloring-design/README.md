# Item 12: Saved-Evidence Scheduling Analysis and Stamp-Overlap K-Coloring Experiment

**Date:** 2026-11-23  
**Base commit:** `origin/main` `9557422`  
**Decision:** Lee decided item 12 stays open for a materially different deterministic experiment rather than closing as a no-go after PR #75 (`--first-pass-at-once`) and PR #63 (`--snapshot-batch`). `--first-pass-at-once` remains opt-in; the canonical item 12 bars (**>= 5.0x measured negotiation speedup at 8 threads vs 1 thread on `video` on Lee's PC**, **total expansions within +10%**, **no fewer routed connections**, **0 new KiCad DRC**, **deterministic across threads**) stay unchanged unless Lee changes them.

All figures below are computed strictly from saved repository artifacts via [`analyze.py`](analyze.py) (reproducible with `python bench/sweeps/2026-11-23_item12-conflict-coloring-design/analyze.py`; output saved in [`upper_bounds.json`](upper_bounds.json)). No local router or timing runs were executed while the 21-board KRT Windows baseline was running on Lee's PC.

### Methodological Notes

- **Fixed-profile list-scheduling proxy:** The 8-worker speedup numbers below replay each net's fixed saved cost (`expansions + solo_expansions`) from `video_prof.json` under an idealized global least-loaded list scheduler (`makespan`). That yields a **feasible-schedule expansion speedup estimate for the specific schedule evaluated** — not an exact `WorkerPool` simulation (the pool deals tasks `Spread` and steals) and not a proven universal upper bound if a different schedule changes routes or costs.
- **Fixed-DAG critical-path bounds vs proper colorings:** An ∞-worker critical-path bound (`dag_makespan(..., workers=0)`) applies **only** to the specific fixed dependency DAG that supplies it (such as the fixed `read` vs `route_old ∪ route_new` DAG). Greedy DSATUR on `route_old` 2D bounding boxes produces one valid proper coloring (an upper bound on chromatic number `chi`, **not** an optimal coloring or universal ceiling). In `video` pass 2's `route_old` bounding-box graph (344 nets), moving vertex 144 from color 62 to color 76 remains valid and reduces the ∞-worker color-max sum from `26,222,345` to `26,114,019`; across all 15 passes, the verified proper coloring in [`video-coloring-witness.json`](video-coloring-witness.json) (all `164,140` `route_old` 2D-box overlap edges checked with 0 violations) reduces total ∞-worker span from `330,523,729` (`1.545141x`) to **`316,604,996` (`1.613069x`)**.
- **Illustrative Amdahl serial fractions:** `video_prof_run.json`'s `stamp_seconds` (`3.22 s`) and `conflict_seconds` (`0.72 s`) are **whole-run totals across all phases**, not negotiation-only CPU fractions. The `s = 3%` and `s = 5%` columns below are therefore **illustrative Amdahl sensitivity parameters**, not measured irreducible negotiation serial shares; actual wall-clock scaling is measured on Lee's PC in Stage 2.
- **Stamp-overlap graph vs direct router conflicts:** `build_conflict_graph()` records pairs of nets in `todo` sharing at least one cell with `count_ > 1` in their exact exclusion stamps (`stamp_r = w/2 + c + w_def/2`). Because exclusion stamps extend to `stamp_r` around each centerline, two **legal** parallel default-width lines separated by `(stamp_r, 2 * stamp_r)` have intersecting stamps (`count_ == 2` between them) and form an overlap edge with zero router conflicts / zero DRC violations. Every direct router conflict is also an overlap edge, so the graph is a strict superset of direct conflicts while remaining far tighter than 2D bounding boxes.

---

## 1. Saved-Evidence Baseline (`video` & `coldfire`)

Sources: `bench/profiles/2026-11-22_video-single-thread/video_prof.json` (`--profile-nets`, `main` after item 9), `video_prof_run.json`, and PC benchmark records `bench/history/pc/0003`, `0005`, `0006` (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, Windows 11 Pro, `--large-pages`).

| Record | Board | Router (s) | Negotiation (s) | Neg % time | Total exp | Neg exp | Neg % exp | Passes |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| `pc/0003` | `video` | 171.86 | 113.69 | 66.2% | 715,031,871 | 510,705,762 | 71.4% | 15 |
| `pc/0005` | `video` | 120.15 | 77.06 | 64.1% | 715,031,871 | 510,705,762 | 71.4% | 15 |
| `pc/0006` | `video` | 121.82 | 78.01 | 64.0% | 715,031,871 | 510,705,762 | 71.4% | 15 |
| `pc/0005` | `coldfire` | 37.86 | 18.01 | 47.6% | 192,475,837 | 106,811,839 | 55.5% | 22 |
| `pc/0006` | `coldfire` | 50.04 | 23.46 | 46.9% | 192,475,837 | 106,811,839 | 55.5% | 22 |

Key properties from `video_prof.json` and `video_prof_run.json`:
- **15 negotiation passes**, **3,827 net tasks**, **2,619 batches** (average **1.46 nets/batch**).
- **Pass 1** is **3.93%** of negotiation expansions (`20.1 M` of `510.7 M`).
- **Whole-run stamp/conflict timers (`video_prof_run.json`):** `stamp_seconds = 3.22 s`, `conflict_seconds = 0.72 s` out of `155.38 s` total router time across all phases (whole-run, not isolated to negotiation).
- **Memory budget requirement:** on `video`, each worker context takes `~0.42 GiB`, so default `--max-scratch-mb 2048` caps `video` at 4 workers. An 8-thread run on `video` requires `--max-scratch-mb >= 4096` (`8192` used in Stage 1/2).

---

## 2. Evaluated Fixed-Profile Schedules and Fixed-DAG Critical-Path Bounds

Replaying `video_prof.json` (fixed recorded `expansions + solo_expansions`, `read` box, `route_old` box, and `route_new` box):

| Model / Evaluated Schedule (fixed-profile replay) | Batches (15 passes) | 8-worker exp speedup | ∞-worker exp speedup | Plausible for 5.0x? |
|---|---:|---:|---:|---|
| Current disjoint `net_window()` batches (actual) | 2,619 | **1.08x** | 1.08x | No |
| `--first-pass-at-once` (PR #75; combined with passes 2–15; +1.04x incremental) | 2,426 | **1.12x** | 1.12x | No |
| Ternary Partition Tree (ParaDRo evaluated on fixed `route_old ∪ route_new`) | — | **1.28x** | 1.28x | No |
| Exact keep-if-unchanged DAG (critical-path bound on fixed `read` vs `route_old ∪ route_new` DAG) | — | **1.29x** | 1.29x | No |
| Route-box dependence DAG (critical-path bound on fixed `route_old ∪ route_new` DAG) | — | **1.30x** | 1.30x | No |
| Greedy DSATUR proper coloring of `route_old` 2D boxes (evaluated, 82–87 colors/pass) | 1,171 | **1.54x** | 1.55x (`1.545141x`) | No |
| Improved proper coloring of `route_old` 2D boxes ([`video-coloring-witness.json`](video-coloring-witness.json), 164,140 edges verified) | 1,171 | **1.60x** | 1.61x (`1.613069x`) | No |

**Takeaway 1:** On `video`'s fixed recorded profile, the specific fixed-DAG critical-path bounds (`1.29x` exact keep-if-unchanged DAG, `1.30x` route-box dependence DAG) and the evaluated disjoint-window (`1.08x`), `--first-pass-at-once` (`1.12x`), Ternary Partition Tree (`1.28x`), greedy DSATUR 2D-box proper coloring (`1.55x`), and improved 2D-box proper coloring witness (`1.61x`) all sit far below `5.0x`. (Proper-coloring figures are for the specific evaluated colorings, not universal ceilings over all schedules or colorings.)

---

## 3. Balanced `K`-Class Sensitivity and Lagged-Estimator LPT Dispatch

`analyze.py` replays `K` balanced color classes per pass on passes 2–15 (pass 1 = 1 batch), reporting three distinct dispatch orders separately:
1. **`8w_todo`**: canonical `todo` order (ascending HPWL) preserved inside each bucket;
2. **`8w_lag`**: **lagged-estimator LPT** (descending previous-pass expansions, fallback window box area on pass 1 — matching what the router actually knows before routing);
3. **`8w_ora`**: **oracle LPT** (descending realized current-pass cost, optimistic reference).

The right four columns show illustrative Amdahl sensitivity applied to `8w_lag` at assumed serial fractions `s = 3%` and `s = 5%`, with `+0%` and `+10%` negotiation expansion overhead:

| `K` (passes 2–15) | Avg nets / batch | `8w_todo` (canonical) | `8w_lag` (prev-pass LPT) | `8w_ora` (oracle LPT) | Lagged @ `s=3%`, `+0%`e | Lagged @ `s=5%`, `+0%`e | Lagged @ `s=3%`, `+10%`e | Lagged @ `s=5%`, `+10%`e |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **1** | 246.9 | 6.35x | **7.89x** | 8.00x | **6.54x** | **5.87x** | **6.05x** | **5.48x** |
| **2** | 123.4 | 5.49x | **7.72x** | 7.92x | **6.42x** | **5.78x** | **5.94x** | **5.39x** |
| **3** | 82.3 | 5.23x | **7.21x** | 7.42x | **6.08x** | **5.50x** | **5.62x** | **5.13x** |
| **4** | 61.7 | 5.08x | **6.69x** | 6.91x | **5.71x** | **5.21x** | **5.28x** | 4.85x |
| **5** | 49.4 | 4.85x | **6.34x** | 6.53x | **5.46x** | **5.00x** | **5.04x** | 4.65x |
| **6** | 41.1 | 4.73x | **5.95x** | 6.23x | **5.18x** | 4.77x | 4.77x | 4.43x |
| **8** | 30.9 | 4.34x | **5.51x** | 5.69x | 4.86x | 4.50x | 4.47x | 4.18x |
| 10 | 24.7 | 3.98x | 4.96x | 5.01x | 4.43x | 4.14x | 4.08x | 3.83x |
| 12 | 20.6 | 3.67x | 4.40x | 4.44x | 4.00x | 3.76x | 3.67x | 3.48x |
| 16 | 15.4 | 3.26x | 3.69x | 3.69x | 3.41x | 3.25x | 3.13x | 3.00x |

**Takeaway 2 (matching the exact table, with no universal cutoff claim):**
1. **Lagged-estimator LPT dispatch is crucial:** Under canonical `todo` order (ascending HPWL), even `K = 2` only reaches `5.49x` and `K = 4` only `5.08x` before serial overhead. Dispatching by descending previous-pass expansions (`8w_lag`) raises `K = 2` from `5.49x -> 7.72x` and `K = 4` from `5.08x -> 6.69x`, recovering `96.8%–98.6%` of the oracle LPT speedup with **zero change to routes**.
2. **Sensitivity across `K`:** At `s = 0%` (`+0%` exp), `K = 1..8` stay above `5.5x` under lagged LPT (`K = 10` is `4.96x` lagged / `5.01x` oracle). Under illustrative `s = 3%` (`+0%` exp), `K = 1..6` clear `5.0x`; under `s = 5%` (`+0%` exp), `K = 1..5` clear `5.0x`; under `s = 5%` and `+10%` expansion growth, `K = 1..3` clear `5.0x` (`K = 4` is `4.85x`). Stage 1 therefore probes `K = 0` (unbounded greedy DSATUR), `K = 1` (control), and `K = 2, 3, 4` (high-headroom regime).

---

## 4. Why PR #63 `--snapshot-batch` Failed, and the Materially Different Mechanism

In PR #63 (`bench/sweeps/2026-11-22_item12-snapshot-experiment/`), fixed `--snapshot-batch` groups lost connections (`video` -21 at G=8, `coldfire` -11 at G=8) and `--snapshot-apart` collapsed back to 1.7–2.6 nets/batch (`<= 1.38x`). Two structural causes explain why:

1. **HPWL slicing clusters bus mates into the same batch:** `todo` is ordered by ascending HPWL, so parallel bus nets land in the same consecutive slice. On `video` passes 2–15, HPWL slicing puts overlapping route boxes in the same batch at **48.3%–52.0% pair overlap** (`0.141–0.232` mean IoU), whereas overlap-dispersed `K`-partitioning cuts mean IoU by **2x–3.5x** (`0.067–0.078`):

| `K` | Scheme | `8w_lag` exp estimate | Same-batch route-box overlap | Mean pair IoU |
|---:|---|---:|---:|---:|
| 2 | `hpwl_slice` (PR #63) | 7.80x | 48.3% | 0.141 |
| 2 | `min_iou` dispersion | 7.71x | 37.8% | **0.078** |
| 3 | `hpwl_slice` (PR #63) | 7.70x | 49.0% | 0.175 |
| 3 | `min_iou` dispersion | 7.15x | 37.5% | **0.076** |
| 4 | `hpwl_slice` (PR #63) | 7.54x | 48.3% | 0.174 |
| 4 | `min_iou` dispersion | 6.71x | 37.3% | **0.074** |
| 8 | `hpwl_slice` (PR #63) | 6.80x | 52.0% | 0.232 |
| 8 | `min_iou` dispersion | 5.52x | 36.2% | **0.067** |

2. **Vacuum stampede on overlapping pairs:** `route_pass` unstamps every net in the batch before routing. When directly colliding nets share a batch, both see `count_ == 0` in the vacated channel and stampede back onto the same path.

### Selected Materially Different Deterministic Approach: Exact Cell-Level Stamp-Overlap `K`-Coloring + Lagged-LPT Dispatch (`--conflict-color N`)

Instead of 2D bounding boxes or HPWL slices, construct the **exact cell-level stamp-overlap graph** `G_conf = (todo, E_conf)` on every pass after pass 1 (`src/router_negotiate.cpp`):

1. **Exact cell-level stamp-overlap graph (`build_conflict_graph`):** Walks each net's exact stamped footprint (using `tc.exact`, `vc->exact`, and the `stamp_segment_by_distance` fallback for non-neighbour steps), records cells where `count_[cell] > 1` (deduplicated per net via RAII-guarded `stamp_mark_` with exception-safe push-before-mark), and aggregates per unique pair `(u < v)` using an `O(n)` dense accumulator with 64-bit counters. Every stage of graph build and coloring (footprint walk, stored cell-net records, sorting, run indexing, pair aggregation, coloring) is accounted against a single deterministic work budget (`20M` default, including zero-pressure first-pass preparation and dispatch sorting) with chunked cancellation/deadline polling (`4096` charged steps). Distance tests include rejected cells, merge-sort passes charge each emitted record, and DSATUR charges every neighbor-color membership comparison. Allocation and scratch restoration can add time after a poll. If the budget is exceeded, the pass NEVER emits a partial graph: it records `conflict_graph.fallback = true` (with `edges = cut = colors = 0`) and falls back deterministically to disjoint-window batching. Covers 100% of direct router conflicts plus close legal parallel tracks separated by `(stamp_r, 2 * stamp_r)`, with zero 2D bounding-box false positives.
2. **Coloring modes (`--conflict-color N`, exact base-10 integer `-1..100000`, opt-in, default `-1 = off`):**
   - `N = 0`: **Greedy load-balanced DSATUR proper coloring** of `G_conf` (upper bound on `chi(G_conf)`, 100% of overlap edges cut — while `u` routes, every net `v` whose stamp overlapped `u`'s stays stamped in `count_` with full `pres_ * occ` penalty; isolated vertices are assigned linearly without quadratic scans).
   - `N = 1`: **Full-pass control** (1 macro-batch per pass with LPT dispatch; reports `G_conf` edge count).
   - `N = K >= 2` (specifically `K = 2, 3, 4`): **Bounded min-overlap `K`-coloring (weighted max-`K`-cut)** with 1 deterministic local-improvement pass and effective `K` capped at `min(K, n, max_deg + 1)` (zero-edge passes always collapse to 1 batch).
3. **Pass 1 (`pres_ == 0`):** All nets run in 1 unclipped macro-batch with LPT dispatch.
4. **Deterministic lagged-LPT worker dispatch:** Within each color batch, `run_batch` dispatches nets to `WorkerPool` in descending previous-pass expansion order (`prev_net_exp_`, allocated only when `conflict_color >= 0`, updated for every started net including measured `0`, with bounded/saturating `pads * round(hpwl)` fallback), while `commit_search_tables()` stable-sorts committed search entries by numeric net ID (`src/router_search.cpp`) and `stamp_net(+1)` stays in canonical `todo` order — guaranteeing **byte-identical sessions and work counts for any `--threads` and any `pool_shuffle`**. On mid-batch cancellation, unstarted nets retain and restamp their prior routes while `batches`, `batched_nets`, and `--profile-nets` record only started tasks.
5. **Report telemetry (`PhaseProfile` / `--report`):** Each phase reports `conflict_graph: {edges, cut, colors, fallback}` (64-bit `edges` and `cut`).

---

## 5. Discriminating Two-Stage Experiment Specification

### Stage 1: Functional, Stamp-Overlap Coloring, and Expansion Screen (GitHub Actions)

Dispatched via the branch/experiment-scoped GitHub Actions workflow `.github/workflows/item12-stage1-screen.yml` (using `tools/bench.py`, `tools/determinism.py --threads 8` with the exact same `--profile-nets --max-scratch-mb 8192 --conflict-color N` options, and fail-closed validator [`summarize_stage1.py`](summarize_stage1.py) tested by `tests/python/test_item12_stage1.py`, with pinned KiCad `10.0.8` via `lfarrand/kicad-packages@ae141b87213936c3b8d472889a5ad0f48c2a652a`), with zero contention on Lee's PC:

- **Boards (5-board functional & expansion subset):**
  1. Synthetic bus-like board, direct graph and coloring probes, partial color and disjoint-fallback cancellation, and exact budget boundaries (covered on every push in `tests/test_scheduler.cpp` under ASan+UBSan and TSan)
  2. `pic_programmer`, `StickHub`, `interf_u`, `kit-dev-coldfire-xilinx_5213`, `video`
- **Variants (matched options on both `bench.py` and `determinism.py`: `--profile-nets --max-scratch-mb 8192 --conflict-color N`):**
  - `default` (`-1`, control; direct CLI + router regression tests also verify omitted `--conflict-color` is byte-identical to explicit `-1`)
  - `cc0` (`0`, greedy DSATUR proper coloring — measures greedy color count upper bound on `chi(G_conf)`)
  - `cc1` (`1`, full-pass macro-batch control + LPT)
  - `cc2` (`2`), `cc3` (`3`), `cc4` (`4`) (bounded min-overlap `K`-coloring)
The build job compiles one executable at the requested PR head or dispatch SHA. Each matrix arm verifies its SHA-256 before routing. The summarizer checks its own checkout against the same event SHA, then compares all six arms with the build job's digest, compiler, run ID, and independent manifest of the five pinned boards, projects and rules.

For an offline replay, download the six original arm artifacts into `parts/` and `run-context.json` from the same run's `item12-run-context` artifact. Run `python summarize_stage1.py --in parts --context run-context.json --md summary.md --json summary.json` from this directory. The hosted decision uses the workflow event and build outputs directly.

- **Saved artifacts per variant:** pinned source/environment/board-hash/project-rule metadata (`meta-*.json`, recording both `checked_out_sha` and `pr_head_sha`), bench counts & KiCad scores (`stage1-*.json`, `stage1-*.md`), full `--profile-nets` per-net & `conflict_graph` reports (`*.route.json`, cross-checked against inline `row["router"]`), Specctra sessions (`*.ses`), KiCad DRC reports (`*.drc.json`), and 1-vs-8-worker determinism results (`determinism-*.json`), plus combined summary (`item12-stage1-summary`).
- **Fail-closed validation vs scientific triage:** `summarize_stage1.py` exits `1` (`status: "INVALID_EVIDENCE"`, still writing `--md` and `--json`) on any missing/duplicate artifact or board, provenance/option/denominator mismatch, `timed_out`/`stopped_early`, off-board disagreement, unreported open net, class-width issue, determinism failure or count mismatch, or missing `--profile-nets`/bad tally invariant. Native routed and stripped-board DRC files must reproduce the reported signature multisets and open-net lists. The routed KiCad and router records must account for every open connection on each side of a comparison. Each arm must reproduce the default arm's stripped-board violation multiset, and all phase expansions and searches must sum to the top-level counts. The validator recomputes unexplained native opens by net from the router report. Native and router denominators are checked separately. Every saved session must match its post-scoring SHA-256. On the three determinism boards it must also match the independently routed session digest. A malformed board is identified in both reports while other boards remain available. On valid evidence it exits `0` (`PASS_ADVANCE` or `SCREEN_NO_ADVANCE`) and compares per-net losses separately via normalized router `unrouted_details[].missing` AND KiCad `drc.unconnected_nets` (with capped-list detection) so swapped-net losses are caught even at unchanged aggregate routed counts.
- **Screening Heuristic vs Canonical Target (`5.5x` predicted vs `5.0x` measured):**
  - The **canonical item 12 speed target** is **>= 5.0x measured negotiation wall-clock speedup of the same candidate at 8 threads vs 1 thread on `video` on Lee's PC** (with total expansions `<= 1.10x`, routed counts not lower, `0` new KiCad DRC, deterministic).
  - **`5.5x` predicted 8-worker lagged-LPT expansion speedup (`E_8`) is a triage / screening heuristic**, not the canonical bar itself. `summarize_stage1.py` separates:
    1. **Same-candidate 8w vs 1w scaling:** `W_same(s) = 1 / (s + (1 - s) / E_8)` — directly comparable to the canonical `5.0x` same-candidate target;
    2. **Candidate 8w vs `default` 1w net estimate:** `W_vs_def(s) = 1 / (s + R_neg * (1 - s) / E_8)` — reflects any negotiation expansion ratio `R_neg` relative to `default`.
    Deferred solo reroutes are modeled sequentially on worker 0 after each parallel batch, pass-1 lagged-LPT uses search-window area as a proxy for the runtime's `pads * round(hpwl)` fallback, and all threshold checks use unrounded floats.

  | `E_8` (lag-LPT proxy) | `W_same` `s=3%` | `W_same` `s=5%` | `W_vs_def` `R_neg=1.05`, `s=3%` | `W_vs_def` `R_neg=1.10`, `s=3%` | `W_vs_def` `R_neg=1.10`, `s=5%` |
  |---:|---:|---:|---:|---:|---:|
  | `5.00x` | 4.46x | 4.17x | 4.28x | 4.11x | 3.86x |
  | `5.50x` *(heuristic)* | 4.85x | 4.49x | 4.65x | 4.46x | 4.17x |
  | `6.00x` | **5.22x** | 4.80x | **5.01x** | 4.81x | 4.46x |
  | `6.50x` | **5.58x** | **5.10x** | **5.36x** | **5.15x** | 4.74x |
  | `7.00x` | **5.93x** | **5.38x** | **5.70x** | **5.48x** | **5.02x** |
  | `7.50x` | **6.28x** | **5.66x** | **6.03x** | **5.80x** | **5.28x** |

  `summarize_stage1.py` prints both tables (`s in {0%, 3%, 5%, 8%}`) using each variant's unrounded `E_8` and `R_neg` on `video`.
- **Archived positive control (2026-11-23).** Replaying the eight saved round trips from each of items 36 and 38 against their raw DRC, SES, inline and separate route reports, and phase totals passed on all 16 records. The stripped-board baselines agreed between the two archives for every demo. StickHub's native/router denominators were 226/233, coldfire's 534/543 and video's 1458/1471. The stripped native DRC listed 499 opens on each of the latter two. Multichannel mixer had 40 off-board connections and zero on-board opens. These older reports exercise the producer schemas independently of the six-arm experiment.
- **Stage 1 Triage Discipline (Board-Subset Screen — NOT an All-Board Speed Verdict):**
  - **Advance to Stage 2 PC timing** (only after the coordinator grants the PC slot) if at least one setting `N in {0, 1, 2, 3, 4}` has `0` new KiCad DRC, routed `>= default` on the screened boards, total expansions `<= 1.10x` on `video` and `coldfire`, and an Amdahl sensitivity profile on `video` plausible to clear the canonical `5.0x` target (triage heuristic `E_8 >= 5.5x`, read alongside the sensitivity table above).
  - **Scope caveat:** A negative on this 5-board cloud subset is a **screen result** — per `AGENTS.md`, a board subset never establishes a definitive all-board speed verdict. If no variant passes Stage 1, report the exact greedy DSATUR color counts, cut ratios, expansion ratios, routed counts, and sensitivity figures to Lee and the coordinator to decide next steps.

### Stage 2: Wall-Clock Timing on Lee's PC (Only After Coordinator Grants the PC Slot)

Run on Lee's PC (`AMD Ryzen 9 9950X3D2`, Windows 11 Pro, `--large-pages --max-scratch-mb 8192`) with `tools/ab_bench.py`:
1. Winning `--conflict-color N` at `--threads 1` vs `--threads 8` (3+ interleaved rounds, `--require-identical`) across **all 8 KiCad demos** and **all 21 KRT boards** (`bench/corpus/krt`).
2. Winning `--conflict-color N` at `--threads 8` vs `main` at `--threads 8` (3+ interleaved rounds) across all 29 boards to verify end-to-end speedup, routed counts, and DRC.
3. Verify item 12's canonical **Done when**: `video` negotiation `>= 5.0x` faster at 8 threads than at 1, total expansions within `+10%`, routed counts not lower, 0 new DRC, determinism green.
