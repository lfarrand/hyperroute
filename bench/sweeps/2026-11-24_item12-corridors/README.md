# Item 12: disjoint padded-corridor upper bound on all 8 KiCad demos

**Date:** 2026-11-24
**Base commit:** `origin/main` at `d9d00429` (`pc/0006` baselines)
**Branch:** `item-12-corridor-experiment`
**Plan item:** 12 (roadmap step 06)
**Timing:** timing to be measured on the PC in its own slot. Every figure on this page is a deterministic, machine-independent count (A\* expansions, routed connections, and session SHA-256 hashes).

## 1. Question and stop rule

After PR #75 (`--first-pass-at-once`, capped at `1.04x`–`1.05x` on `video` and `coldfire` because Pass 1 is 3.9%–5.4% of negotiation) and draft PR #99 (five conflict-graph colouring variants on `origin/t3/item-12-negotiation-parallelism`, none of which kept the protected routing floors), item 12 remained open for one distinct experiment:

> Test whether searches confined to separate corridors, each corridor including its clearance margin, can supply enough independent work for item 12's **5x** target on the negotiation phase at **8 workers**.
>
> **Stop rule:** measure the 8-worker upper bound in A\* expansions across all 8 KiCad demos before building any parallel candidate. If the bound is under **5x** on `kit-dev-coldfire-xilinx_5213` and `video`, record that as the result and stop: do not build the candidate.

**Verdict: NO-GO (stop rule triggered; candidate not built).**

On the router's actual clearance-padded search domains (`confined_domain`, which confines **100.0%** of negotiation expansions on both `coldfire` and `video`), even the **universal mathematical oracle ceiling** on 8 workers — allowing arbitrary reordering, splitting a multi-pin net's connection searches across workers, and preempting searches with zero overhead, bounded only by the single busiest fine grid cell in each pass — is **under 5.0x on both boards**:

- **`kit-dev-coldfire-xilinx_5213`**:
  - Fixed-commit-order batching (`fixed_order_batch`): **`1.16x`** (`1.22x` with free Pass 1; `26.9%` concurrent expansions)
  - Fixed-commit-order dependency DAG (`fixed_order_dag`): **`1.27x`** (`1.32x` with free Pass 1; `38.5%` concurrent expansions)
  - Intra-net sequential LPT (`net_ordered`): **`3.16x`** (`3.26x` with free Pass 1; `95.7%` concurrent expansions)
  - Unordered 8-worker LPT (`unordered`): **`3.35x`** (`3.46x` with free Pass 1; `92.1%` concurrent expansions)
  - **8-worker mathematical oracle ceiling (`oracle_search`)**: **`4.19x`** (**`4.31x`** even with `--first-pass-at-once`; whole-run Amdahl **`1.73x`** / **`1.74x`**)
- **`video`**:
  - Fixed-commit-order batching (`fixed_order_batch`): **`1.16x`** (`1.20x` with free Pass 1; `25.3%` concurrent expansions)
  - Fixed-commit-order dependency DAG (`fixed_order_dag`): **`1.38x`** (`1.43x` with free Pass 1; `48.6%` concurrent expansions)
  - Intra-net sequential LPT (`net_ordered`): **`3.91x`** (`3.99x` with free Pass 1; `96.7%` concurrent expansions)
  - Unordered 8-worker LPT (`unordered`): **`4.32x`** (`4.40x` with free Pass 1; `97.0%` concurrent expansions)
  - **8-worker mathematical oracle ceiling (`oracle_search`)**: **`4.89x`** (**`4.96x`** even with `--first-pass-at-once`; whole-run Amdahl **`2.31x`** / **`2.33x`**)

On explicit coarse corridors alone (`strict_corridor`, treating local window searches that skip `make_corridor` as un-corridored), the 8-worker oracle ceiling is lower still: **`2.85x`** (`3.00x` free Pass 1; fixed-order DAG **`1.15x`**) on `coldfire` and **`2.70x`** (`2.76x` free Pass 1; fixed-order DAG **`1.05x`**) on `video`.

Even if an ideal oracle pre-shrunk every search's corridor to the **exact 2D cells A\* actually expands** plus its clearance margin (`expanded_footprint`), `coldfire`'s 8-worker mathematical ceiling is still **`4.77x`** (`4.89x` with free Pass 1), non-preemptive 8-worker LPT (`unordered`) is **`3.63x`** on `coldfire` and **`4.74x`** on `video`, and **fixed-commit-order DAG** (required to commit in a fixed order with byte-identical non-stale maps) is **`1.31x`** on `coldfire` and **`1.45x`** on `video` (**`1.58x`** and **`1.80x`** even for zero-slack 1-cell clairvoyant `path_footprint` tubes).

---

## 2. Method (`--profile-corridors`, `src/corridor_profile.hpp`)

### 2.1 Clearance-margin dilation

Two concurrent searches `u` and `v` can neither stamp into cells the other reads nor create a shared congestion or clearance-margin interaction when their 2D search domains, each dilated by its net's shared-grid stamp-and-margin reach, are disjoint:

```text
r_um(u) = max(0, max(stamp_r(u), via_stamp_r(u)) - 0.5 * w_def) + soft_extra + m
```

where `stamp_r(u) = 0.5 * (w_u + w_def) + max(c_u, c_def)` and `via_stamp_r(u) = 0.5 * (via_dia(u) + w_def) + max(c_u, c_def)` are `NetPlan`'s exact shared-grid occupancy radii, `m = 10 µm` is the safety margin (`add_count_m`), and `soft_extra` is `sx_` when `--converge soft-margin` is on (`0` by default). On `GridRouter`'s `g_um` grid, `detail::disk_half_widths(r_um(u), g_um)` computes the exact per-`|dy|` horizontal half-width using `std::sqrt(dx^2 + dy^2) * g_um <= r_um + 1e-9`, matching `GridRouter::disk_offsets` across platforms.

Why this dilation is exact for independence on the negotiated grid:
- Stamping net `u` writes `occ_` within `stamp_r(u)` and `margin_occ_` within `stamp_r(u) + m` of `u`'s vertices.
- A default-class net `v` reads `occ_` and `margin_occ_` only at its own candidate vertices (`r_um(v) >= 0.5 * w_def + c_def + m > 0`), while a wider/higher-clearance class net `v` reads a disk of radius `max(0, max(r_track(v), r_via(v)))` around its candidate vertices, which is at most `r_um(v) - m`.
- Whenever `dilate(D_u, r_um(u))` and `dilate(D_v, r_um(v))` share no fine `(x, y)` cell, the Euclidean distance between any cell of `D_u` and any cell of `D_v` exceeds `r_um(u) + r_um(v)`, which strictly exceeds `max(stamp_r(u), via_stamp_r(u)) + m + max_query_r(v)` as well as `u` and `v`'s exact copper-to-copper clearance `0.5 * (w_u + w_v) + max(c_u, c_v) + m`. Thus neither search can read any cell the other stamps, nor place copper within clearance of the other.

Each search's dilated 2D footprint (`detail::Footprint2D`) is stored as canonical sorted non-overlapping row intervals (`RowSpan{y, x0, x1}`) plus an `8x8` fine-cell block bitmask (`tile_bits`) for fast non-rectangular rejection before exact span-merge intersection. Diagonal corridors whose axis-aligned bounding boxes overlap heavily are therefore tested by their true 2D tube geometry, never by bounding box.

### 2.2 Four nested corridor footprint definitions

Every negotiation search unit records `expansions = fine_expansions + coarse_expansions` (so the sum across all recorded searches in `negotiate p` equals `PhaseProfile::expansions` identically) and builds four nested 2D footprints, from strictest to most optimistic:

1. **`strict_corridor`** — explicit coarse corridors (`cx.corr_on`: `make_corridor` with `kCorridorR = 2`, or `global_corridor_search` when `--global-route` is active) clipped to `[rx0..rx1] x [ry0..ry1]` and dilated by `r_um(u)`. Searches that run in a local window without `cx.corr_on` or fall back to the full board are treated as un-corridored (`full_board = true`).
2. **`confined_domain`** — the router's actual search domain, dilated by `r_um(u)`: `strict_corridor` when `cx.corr_on`, else the search window `[rx0..rx1] x [ry0..ry1]` dilated by `r_um(u)` (`full_board = true` only when the dilated window covers `[0..nx-1] x [0..ny-1]`).
3. **`expanded_footprint`** — the exact 2D cells popped and expanded by A\* during that search, dilated by `r_um(u)`. Because *any* corridor that preserves the A\* search without pruning explored states must contain every expanded cell, `expanded_footprint` is a subset of **every** search-preserving corridor design (no matter how narrow or irregular).
4. **`path_footprint`** — the exact 2D vertices of the realized path `path` (or expanded/start cells if the search failed), dilated by `r_um(u)`. This is a clairvoyant zero-slack 1-cell tube around the final wire/via path itself.

### 2.3 Six 8-worker span models per pass

For a pass `p` with total expansions `W_p`, heaviest single search `S_max(p)`, heaviest net `N_max(p)`, and exact single-fine-cell peak load

```text
L_max(p) = max_{(x, y)}  sum_{s : (x, y) in Footprint(s)} expansions(s)
```

(computed exactly across all `nx * ny` fine cells by a 2D row difference sweep), `src/corridor_profile.hpp` computes six 8-worker spans:

1. **`oracle_search`** (`max(ceil(W_p / 8), L_max(p), S_max(p))`): **universal mathematical lower bound on 8-worker span** (hence universal upper bound `sum W_p / sum span` on 8-worker speed-up). Because no two searches whose footprints contain the same fine cell `(x, y)` may run at the same instant, the total expansions containing `(x, y)` must execute sequentially in *every* legal disjoint-corridor schedule — even with clairvoyant ordering, arbitrary preemption/resume, zero scheduling overhead, and parallelizing sibling connection searches of the same multi-pin net.
2. **`oracle_net`** (`max(ceil(W_p / 8), L_max(p), N_max(p))`): universal mathematical ceiling when each net's connection searches build its Steiner tree sequentially (`tree` grows pad by pad).
3. **`unordered`**: greedy Longest-Processing-Time-first (LPT) non-preemptive list schedule on 8 workers subject only to pairwise-disjoint footprints among simultaneously active searches (ignores commit order and intra-net tree order).
4. **`net_ordered`**: critical-path LPT list schedule on 8 workers keeping each net's own connection searches sequential while allowing arbitrary cross-net reordering whenever active footprints are pairwise disjoint.
5. **`fixed_order_dag`**: exact dependency-DAG list schedule on 8 workers for Step 3's *"routes disjoint-corridor searches at once and commits in a fixed order"* requirement. Search `j` waits only for earlier searches `i < j` of the same net or whose padded footprint overlaps `j`'s; non-overlapping searches bypass earlier ones freely and produce the exact sequential map state.
6. **`fixed_order_batch`**: synchronized batches of up to 8 ready searches in commit order (barrier at the end of each batch, matching `run_batch`).

`analyse_corridors.py` also evaluates every bound **with Pass 1 free** (`--first-pass-at-once`, where `pres_ == 0` so Pass 1 needs no corridor disjointness and its 8-worker span is `max(ceil(W_1 / 8), N_max(1))`), plus the whole-run Amdahl bound (`total_expansions / (neg_span_8 + post_neg_expansions)`).

---

## 3. Baseline identity check across all 8 KiCad 10.0.8 demos

Prepared from KiCad 10.0.8's installed demos via `tools/kicad_roundtrip.py` (`prepare`) and run with `--threads 8 --max-scratch-mb 8192 --profile-corridors` (`run_sweep.py`). Every board matches `FULL_BASELINES` (`pc/0006`) to the exact single expansion, and on all 5 fast demos (`< 10M` expansions) a paired run with `--profile-corridors` off at `--threads 2` verified byte-identical `.ses` SHA-256:

| Board | Grid (`nx x ny`, `g_um`) | Routed / on-board (off-board) | Passes | Total expansions | Negotiation expansions (% of run) | Pass 1 (% of neg) | `.ses` SHA-256 prefix |
|---|---|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | `251 x 224` (`211.67 µm`) | `20 / 20` (`0`) | 2 | `51,968` | `51,968` (`100.0%`) | `30,284` (`58.3%`) | `5ac6e1e20abe4863` (verified `==` off) |
| `interf_u` | `733 x 687` (`158.75 µm`) | `198 / 200` (`0`) | 19 | `57,178,706` | `21,761,753` (`38.1%`) | `884,247` (`4.1%`) | `39659d734eb9f66e` |
| `pic_programmer` | `1013 x 629` (`158.75 µm`) | `125 / 125` (`0`) | 17 | `5,311,093` | `4,948,442` (`93.2%`) | `471,811` (`9.5%`) | `a637a27bf6527fa0` (verified `==` off) |
| `StickHub` | `236 x 565` (`71.43 µm`) | `231 / 233` (`0`) | 40 | `6,632,984` | `5,964,413` (`89.9%`) | `284,358` (`4.8%`) | `d089c233bb715aba` (verified `==` off) |
| `multichannel_mixer-unrouted` | `1105 x 1115` (`100.00 µm`) | `160 / 160` (`40`) | 10 | `4,414,300` | `3,858,093` (`87.4%`) | `408,249` (`10.6%`) | `6e5743eeaed2d978` (verified `==` off) |
| `complex_hierarchy` | `640 x 510` (`158.75 µm`) | `112 / 112` (`0`) | 9 | `1,020,459` | `911,873` (`89.4%`) | `222,856` (`24.4%`) | `ea4b76898c094cfa` (verified `==` off) |
| `kit-dev-coldfire-xilinx_5213` | `1865 x 1085` (`84.67 µm`) | `526 / 543` (`0`) | 16 | `192,475,837` | `106,811,839` (`55.5%`) | `5,720,383` (`5.4%`) | `f9e47e54b8657a2e` |
| `video` | `3445 x 1181` (`90.71 µm`) | `1360 / 1471` (`0`) | 15 | `715,031,871` | `510,705,762` (`71.4%`) | `20,046,706` (`3.9%`) | `761edb859a2be6eb` |

---

## 4. Per-board 8-worker disjoint-corridor bounds (all 8 KiCad demos)

### 4.1 Where negotiation expansions sit, and bounds on the router's actual padded search domains (`confined_domain`)

Values in brackets `[...]` add free Pass 1 (`--first-pass-at-once`). `Conc. % (DAG / Unord)` is the percentage of negotiation A\* expansions executing with `>= 2` disjoint-corridor searches active simultaneously on 8 workers:

| Board | Neg. searches | Explicit corridor exp % | Local window exp % | Full-board exp % | Peak cell load `sum L_max` (% of neg) | Conc. % (DAG / Unord) | Fixed-order Batch 8w | Fixed-order DAG 8w | Net-ordered LPT 8w | Unordered LPT 8w | **Oracle 8w (`oracle_search`)** | Whole-run Amdahl (Oracle 8w) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 35 | 0.0% | 63.7% | 36.3% | `50,752` (`97.7%`) | `0.0% / 4.7%` | `1.00x` `[1.32x]` | `1.00x` `[1.32x]` | `1.02x` `[1.33x]` | `1.02x` `[1.33x]` | **`1.02x`** `[1.33x]` | `1.02x` `[1.33x]` |
| `interf_u` | 2,559 | 23.9% | 75.0% | 1.1% | `13,259,452` (`60.9%`) | `17.9% / 66.5%` | `1.06x` `[1.10x]` | `1.11x` `[1.15x]` | `1.58x` `[1.63x]` | `1.61x` `[1.65x]` | **`1.64x`** `[1.68x]` | `1.17x` `[1.18x]` |
| `pic_programmer` | 1,134 | 31.9% | 68.1% | 0.0% | `2,047,531` (`41.4%`) | `31.1% / 89.3%` | `1.08x` `[1.16x]` | `1.21x` `[1.30x]` | `1.85x` `[1.93x]` | `2.37x` `[2.47x]` | **`2.42x`** `[2.52x]` | `2.20x` `[2.28x]` |
| `StickHub` | 4,342 | 0.0% | 88.0% | 12.0% | `5,790,298` (`97.1%`) | `0.8% / 5.8%` | `1.00x` `[1.04x]` | `1.00x` `[1.04x]` | `1.03x` `[1.06x]` | `1.03x` `[1.06x]` | **`1.03x`** `[1.06x]` | `1.03x` `[1.05x]` |
| `multichannel_mixer-unrouted` | 740 | 71.7% | 28.3% | 0.0% | `1,117,532` (`29.0%`) | `60.5% / 96.0%` | `1.14x` `[1.21x]` | `1.60x` `[1.67x]` | `2.17x` `[2.23x]` | `3.31x` `[3.17x]` | **`3.45x`** `[3.28x]` | `2.64x` `[2.55x]` |
| `complex_hierarchy` | 380 | 42.4% | 57.6% | 0.0% | `460,845` (`50.5%`) | `28.3% / 69.4%` | `1.12x` `[1.30x]` | `1.18x` `[1.35x]` | `1.58x` `[1.70x]` | `1.84x` `[1.98x]` | **`1.98x`** `[2.08x]` | `1.79x` `[1.87x]` |
| **`kit-dev-coldfire-xilinx_5213`** | **6,120** | **87.7%** | **12.3%** | **0.0%** | **`25,502,142` (`23.9%`)** | **`38.5% / 92.1%`** | **`1.16x` `[1.22x]`** | **`1.27x` `[1.32x]`** | **`3.16x` `[3.26x]`** | **`3.35x` `[3.46x]`** | **`4.19x` `[4.31x]`** | **`1.73x` `[1.74x]`** |
| **`video`** | **19,225** | **79.5%** | **20.5%** | **0.0%** | **`104,541,421` (`20.5%`)** | **`48.6% / 97.0%`** | **`1.16x` `[1.20x]`** | **`1.38x` `[1.43x]`** | **`3.91x` `[3.99x]`** | **`4.32x` `[4.40x]`** | **`4.89x` `[4.96x]`** | **`2.31x` `[2.33x]`** |

*(Note: on `multichannel_mixer-unrouted` and `ecc83-pp`, `oracle_search` splits multi-pin nets across workers in Pass 1 whereas `free_pass1_span_8` keeps each net's Steiner-tree sequence intact via `max_net_expansions`, which is why `[free P1]` can be slightly tighter than `oracle_search` when one multi-pin power/ground net dominates Pass 1; `oracle_net` is monotonic.)*

### 4.2 Sensitivity across all four footprint definitions (all 8 demos, 8 workers)

To test whether *narrower* corridors could rescue the 5x target without violating `FULL_BASELINES`, the table below compares all four nested footprint definitions on every demo (`DAG` = `fixed_order_dag`, `Unord` = `unordered` LPT, `Oracle` = `oracle_search`, `[free P1]` in brackets):

| Board | `strict_corridor` (DAG / Unord / Oracle `[free P1]`) | `confined_domain` (DAG / Unord / Oracle `[free P1]`) | `expanded_footprint` (DAG / Unord / Oracle `[free P1]`) | `path_footprint` (DAG / Unord / Oracle `[free P1]`) |
|---|---|---|---|---|
| `ecc83-pp` | `1.00x / 1.00x / 1.00x [1.32x]` | `1.00x / 1.02x / 1.02x [1.33x]` | `1.60x / 1.63x / 1.70x [1.70x]` | `1.60x / 1.88x / 1.88x [1.77x]` |
| `interf_u` | `1.01x / 1.18x / 1.19x [1.23x]` | `1.11x / 1.61x / 1.64x [1.68x]` | `1.37x / 2.29x / 2.46x [2.49x]` | `2.53x / 3.86x / 4.99x [5.07x]` |
| `pic_programmer` | `1.00x / 1.21x / 1.21x [1.31x]` | `1.21x / 2.37x / 2.42x [2.52x]` | `1.64x / 3.10x / 3.23x [3.28x]` | `2.08x / 4.90x / 4.90x [4.88x]` |
| `StickHub` | `1.00x / 1.00x / 1.00x [1.03x]` | `1.00x / 1.03x / 1.03x [1.06x]` | `1.23x / 2.52x / 2.64x [2.65x]` | `1.51x / 4.11x / 4.36x [4.27x]` |
| `multichannel_mixer-unrouted` | `1.08x / 2.04x / 2.10x [2.14x]` | `1.60x / 3.31x / 3.45x [3.28x]` | `1.80x / 4.37x / 4.69x [4.29x]` | `2.03x / 5.75x / 6.21x [5.45x]` |
| `complex_hierarchy` | `1.00x / 1.31x / 1.32x [1.52x]` | `1.18x / 1.84x / 1.98x [2.08x]` | `1.56x / 3.92x / 3.96x [3.34x]` | `1.84x / 4.89x / 5.06x [3.99x]` |
| **`kit-dev-coldfire-xilinx_5213`** | **`1.15x / 2.45x / 2.85x [3.00x]`** | **`1.27x / 3.35x / 4.19x [4.31x]`** | **`1.31x / 3.63x / 4.77x [4.89x]`** | **`1.58x / 6.05x / 7.88x [8.00x]`** |
| **`video`** | **`1.05x / 2.52x / 2.70x [2.76x]`** | **`1.38x / 4.32x / 4.89x [4.96x]`** | **`1.45x / 4.74x / 5.63x [5.71x]`** | **`1.80x / 6.50x / 8.00x [8.00x]`** |

Three structural conclusions jump straight out of Section 4.2:
1. **Even `expanded_footprint` (the smallest possible search-preserving corridor around every expanded cell + clearance margin) is strictly below 5.0x on `coldfire` under every model (`4.77x` oracle, `4.89x` free P1, `3.63x` unordered LPT), and below 5.0x on `video` for every non-preemptive 8-worker schedule (`4.74x` unordered LPT, `4.83x` free P1; `4.40x` `net_ordered`).** Any narrower corridor *must* clip A\*'s explored states and alter routes.
2. **Under fixed commit order (`fixed_order_dag`), EVERY demo is at or below `2.53x` (`2.60x` free P1) even for clairvoyant 1-cell `path_footprint` tubes — and on `coldfire` and `video` fixed-order DAG caps at `1.27x`–`1.38x` (`confined_domain`), `1.31x`–`1.45x` (`expanded_footprint`), and `1.58x`–`1.80x` (`path_footprint`).** Preserving sequential map visibility by committing in a fixed order creates long transitive chains (`A` overlaps `B`, `B` overlaps `C`, ...) across shared routing channels.
3. **Bypassing fixed commit order via out-of-order / graph-coloured batches is not free either:** draft PR #99 (`origin/t3/item-12-negotiation-parallelism`) tested five conflict-graph colouring variants that reorder nets into colour classes, and every variant broke the protected `FULL_BASELINES` routed floors.

---

## 5. Per-pass breakdown on `coldfire` and `video`

### 5.1 `kit-dev-coldfire-xilinx_5213` (16 negotiation passes, `106,811,839` expansions)

| Pass | Nets | Batches | Searches | Expansions | Explicit corr. % | Peak cell `L_max` (`confined`) | `strict` DAG / Oracle | `confined` DAG / Unord / Oracle | `expanded` DAG / Unord / Oracle | `path` DAG / Unord | Conflicts after |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 209 | 80 | 534 | `5,720,383` | 78.2% | `1,443,463` | `1.13x / 2.14x` | `1.38x / 3.26x / 3.96x` | `1.57x / 3.59x / 4.49x` | `1.90x / 4.48x` | 177 |
| 2 | 177 | 80 | 500 | `12,081,330` | 80.9% | `2,880,096` | `1.18x / 2.39x` | `1.43x / 3.49x / 4.19x` | `1.48x / 3.64x / 4.53x` | `1.88x / 6.02x` | 126 |
| 3 | 126 | 78 | 444 | `10,052,542` | 86.5% | `2,263,366` | `1.20x / 2.80x` | `1.37x / 3.63x / 4.44x` | `1.40x / 3.66x / 4.75x` | `1.73x / 5.71x` | 100 |
| 4 | 100 | 77 | 408 | `8,329,061` | 88.9% | `1,871,797` | `1.19x / 3.10x` | `1.32x / 3.31x / 4.45x` | `1.36x / 3.50x / 5.10x` | `1.63x / 5.94x` | 82 |
| 5 | 82 | 72 | 378 | `6,797,706` | 89.2% | `1,597,513` | `1.16x / 3.01x` | `1.27x / 3.26x / 4.26x` | `1.32x / 3.55x / 5.08x` | `1.55x / 5.73x` | 76 |
| 6 | 76 | 69 | 367 | `6,631,126` | 90.0% | `1,534,380` | `1.17x / 3.12x` | `1.28x / 3.27x / 4.32x` | `1.33x / 3.52x / 4.91x` | `1.54x / 5.85x` | 73 |
| 7 | 73 | 69 | 357 | `6,323,773` | 91.0% | `1,423,452` | `1.17x / 3.35x` | `1.25x / 3.19x / 4.44x` | `1.30x / 3.57x / 5.52x` | `1.51x / 6.11x` | 73 |
| 8 | 73 | 66 | 356 | `6,038,918` | 89.2% | `1,308,877` | `1.16x / 3.19x` | `1.26x / 3.50x / 4.61x` | `1.31x / 3.94x / 5.44x` | `1.63x / 6.33x` | 70 |
| 9 | 70 | 65 | 352 | `5,532,964` | 89.0% | `1,257,776` | `1.14x / 3.13x` | `1.22x / 3.40x / 4.40x` | `1.27x / 3.77x / 5.32x` | `1.48x / 7.20x` | 67 |
| 10 | 67 | 65 | 350 | `5,702,186` | 88.7% | `1,272,524` | `1.10x / 3.25x` | `1.18x / 3.55x / 4.48x` | `1.22x / 3.86x / 5.47x` | `1.49x / 6.76x` | 64 |
| 11 | 64 | 60 | 331 | `5,083,820` | 89.3% | `1,261,357` | `1.11x / 2.85x` | `1.17x / 3.31x / 4.03x` | `1.21x / 3.56x / 4.66x` | `1.45x / 6.04x` | 72 |
| 12 | 72 | 68 | 348 | `5,899,992` | 88.7% | `1,498,760` | `1.11x / 2.82x` | `1.19x / 3.26x / 3.94x` | `1.23x / 3.63x / 4.82x` | `1.50x / 6.25x` | 65 |
| 13 | 65 | 64 | 338 | `5,712,374` | 90.8% | `1,662,044` | `1.11x / 2.65x` | `1.18x / 3.22x / 3.44x` | `1.21x / 3.38x / 3.75x` | `1.48x / 6.02x` | 69 |
| 14 | 69 | 68 | 348 | `5,536,110` | 90.3% | `1,412,037` | `1.12x / 2.89x` | `1.20x / 3.25x / 3.92x` | `1.24x / 3.65x / 4.51x` | `1.47x / 6.42x` | 73 |
| 15 | 73 | 70 | 359 | `5,733,137` | 89.4% | `1,391,860` | `1.12x / 2.91x` | `1.20x / 3.16x / 4.12x` | `1.23x / 3.64x / 4.47x` | `1.49x / 6.78x` | 67 |
| 16 | 67 | 65 | 350 | `5,636,417` | 90.7% | `1,422,840` | `1.10x / 2.92x` | `1.16x / 3.32x / 3.96x` | `1.18x / 3.81x / 4.24x` | `1.40x / 6.76x` | 68 |

Not a single pass of `coldfire` reaches `5.0x` on `confined_domain` (`3.44x` to `4.61x` oracle, `3.16x` to `3.63x` unordered LPT, `1.16x` to `1.43x` fixed-order DAG): in every pass, `22%`–`29%` of the entire pass's expansions overlap a single fine cell around the fine-pitch QFP (`U102` / `U301`) breakout bottleneck.

### 5.2 `video` (15 negotiation passes, `510,705,762` expansions)

| Pass | Nets | Batches | Searches | Expansions | Explicit corr. % | Peak cell `L_max` (`confined`) | `strict` DAG / Oracle | `confined` DAG / Unord / Oracle | `expanded` DAG / Unord / Oracle | `path` DAG / Unord | Conflicts after |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 371 | 194 | 1,458 | `20,046,706` | 88.4% | `4,005,989` | `1.04x / 3.18x` | `1.33x / 4.28x / 5.00x` | `1.44x / 4.48x / 5.37x` | `1.76x / 5.75x` | 344 |
| 2 | 344 | 194 | 1,425 | `42,140,480` | 87.2% | `7,310,998` | `1.06x / 3.38x` | `1.33x / 5.05x / 5.76x` | `1.41x / 5.16x / 6.00x` | `1.73x / 7.14x` | 306 |
| 3 | 306 | 189 | 1,375 | `39,479,879` | 87.1% | `6,716,083` | `1.06x / 3.37x` | `1.34x / 5.20x / 5.88x` | `1.41x / 5.24x / 5.97x` | `1.74x / 6.70x` | 282 |
| 4 | 282 | 184 | 1,327 | `36,508,062` | 86.8% | `6,236,033` | `1.05x / 3.32x` | `1.32x / 4.72x / 5.85x` | `1.38x / 5.10x / 6.05x` | `1.71x / 6.01x` | 265 |
| 5 | 265 | 178 | 1,309 | `35,563,865` | 85.2% | `6,203,675` | `1.05x / 3.15x` | `1.33x / 4.75x / 5.73x` | `1.38x / 4.72x / 5.90x` | `1.73x / 6.24x` | 241 |
| 6 | 241 | 174 | 1,282 | `33,766,018` | 81.1% | `6,101,428` | `1.04x / 2.72x` | `1.34x / 4.23x / 5.53x` | `1.39x / 4.47x / 5.59x` | `1.72x / 5.82x` | 231 |
| 7 | 231 | 166 | 1,248 | `33,545,236` | 77.0% | `6,434,739` | `1.04x / 2.52x` | `1.39x / 4.47x / 5.21x` | `1.46x / 5.02x / 6.00x` | `1.75x / 6.18x` | 229 |
| 8 | 229 | 165 | 1,239 | `33,093,466` | 78.3% | `7,106,493` | `1.04x / 2.61x` | `1.39x / 4.28x / 4.66x` | `1.43x / 4.72x / 5.46x` | `1.80x / 6.52x` | 227 |
| 9 | 227 | 167 | 1,240 | `32,611,433` | 79.7% | `7,164,891` | `1.04x / 2.65x` | `1.39x / 4.12x / 4.55x` | `1.48x / 4.61x / 5.40x` | `1.75x / 6.71x` | 213 |
| 10 | 213 | 161 | 1,200 | `34,371,433` | 73.5% | `8,722,906` | `1.04x / 2.41x` | `1.44x / 3.67x / 3.94x` | `1.48x / 4.22x / 4.76x` | `1.94x / 6.81x` | 220 |
| 11 | 220 | 167 | 1,230 | `33,287,721` | 77.5% | `7,153,067` | `1.04x / 2.56x` | `1.40x / 4.11x / 4.65x` | `1.45x / 4.93x / 6.05x` | `1.77x / 6.94x` | 218 |
| 12 | 218 | 167 | 1,213 | `33,460,734` | 74.3% | `6,762,608` | `1.04x / 2.43x` | `1.38x / 4.42x / 4.95x` | `1.46x / 4.87x / 6.49x` | `1.86x / 6.77x` | 228 |
| 13 | 228 | 174 | 1,242 | `33,288,825` | 73.2% | `7,152,592` | `1.05x / 2.38x` | `1.41x / 4.26x / 4.65x` | `1.51x / 5.02x / 6.21x` | `1.92x / 6.54x` | 230 |
| 14 | 230 | 170 | 1,231 | `34,923,655` | 70.8% | `8,718,053` | `1.05x / 2.28x` | `1.50x / 3.78x / 4.01x` | `1.55x / 4.42x / 5.39x` | `1.94x / 6.71x` | 222 |
| 15 | 222 | 169 | 1,206 | `34,618,249` | 71.9% | `8,751,866` | `1.05x / 2.32x` | `1.47x / 3.80x / 3.96x` | `1.54x / 4.17x / 4.43x` | `1.98x / 6.54x` | 227 |

On `video`, early passes (`P02`–`P07`) still route dispersed nets across the board (`5.21x`–`5.88x` oracle, `1.32x`–`1.39x` fixed-order DAG), whereas passes `P08`–`P15` (`52.8%` of negotiation's expansions) concentrate on the five fine-pitch QFPs (`U10`, `U11`, `U22`, `U23`, `U24`) and central bus channels, dropping the single-cell oracle bound to **`3.94x`–`4.95x`** and pulling the 15-pass aggregate down to **`4.89x`** (`4.96x` with free Pass 1) and **`4.32x`** unordered LPT (`1.38x` fixed-order DAG).

---

## 6. Auxiliary cross-check with `--global-route` narrow corridors

What if `make_corridor` (`kCorridorR = 2`, 5-coarse-cell width) is replaced by item 11's narrow congestion-aware global corridors (`--global-route`, `kGlobalCorridorR = 0..1`)? Running `--profile-corridors --global-route` on `coldfire` and `video` (`summary_global_route.json`) shows:

| Board (`--global-route`) | Routed vs `FULL_BASELINES` | Passes | Neg. expansions | `confined_domain` DAG 8w `[free P1]` | `confined_domain` Unord 8w `[free P1]` | `confined_domain` Oracle 8w `[free P1]` | Whole-run Amdahl (Oracle 8w) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `kit-dev-coldfire-xilinx_5213` | `525 / 543` (**`-1`** vs `526`) | 21 | `77,177,377` | **`1.30x`** `[1.35x]` | **`3.19x`** `[3.30x]` | **`4.35x`** `[4.45x]` | `1.53x` `[1.54x]` |
| `video` | `1355 / 1471` (**`-5`** vs `1360`) | 17 | `214,901,049` | **`1.49x`** `[1.55x]` | **`6.42x`** `[6.49x]` | **`8.00x`** `[8.00x]` | `1.80x` `[1.80x]` |

Even with `--global-route`:
1. `--global-route` already violates `FULL_BASELINES` (`coldfire` `-1`, `video` `-5`, and `interf_u` `-9` per item 11's record `pc/0004`).
2. `coldfire` remains strictly below `5.0x` under **every** 8-worker schedule (`4.35x` oracle, `4.45x` free Pass 1, `3.19x` unordered LPT, `1.30x` fixed-order DAG), because the QFP breakout bottleneck still concentrates `23.0%` of negotiation expansions on a single cell.
3. On `video`, any schedule that preserves sequential map visibility by committing in a fixed order (`fixed_order_dag`) is still only **`1.49x`** (`1.55x` with free Pass 1); reaching `6.42x` requires out-of-order corridor colouring without fixed-order barriers, which PR #99 already showed degrades completion further.

---

## 7. Why today's demos cap below 5x, and what board size could differ

Two distinct mechanisms cap disjoint-padded-corridor parallelism on the 8 KiCad demos:

1. **Spatial hotspot concentration in Passes 2..N (`L_max(p)`):** once Pass 1 (`3.9%`–`5.4%` of negotiation on `video` and `coldfire`) finishes, only nets in conflict are re-routed. On single-subsystem boards dominated by one or a few dense packages (`U1` on `StickHub`, `U9` on `interf_u`, `U102`/`U301` on `coldfire`, and the five shared-bus QFPs on `video`), `20.5%` to `97.7%` of all negotiation expansions have padded corridors covering the *same* bottleneck cell. Whenever one cell sits in `> 20%` of negotiation expansions, **no** disjoint-corridor schedule on any number of workers can reach `5.0x`.
2. **Transitive overlap chains under fixed commit order (`fixed_order_dag`):** even when two corridors `A` and `C` are disjoint, an intermediate corridor `B` in the pass order (`A < B < C`) that touches both serializes `A -> B -> C` if `C` must see the exact sequential map state. Across all 8 demos, this collapses fixed-commit-order corridor parallelism to **`1.00x`–`1.60x`** (`1.27x` on `coldfire`, `1.38x` on `video`).

**What board size this technique would be for (`AGENTS.md`):** a large multi-region board (`>= 4M–20M+` cells/layer, e.g. a multi-channel carrier or tiled multi-subsystem board such as item 31's corpus) where several dense subsystems sit physically far apart so that simultaneous conflicts split across *separate* local hotspots (`sum L_max / W_neg < 12%`) AND net ordering or region partitioning breaks cross-board transitive chains. `--profile-corridors` stays in the binary (`off` by default, zero impact when off) so that `L_max`, `unordered_span_8`, and `fixed_order_dag_span_8` can be measured directly in one command when larger boards arrive.

---

## 8. Files and reproduction

- `reports/<board>.json`: deterministic `--report` JSON outputs from `--profile-corridors` on all 8 KiCad 10.0.8 demos (and `reports/<board>_global-route.json` for `coldfire` and `video` with `--global-route`), with wall-clock timing fields stripped.
- `summary_default.json`, `summary_global_route.json`: aggregated per-board and per-pass bound tables produced by `analyse_corridors.py`.
- `analyse_corridors.py`: standalone aggregator (`python3 bench/sweeps/2026-11-24_item12-corridors/analyse_corridors.py bench/sweeps/2026-11-24_item12-corridors/reports/video.json`).
- `run_sweep.py`: runner that invokes `hyperroute --profile-corridors` across a prepared demo manifest, verifies `FULL_BASELINES` expansion/routed counts and byte-identical `.ses` hashes, strips machine wall times, and writes `reports/*.json` and `summary_*.json`.
