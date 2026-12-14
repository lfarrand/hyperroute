# Step R2: Replay — long legal segments and free rectangles in hard windows (2026-12-14)

Evidence for **Step R2** ([docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md), unlocked by Step M5) and the conditional trigger for **Step R7** (GPU filter for gridless candidates, Plan item 19).

## Scope and method

We captured real costly 4-layer search windows directly from HyperRoute's live routing of `video` (6 windows spanning `negotiate 1` open/medium and `endgame` congested hard-mode) and `kit-dev-coldfire-xilinx_5213` (3 windows spanning `negotiate 1` open, `second chance` exact-blocked-edge congested, and `cleanup` 52%-copper congested), with exact per-layer static legality, dynamic foreign copper occupancy, legal through-via sites, and HyperRoute's exact near-obstacle / diagonal `edge_ok_ro` + `segment_exact_conflict` blocked edges (`0` to `4,208` exact blocked edges per window).

Every window was replayed deterministically in [tools/gridless_window_replay.py](../../../tools/gridless_window_replay.py) under three identical-rule arms (same grid pitch, width, clearance, via spacing, via cost, bend cost, and default octile heuristic; **0 obstacle/copper clearance violations** permitted):

1. **Baseline — Exact 3D Octilinear Grid A\***: unit-step octilinear search matching HyperRoute's default `search_window` legality and cost model.
2. **Arm 1 — Line Exploration (Mikami/Tabuchi + octilinear jump rays)**: straight (0°/90°) and 45° rays cast from each popped decision state to the next obstacle, exact-blocked edge, forced corner opening, target projection, or strategic legal via site, with explicit grid fallback when blocked. Charges both **grid-marching work** (`ray_steps + exact_checks + via_ray_probes + via_checks + fallback`) and **geometric ray queries** (`ray_casts + via_decision_checks`, representing an `O(log N)` BVH/interval ray index).
3. **Arm 2 — Expansion Rectangles (Finch connected free rooms per layer)**: deterministic 2-way (horizontal-first vs vertical-first) maximal free-rectangle decomposition guaranteeing all interior orthogonal and diagonal edges are clear of `blocked_edges`, orthogonal portals wide enough for the track, and inter-layer legal via-site regions. Explicitly charges **room construction** (`cell_visits + exact_checks + portal_checks`), **invalidation and local rebuild after a conflicting net's copper trace crosses the window**, search checks, and **grid fallback** when narrow slots or diagonal-only corners reject orthogonal portals.

Every path returned by all three arms (**27 of 27 paths** across the 9 real windows) was independently verified by `verify_path()` for start/target connectivity, octilinear legality, zero static/copper/exact-edge violations, legal via sites, and `via_spacing_um`.

## Per-window results (9 real windows from `video` and `coldfire`)

### Decisions, charged work, copper invalidation, and verification

| Window | Regime / Phase | Dims (L×W×H) | Blocked (Copper) | Live HR exp | Grid A\* dec | Line dec (×Grid) | Line march work (×Grid) | Line geom queries (×Grid work) | Rect dec (×Grid) | Rect build + search (×Grid) | Rect search only (×Grid) | Rooms (mean area) | Copper inv. rebuild (% build) | Verified |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---:|
| `video_w1_open` | open / neg 1 | 4×145×100 | 6.0% (0.0%) | 3,723 | 4,645 | 3,769 (0.81×) | 2,542,833 (61.04×) | 30,235 (0.73×) | 215 (0.05×) | 568,694 (13.65×) | 22,132 (0.53×) | 50 (1,090) | 103,238 (18.9%) | PASS |
| `video_w4_open` | open / neg 1 | 4×205×317 | 16.4% (0.4%) | 6,957 | 6,456 | 6,102 (0.95×) | 5,844,535 (101.95×) | 48,229 (0.84×) | 142 (0.02×) | 2,338,215 (40.79×) | 4,462 (0.08×) | 200 (1,087) | 7,930 (0.3%) | PASS |
| `video_w7_medium` | medium / neg 1 | 4×334×264 | 31.1% (0.4%) | 23,897 | 23,549 | 13,539 (0.57×) | 17,586,590 (82.98×) | 107,945 (0.51×) | 1,602 (0.07×) | 2,184,944 (10.31×) | 179,497 (0.85×) | 1,121 (217) | 14,005 (0.7%) | PASS |
| `video_w23_congested_hard` | congested / endgame | 4×187×55 | 45.6% (39.2%) | 9,288 | 9,372 | 3,397 (0.36×) | 1,472,384 (17.56×) | 25,304 (0.30×) | 1,930 (0.21×) | 226,462 (2.70×) | 26,945 (0.32×) | 479 (47) | 16,217 (8.1%) | PASS |
| `video_w20_congested_hard` | congested / endgame | 4×385×66 | 59.3% (26.7%) | 14,396 | 17,857 | 6,768 (0.38×) | 2,008,981 (12.56×) | 46,137 (0.29×) | 4,485 (0.25×) | 416,864 (2.61×) | 32,580 (0.20×) | 1,586 (26) | 10,657 (2.8%) | PASS |
| `video_w24_congested_hard` | congested / endgame | 4×417×221 | 61.5% (40.9%) | 16,689 | 24,050 | 4,959 (0.21×) | 1,874,288 (8.71×) | 34,200 (0.16×) | 5,499 (0.23×) | 1,455,735 (6.76×) | 111,405 (0.52×) | 3,931 (36) | 25,084 (1.9%) | PASS |
| `coldfire_w1_open` | open / neg 1 | 4×233×168 | 9.0% (0.0%) | 9,537 | 9,513 | 3,986 (0.42×) | 1,702,189 (19.88×) | 30,512 (0.36×) | 2,833 (0.30×) | 1,418,499 (16.57×) | 153,097 (1.79×) | 693 (206) | 31,488 (2.5%) | PASS |
| `coldfire_w20_congested_hard` | congested / 2nd chance | 4×120×72 | 47.9% (29.2%) | 8,201 | 9,532 | 4,034 (0.42×) | 966,819 (11.36×) | 27,796 (0.33×) | 3,185 (0.33×) | 172,723 (2.03×) | 31,777 (0.37×) | 760 (24) | 2,178 (1.6%) | PASS |
| `coldfire_w26_congested_hard` | congested / cleanup | 4×158×210 | 58.6% (52.4%) | 7,547 | 7,360 | 2,119 (0.29×) | 634,956 (9.59×) | 14,454 (0.22×) | 1,121 (0.15×) | 515,323 (7.79×) | 5,752 (0.09×) | 2,510 (22) | 12,247 (2.4%) | PASS |

### Path quality and real candidate batch sizes (Step R7 trigger evidence)

| Window | Grid cost / vias | Line cost / vias (max seg) | Rect cost / vias | Line per-dec batch (min/p50/p95/max) | Line exact-f wave (p50/p95/max) | Line +1-step wave (p50/max) | Rect per-dec batch (p50/p95/max) | Rect exact-f wave (p50/p95/max) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `video_w1_open` | 72.2 / 1 | 72.2 / 1 (34) | 73.5 / 1 | 3 / 10 / 10 / 11 | 500 / 887 / 1,868 | 1,134 / 10,800 | 101 / 198 / 208 | 104 / 198 / 417 |
| `video_w4_open` | 136.2 / 1 | 136.2 / 1 (102) | 138.2 / 1 | 2 / 10 / 10 / 10 | 39 / 5,264 / 9,151 | 1,929 / 14,605 | 14 / 68 / 623 | 35 / 221 / 1,407 |
| `video_w7_medium` | 176.9 / 0 | 177.1 / 0 (77) | 208.8 / 0 | 2 / 9 / 10 / 10 | 2,036 / 6,456 / 6,726 | 14,589 / 19,212 | 93 / 273 / 626 | 539 / 1,152 / 1,194 |
| `video_w23_congested_hard` | 154.6 / 1 | 155.5 / 1 (49) | 168.3 / 1 | 1 / 7 / 10 / 11 | 20 / 432 / 1,168 | 527 / 3,317 | 7 / 51 / 115 | 177 / 1,555 / 2,315 |
| `video_w20_congested_hard` | 392.3 / 2 | 394.2 / 2 (92) | 462.5 / 2 | 0 / 7 / 9 / 10 | 10 / 41 / 163 | 469 / 1,588 | 4 / 27 / 82 | 20 / 403 / 1,254 |
| `video_w24_congested_hard` | 301.6 / 2 | 302.1 / 2 (56) | 376.7 / 1 | 0 / 7 / 10 / 10 | 18 / 244 / 346 | 490 / 1,737 | 8 / 94 / 193 | 756 / 2,964 / 16,039 |
| `coldfire_w1_open` | 76.5 / 0 | 77.5 / 0 (27) | 98.7 / 0 | 3 / 8 / 10 / 10 | 80 / 368 / 672 | 1,118 / 4,136 | 18 / 228 / 275 | 2,341 / 11,173 / 12,291 |
| `coldfire_w20_congested_hard` | 102.1 / 1 | 103.4 / 1 (23) | 137.2 / 2 | 0 / 7 / 10 / 11 | 20 / 144 / 310 | 407 / 1,502 | 4 / 37 / 177 | 85 / 2,622 / 2,994 |
| `coldfire_w26_congested_hard` | 227.5 / 2 | 228.1 / 2 (29) | 243.2 / 2 | 0 / 7 / 10 / 10 | 7 / 210 / 321 | 110 / 486 | 4 / 16 / 33 | 17 / 254 / 351 |

## Verdicts

### 1. Arm 1 — Line Exploration: **Do not prototype for default routing (narrow post-negotiation ceiling only)**

- **Decisions saved:** Cuts A\* pops to **0.21×–0.42×** (median **0.37×**, i.e., **2.4×–4.9×** fewer pops) on congested endgame/second-chance/cleanup windows, and **0.42×–0.95×** (median **0.81×**) on open multi-pad `negotiate 1` windows (multi-cell pad footprints launch parallel initial rays before the first hit).
- **Path quality:** Nearly optimal on every window (**within 0.0%–1.3% of Grid A\* cost**, **0 extra vias on all 9 windows**, **0 grid fallbacks needed**), accepting long legal segments of **23–102 grid cells** (`2.1–9.3 mm`).
- **Charged work breaks two ways:**
  - **Grid-marching rays** (`ray_steps + exact_checks + via_ray_probes`) are **8.7×–102× more work than Grid A\*** (median **17.6×**) because overlapping rays repeatedly scan the same open cells.
  - **Spatial-index ray queries** (`ray_casts + via_decision_checks`, assuming an `O(log N)` BVH/interval ray shooter) drop to **0.16×–0.33×** of Grid A\*'s edge checks on congested windows (**0.36×–0.84×** on open windows) with **0 mesh-invalidation work**. However, each `O(log N)` geometric ray query against dynamic copper + static obstacles is ~5–20× heavier than HyperRoute's L1-cached `static_cell_` + `count_` lookup (~2–4 ns), and in negotiation (**69.4%** of `video` time per M5) cells carry non-uniform `hist_` / `count_` prices that obstacle-to-obstacle rays cannot skip without integrating per-cell cost.
- **Whole-board ceiling:** Even if a CPU BVH ray shooter halved hard-mode (`endgame + second chance + cleanup`) search time after Step S1, those phases are **27.7%** of `video` router time in M5 — capping whole-board savings under ~14%. Do not prioritize ahead of Step S1, Step S11/S12, and Step S5–S8 (`--wide-batch`).

### 2. Arm 2 — Expansion Rectangles (Finch free rooms): **NO-GO for per-window or dynamic single-net routing**

- **Decisions saved:** Dramatic on open windows (**0.022×–0.068×**, i.e., **15×–45×** fewer pops!) and strong on congested windows (**0.15×–0.33×**, median **0.22×**). Search-only work beats Grid A\* on **8 of 9 windows** (**0.08×–0.85×**).
- **Construction + invalidation erase the entire win:**
  - Full-window room decomposition visits every cell even when A\* visits a small fraction, making **total charged work 2.03×–40.79× Grid A\*** (median **7.79×**) — worse than Grid A\* on **all 9 windows**.
  - **45° copper fragmentation:** In open `video` windows, rooms average **1,087–1,090 cells** (`50–200` rooms). In congested `endgame`/`cleanup` windows with 27%–52% real copper, diagonal traces and vias shatter free space into **479–3,931 tiny rooms** whose mean area collapses **30×–50×** to **22–47 cells**.
  - **Copper-change invalidation:** Stamping a single conflicting net's trace invalidates **1–32 rooms** (`0.3%–18.9%` of initial build work: **2,178–103,238** work). On `video_w1_open`, invalidating a single 14,500-cell room costs **103,238** rebuild work — **2.48×** what Grid A\* spent routing the entire connection from scratch.
  - **Path quality trade-off:** Portal anchor discretization adds **+1.5% to +34.4% path cost** (`video_w7` `176.9 -> 208.8`, `video_w24` `301.6 -> 376.7`, `coldfire_w20` `102.1 -> 137.2` and `+1` extra via), confirming [docs/GRIDLESS_ROUTING_RESEARCH.md](../../../docs/GRIDLESS_ROUTING_RESEARCH.md).
  - **Narrow-slot fallback:** Confirmed by unit tests — 1-cell openings under `min_portal_cells=2` and diagonal-only corner squeezes reject orthogonal portals and require full Grid A\* fallback.
- **Amortization bar:** Free rooms could only break even if built once over **static obstacles** and reused across **20–50+ frozen-copper searches** without invalidation; HyperRoute's existing `4×4` coarse corridor (`make_corridor`, only **0.47%** of `video` CPU in M5) already captures open-space skipping at a fraction of the build cost.

### 3. Step R7 — GPU filter trigger for gridless candidates: **NO-GO (Item 19 no-go stands)**

- **Real per-decision candidate batch sizes:**
  - **Line Exploration:** **`p50 = 7–10`**, **`p95 = 9–10`**, **`max = 11`** concurrent geometric ray/via queries per decision (physically bounded by `8 + (nl - 1) = 11` on a 4-layer board).
  - **Expansion Rectangles:** **`p50 = 4–8`** on congested windows (`4–101` overall, median **8**), **`max = 626`** on open hub rooms — and intra-room portal transitions are already guaranteed obstacle-free by room construction (zero geometric clearance queries during search).
- **Real per-wave exact-`f` batch sizes** (even if A\* abandoned single-pop ordering and batched all tied `f == f_min` frontier states simultaneously):
  - **Line Exploration:** median across windows **`p50 = 20`**, **`p95 = 368`**; across all 5 congested `endgame`/`second chance`/`cleanup` windows, **`p50 = 7–20`** queries (`1–3` frontier states!) and **`p95 = 41–432`**. Brief spikes (`6,726–9,151`) occur only on initial multi-cell pad ties in open `negotiate 1` windows.
  - **Expansion Rectangles:** median across windows **`p50 = 104`**, congested `video_w20` **`p50 = 20`**, `coldfire_w26` **`p50 = 17`**.
- **Why R7 stays closed:** Dispatching **7–11 queries per decision** or **20–104 queries per exact-`f` wave** to Vulkan/Metal ray queries cannot amortize GPU launch/sync overhead (~10–50 µs) or meet Item 19 / Step R7's **>= 3× end-to-end bar on `video` with identical output**.
- **What board size / regime would change this verdict (per `AGENTS.md`):**
  - Scaling board area alone (e.g., 2×–16× tiled `video`) does **not** raise single-search per-decision fanout: one popped state on an `nl`-layer board still emits at most `8 + (nl - 1)` octilinear rays + vias (`<= 23` even on a 16-layer board).
  - Reopening R7 requires **multi-net lockstep batched ray-casting** across **`>= 128–256` simultaneous independent nets** on a large multi-thousand-net, 8–16 layer design under a frozen-copper Jacobi pass (`--wide-batch`), producing **`>= 2,048` independent geometric queries per wave** against a static-for-the-pass copper BVH — and must then be measured end-to-end on Lee's PC against a multi-core CPU spatial index on that board class.

## Reproducibility

- Replay tool: [tools/gridless_window_replay.py](../../../tools/gridless_window_replay.py)
- Unit tests (96% line coverage): [tests/python/test_gridless_window_replay.py](../../../tests/python/test_gridless_window_replay.py)
- Raw sanitized per-window metrics: [results.json](results.json)
