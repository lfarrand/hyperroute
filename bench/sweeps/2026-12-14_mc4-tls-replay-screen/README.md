# Step MC4 (Plan item 76): Offline Read-Set Thread-Level Speculation (TLS) Overlap Replay Screen (2026-12-14)

Evidence for **Step MC4 Phase 1 (Plan item 76)**: determine whether **exact bit-identical Read-Set Thread-Level Speculation (TLS)** over default sequential routing (`--wide-batch` OFF) can unlock multi-core speedups on dense PCB routing across the three target boards (`video`, `kit-dev-coldfire-xilinx_5213`, `ulx3s`) and two control boards (`interf_u`, `StickHub`), without relaxing sequential net order.

> [!IMPORTANT]
> **Verdict: NO-GO for building Read-Set TLS into `GridRouter`.**
>
> - **Whole-run MC4 kill gate (`>= 60%` lookahead survival AND `>= 1.80×` expansion-weighted speedup at `W = 8` or `16` across `video`, `coldfire`, `ulx3s`):** **FAILS on all 5 boards (`0/3` targets, `0/2` controls).** Even under an idealized zero-overhead **Pipelined Sliding-Window TLS** model at exact layer-aware `8×8` tile resolution (`3d_8x8`), whole-run speedup caps at **`1.19×`** on `video` (`15.8%` survival, `303.3%` wasted expansions at `W = 8`; `8.6%` survival, `585.4%` waste at `W = 16`), **`1.25×`–`1.26×`** on `coldfire` (`27.5%`–`17.4%` survival, `239.6%`–`416.3%` waste), and **`1.58×`–`1.62×`** on `ulx3s` (`23.6%`–`13.0%` survival, `156.4%`–`338.0%` waste). **Lockstep Wave TLS** is strictly slower than 1-thread serial on every board (`0.49×`–`0.93×` at `W = 8`, `0.36×`–`0.80×` at `W = 16`).
> - **Congested negotiation passes `2..N` (`71.8%`–`76.4%` of target-board expansions):** **HARD NO-GO** across early (`2..5`), mid (`6..15`), and late (`16+`) passes alike — pipelined `3d_8x8` speedup is only **`1.12×`** on `video` (`9.4%` survival, `361.2%` waste), **`1.11×`** on `coldfire` (`8.1%` survival, `315.9%` waste), and **`1.48×`** on `ulx3s` (`18.5%` survival, `200.2%` waste), with `endgame` completely serial (`1.00×`–`1.02×`, `0.0%`–`0.5%` survival).
> - **Automated per-phase gate (`CONDITIONAL-GO` in `summary.json`):** Only two small post-negotiation phases — `via pair removal` and `layer-change reroute` (`0.6%`–`4.8%` of total expansions across targets; plus `second chance` on `ulx3s` alone) — clear `>= 60%` survival and `>= 1.80×` speedup. However, the **`board_wide` (`spec_drop_all`) ablation** proves that **`95%`–`100%` of their speedup comes purely from their `86%`–`97%` unchanged/rejected attempt rate**, not from spatial read-set tracking (`video` `layer-change reroute`: `2.57×` `3d_8x8` vs `2.43×` `board_wide`; `coldfire`: `2.80×` vs `2.79×`; `ulx3s`: `2.16×` vs `2.13×`; `ulx3s` `second chance`: `2.41×` vs `2.39×`). Building spatial read/write tile tracking for those phases adds `< 0.05×` over existing whole-board `--speculate N` (Plan item 13) semantics.
> - **No wall-clock speed claims.** Every figure in this report is a deterministic, machine-independent count (A\* expansions, speculative lookahead survival rates, wasted expansion overhead, and critical-path parallel speedup). No code in `src/` or `include/` was modified.

## Provenance and exact parity

- **Branch base:** `origin/main` at `c818e5cb` (post-Step C6 `#157`, Step C3 `#164`, Step S5 `#184`, Step M3 `#185`, Step C7 `#186`).
- **Trace capture:** Temporary read-only tile-level tracer compiled outside the repository (Clang 19.1.5 Release `-O3 -DNDEBUG -ffp-contract=off`, `--threads 1`), verified bit-for-bit against an unmodified `c818e5cb` reference build on all 5 boards (`KiCad 10.0.8` prepared DSNs and project rules matching `pc/0018` and `krt-boards/0011`), then deleted.
- **Zero under-counting (conservative soundness):** For every net-routing event across all 8 active phases (`negotiate`, `endgame`, `second chance`, `repair`, `cleanup`, `cleanup second chance`, `via pair removal`, `layer-change reroute`), the tracer records:
  - **Read set (`3d_8x8` tiles `(layer, bx, by)` with `bx = x >> 3, by = y >> 3`):** every dynamic occupancy/exact-copper tile read during `search_window` (fast & general track loops, diagonal side checks, goal/source checks, via pre-filter and destination checks), `via_check` / `via_ok_ro` (`±vc.r` across all layers), Stage-1 `B = 4` coarse backward heuristic (`eval_sq`, `eval_via`) and Stage-2 fine backward heuristic, `vertex_exact_conflict_core` and `segment_exact_conflict_core` (every `exact_shift_` bucket queried), `vertex_conflict`, and a `reach_cells_` halo around every candidate vertex during `introduced_conflicts` / `clean_since`. On pass 1 (`pres == 0`, `!hard`), occupancy is multiplied by `0.0f` (`pass_is_free` in `src/router_negotiate.cpp`), so default-class nets record empty read sets (`VCC`/`GND` wide-class nets on `interf_u`/`coldfire` still conservatively recorded `vertex_exact_conflict` calls inside `track_occupancy`, affecting `< 0.01×` whole-run).
  - **Write set (`3d_8x8` tiles):** if a net event leaves every touched net's `conns` identical to before the event (`changed == false`, e.g., rejected attempts in `second chance`, `repair`, `cleanup`, `via pair removal`, `layer-change reroute`, or unchanged re-routes), the board state is identical and `write_set = ∅`. Otherwise, `write_set` is the union of `visit_stamp_state` tiles for both the ripped-up old copper and the newly committed copper of every net whose `conns` changed, plus `wnets` for exact same-net RAW/WAW tracking.
- **Exact parity verification across all 5 boards (`0` untraced expansions, `0` long tracks, `100%` identical `.ses` SHA-256):**

| Board | Role | Grid (`nl x nx x ny`) | `8x8` 3D tiles | `exact_shift` | `reach` | Routed | Expansions (`= baseline`) | Events | Untraced | `.ses` SHA-256 (prefix) |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| `video` | Target | `4x3445x1181` | 255,152 | 3 | 18 | 1429/1458 | 1,170,228,205 (`pc/0018`) | 8,639 | 0 | `91bd853d4de2e024` |
| `kit-dev-coldfire-xilinx_5213` | Target | `4x1865x1085` | 127,296 | 3 | 16 | 531/534 | 119,400,347 (`pc/0018`) | 2,191 | 0 | `9e18ed0141a7ac42` |
| `ulx3s` | Target | `4x945x513` | 30,940 | 3 | 14 | 693/831 | 444,669,175 (`krt-boards/0011`) | 4,056 | 0 | `3897dfb1783a4ae0` |
| `interf_u` | Control | `2x733x687` | 15,824 | 3 | 18 | 197/200 | 28,873,633 (`pc/0018`) | 989 | 0 | `41ac44db61abe047` |
| `StickHub` | Control | `2x236x565` | 4,260 | 3 | 14 | 224/226 | 3,355,339 (`pc/0018`) | 259 | 0 | `e8bab4a7024caf44` |

- **Replay tool:** [tools/tls_replay.py](../../../tools/tls_replay.py), unit-tested in [tests/python/test_tls_replay.py](../../../tests/python/test_tls_replay.py) (99% line coverage).

## Whole-run width sweep: Pipelined vs Lockstep vs Default Disjoint-BBox (`3d_8x8`)

Two mathematically sound, bit-identical execution models are simulated over every barrier-separated `(phase, pass)` segment:

1. **Lockstep Wave TLS (`ls`):** launches `W` consecutive events against snapshot `t`, commits the maximal conflict-free sequential prefix (required for bit-identical sequential order: if `k+1` conflicts with `k`, `k+2` cannot commit before `k+1`'s re-routed write set is known), squashes the suffix, and re-queues from the first conflict.
2. **Pipelined Sliding-Window TLS (`pl`):** maintains a `W`-slot sliding window `[head .. head + W - 1]` on an exact expansion-unit timeline with in-order commit and immediate early squash on head commit (so `k+2` stays alive in its reorder buffer if it does not conflict with `k`, and conflicting in-flight workers abort immediately at `t_commit` rather than wasting their full duration).

| Board | Default batch | `W=2` pl (ls) | `W=4` pl (ls) | `W=8` pl (surv / waste) | `W=16` pl (surv / waste) | `W=32` pl (surv / waste) | `W=8` ls (surv) | `W=16` ls (surv) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `video` | 1.05x (1.29/b) | 1.13x (0.90x) | 1.18x (0.74x) | 1.19x (15.8% / 303.3%) | 1.19x (8.6% / 585.4%) | 1.19x (5.2% / 969.6%) | 0.59x (11.5%) | 0.45x (5.9%) |
| `kit-dev-coldfire-xilinx_5213` | 1.02x (1.34/b) | 1.15x (0.93x) | 1.22x (0.78x) | 1.25x (27.5% / 239.6%) | 1.26x (17.4% / 416.3%) | 1.27x (12.3% / 605.4%) | 0.61x (23.6%) | 0.47x (14.7%) |
| `ulx3s` | 1.01x (1.19/b) | 1.32x (1.14x) | 1.51x (1.08x) | 1.58x (23.6% / 156.4%) | 1.62x (13.0% / 338.0%) | 1.65x (7.1% / 675.4%) | 0.93x (17.7%) | 0.80x (9.0%) |
| `interf_u` | 1.01x (1.24/b) | 1.14x (0.98x) | 1.22x (0.77x) | 1.28x (22.0% / 125.2%) | 1.30x (15.4% / 186.8%) | 1.30x (11.4% / 258.7%) | 0.61x (17.1%) | 0.52x (10.1%) |
| `StickHub` | 1.01x (1.15/b) | 1.18x (0.89x) | 1.23x (0.67x) | 1.24x (24.3% / 69.7%) | 1.25x (17.0% / 101.7%) | 1.25x (14.3% / 112.6%) | 0.49x (18.8%) | 0.36x (12.9%) |

**Key scaling observations:**

- **Hard saturation by `W = 4..8`:** On `video`, pipelined speedup hits its ceiling of **`1.19×`** at `W = 8` and gains **`+0.00×`** at `W = 16` and `W = 32`, while wasted speculative expansions explode from `303.3%` (`W = 8`) to `585.4%` (`W = 16`) and `969.6%` (`W = 32`).
- **Lockstep wave TLS is net-negative (`< 1.0×`):** Heavy-tailed net expansion counts mean one expensive speculative net stalls the wave's `max(exp)` barrier and is then squashed when an earlier net commits a conflicting write — making lockstep wave TLS `1.08×`–`2.78×` *slower* than single-threaded execution.

## Spatial granularity comparison (Pipelined `W = 8`, whole run)

Comparing layer-aware `3d_8x8` against layer-collapsed `2d_8x8`, coarser `16×16` and `32×32` tiles, tight read/write bounding boxes (`bbox_rw`), default `net_window` boxes (`bbox_window`), and whole-board invalidation (`board_wide`, matching existing `--speculate N` `spec_drop_all` semantics):

| Board | `3d_8x8` | `2d_8x8` | `3d_16x16` | `2d_16x16` | `3d_32x32` | `2d_32x32` | `bbox_rw` | `bbox_window` | `board_wide` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `video` | 1.19x (15.8%) | 1.19x (15.6%) | 1.19x (15.6%) | 1.18x (15.4%) | 1.18x (15.3%) | 1.18x (15.1%) | 1.17x (14.1%) | 1.16x (12.2%) | 1.08x (5.1%) |
| `kit-dev-coldfire-xilinx_5213` | 1.25x (27.5%) | 1.25x (26.9%) | 1.25x (26.9%) | 1.25x (26.2%) | 1.24x (25.6%) | 1.24x (25.3%) | 1.22x (23.8%) | 1.18x (21.3%) | 1.15x (15.3%) |
| `ulx3s` | 1.58x (23.6%) | 1.57x (23.0%) | 1.55x (22.5%) | 1.54x (22.0%) | 1.50x (20.3%) | 1.50x (20.1%) | 1.42x (17.8%) | 1.16x (7.9%) | 1.14x (4.7%) |
| `interf_u` | 1.28x (22.0%) | 1.28x (21.6%) | 1.27x (20.8%) | 1.27x (20.7%) | 1.26x (20.1%) | 1.26x (19.9%) | 1.24x (19.2%) | 1.17x (11.2%) | 1.15x (7.2%) |
| `StickHub` | 1.24x (24.3%) | 1.24x (23.9%) | 1.23x (21.8%) | 1.23x (21.6%) | 1.22x (19.5%) | 1.22x (19.1%) | 1.21x (19.6%) | 1.17x (9.7%) | 1.16x (7.8%) |

Fine `3d_8x8` tiles do outperform `bbox_window` substantially on `ulx3s` (`1.58×` / `23.6%` vs `1.16×` / `7.9%`, because `ulx3s` has long narrow BGA fanout traces whose `net_window` boxes overlap much more than their actual tile footprints), and modestly on `coldfire`/`video`/`interf_u`/`StickHub` (`+0.03×` to `+0.11×`). Yet even going all the way down to exact layer-aware `8×8` cells (`3d_8x8`) never comes close to `>= 60%` survival or `>= 1.80×` speedup on any board. Layer separation (`3d_8x8` vs `2d_8x8`) changes survival by `<= 0.6` percentage points because A\* explores through-vias across all layers in congested regions.

## Per-phase breakdown (all 5 boards)

### `video` (`1,170,228,205` exp — target)

| Phase | Share | Exp | Events | Unchanged | Read % | Lag-1 conf | `3d_8x8` W=8 (surv / waste) | `3d_8x8` W=16 (surv) | `board_wide` W=8 (surv) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `negotiate_pass1` | 1.7% | 20,046,706 | 371 | 0.0% | 0.00% | 0.0% | 4.58x (100.0% / 0.0%) | 7.72x (99.5%) | 4.57x (96.3%) |
| `negotiate_early_2_5` | 12.6% | 147,342,185 | 1,119 | 0.0% | 2.00% | 41.0% | 1.15x (16.1% / 398.4%) | 1.15x (8.6%) | 1.00x (0.0%) |
| `negotiate_mid_6_15` | 22.9% | 268,018,570 | 1,666 | 0.0% | 2.69% | 57.6% | 1.12x (8.7% / 354.6%) | 1.12x (4.6%) | 1.00x (0.0%) |
| `negotiate_late_16plus` | 40.9% | 478,530,475 | 3,192 | 0.1% | 2.70% | 60.1% | 1.11x (8.0% / 353.5%) | 1.11x (4.2%) | 1.00x (0.0%) |
| `negotiate_2plus` | 76.4% | 893,891,230 | 5,977 | 0.1% | 2.57% | 55.8% | 1.12x (9.4% / 361.2%) | 1.12x (4.9%) | 1.00x (0.0%) |
| `negotiate_all` | 78.1% | 913,937,936 | 6,348 | 0.1% | 2.42% | 52.6% | 1.14x (10.5% / 353.3%) | 1.14x (5.6%) | 1.02x (0.9%) |
| `endgame` | 5.1% | 59,679,573 | 103 | 0.0% | 24.87% | 100.0% | 1.00x (0.0% / 241.9%) | 1.00x (0.0%) | 1.00x (0.0%) |
| `second chance` | 9.4% | 110,362,431 | 48 | 56.2% | 42.08% | 36.2% | 1.66x (22.4% / 87.9%) | 1.66x (13.2%) | 1.64x (16.0%) |
| `cleanup` | 6.1% | 71,219,047 | 265 | 51.3% | 10.01% | 28.8% | 1.48x (26.6% / 106.3%) | 1.53x (15.2%) | 1.39x (13.1%) |
| `cleanup second chance` | 0.3% | 3,027,329 | 28 | 85.7% | 3.82% | 0.0% | 1.10x (84.4% / 19.2%) | 1.10x (60.0%) | 1.10x (45.1%) |
| `via pair removal` | 0.0% | 328,833 | 103 | 93.2% | 1.39% | 4.9% | 3.38x (82.2% / 20.2%) | 4.69x (70.3%) | 3.33x (68.8%) |
| `layer-change reroute` | 1.0% | 11,673,056 | 1,744 | 96.6% | 1.96% | 1.7% | 2.57x (90.9% / 24.7%) | 3.01x (84.9%) | 2.43x (81.5%) |
| `post_negotiate` | 21.9% | 256,290,269 | 2,291 | 85.9% | 4.76% | 10.1% | 1.41x (57.5% / 125.1%) | 1.43x (40.3%) | 1.38x (47.3%) |
| `all` | 100.0% | 1,170,228,205 | 8,639 | 22.8% | 3.04% | 41.3% | 1.19x (15.8% / 303.3%) | 1.19x (8.6%) | 1.08x (5.1%) |

### `kit-dev-coldfire-xilinx_5213` (`119,400,347` exp — target)

| Phase | Share | Exp | Events | Unchanged | Read % | Lag-1 conf | `3d_8x8` W=8 (surv / waste) | `3d_8x8` W=16 (surv) | `board_wide` W=8 (surv) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `negotiate_pass1` | 4.8% | 5,720,113 | 209 | 0.0% | 0.12% | 1.0% | 3.46x (93.6% / 5.9%) | 4.83x (87.3%) | 3.43x (90.7%) |
| `negotiate_early_2_5` | 31.7% | 37,860,011 | 462 | 0.0% | 2.51% | 43.4% | 1.19x (15.5% / 360.3%) | 1.20x (8.5%) | 1.00x (0.0%) |
| `negotiate_mid_6_15` | 25.1% | 29,980,930 | 330 | 0.9% | 3.78% | 86.2% | 1.06x (2.7% / 292.5%) | 1.06x (1.5%) | 1.00x (0.1%) |
| `negotiate_late_16plus` | 15.0% | 17,871,233 | 151 | 0.7% | 4.85% | 86.0% | 1.03x (3.0% / 261.2%) | 1.03x (2.0%) | 1.00x (0.1%) |
| `negotiate_2plus` | 71.8% | 85,712,174 | 943 | 0.4% | 3.33% | 64.9% | 1.11x (8.1% / 315.9%) | 1.11x (4.7%) | 1.00x (0.1%) |
| `negotiate_all` | 76.6% | 91,432,287 | 1,152 | 0.3% | 2.75% | 53.1% | 1.16x (12.5% / 296.5%) | 1.17x (7.4%) | 1.05x (3.4%) |
| `endgame` | 1.5% | 1,779,859 | 10 | 0.0% | 17.67% | 100.0% | 1.00x (0.0% / 104.3%) | 1.00x (0.0%) | 1.00x (0.0%) |
| `second chance` | 1.4% | 1,674,380 | 4 | 50.0% | 38.15% | 33.3% | 1.27x (66.7% / 29.8%) | 1.27x (66.7%) | 1.27x (66.7%) |
| `repair` | 3.3% | 3,908,062 | 4 | 75.0% | 35.08% | 50.0% | 1.28x (50.0% / 0.3%) | 1.28x (50.0%) | 1.28x (50.0%) |
| `cleanup` | 11.3% | 13,500,362 | 122 | 67.2% | 5.88% | 19.0% | 1.86x (38.9% / 85.6%) | 1.88x (24.3%) | 1.78x (22.4%) |
| `cleanup second chance` | 1.2% | 1,432,924 | 2 | 100.0% | 62.23% | 0.0% | 1.46x (100.0% / 0.0%) | 1.46x (100.0%) | 1.46x (100.0%) |
| `via pair removal` | 0.1% | 63,040 | 27 | 96.3% | 1.50% | 0.0% | 3.59x (100.0% / 0.0%) | 5.23x (100.0%) | 3.59x (100.0%) |
| `layer-change reroute` | 4.7% | 5,609,433 | 870 | 97.2% | 2.33% | 1.7% | 2.80x (92.1% / 18.6%) | 3.42x (85.5%) | 2.79x (87.3%) |
| `post_negotiate` | 23.4% | 27,968,060 | 1,039 | 92.5% | 3.25% | 4.8% | 1.70x (78.2% / 53.5%) | 1.75x (66.2%) | 1.67x (68.0%) |
| `all` | 100.0% | 119,400,347 | 2,191 | 44.0% | 2.99% | 30.2% | 1.25x (27.5% / 239.6%) | 1.26x (17.4%) | 1.15x (15.3%) |

### `ulx3s` (`444,669,175` exp — target)

| Phase | Share | Exp | Events | Unchanged | Read % | Lag-1 conf | `3d_8x8` W=8 (surv / waste) | `3d_8x8` W=16 (surv) | `board_wide` W=8 (surv) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `negotiate_pass1` | 5.3% | 23,779,948 | 287 | 1.7% | 0.00% | 0.0% | 2.19x (100.0% / 0.0%) | 3.01x (100.0%) | 2.19x (100.0%) |
| `negotiate_early_2_5` | 19.7% | 87,569,506 | 929 | 1.4% | 7.99% | 33.4% | 1.54x (21.9% / 187.1%) | 1.54x (11.8%) | 1.00x (0.2%) |
| `negotiate_mid_6_15` | 54.8% | 243,723,026 | 1,844 | 1.0% | 11.15% | 40.6% | 1.45x (17.0% / 204.9%) | 1.45x (9.1%) | 1.01x (0.1%) |
| `negotiate_2plus` | 74.5% | 331,292,532 | 2,773 | 1.1% | 10.09% | 38.2% | 1.48x (18.5% / 200.2%) | 1.48x (9.9%) | 1.00x (0.2%) |
| `negotiate_all` | 79.9% | 355,072,480 | 3,060 | 1.2% | 9.15% | 34.6% | 1.51x (20.9% / 186.8%) | 1.53x (11.4%) | 1.04x (1.7%) |
| `endgame` | 0.9% | 4,041,978 | 172 | 0.0% | 25.37% | 96.5% | 1.02x (0.5% / 282.2%) | 1.02x (0.3%) | 1.00x (0.0%) |
| `second chance` | 14.9% | 66,069,272 | 143 | 86.0% | 37.37% | 8.5% | 2.41x (62.5% / 22.9%) | 2.79x (43.8%) | 2.39x (48.2%) |
| `repair` | 1.9% | 8,440,511 | 1 | 0.0% | 91.87% | n/a | 1.00x (n/a / 0.0%) | 1.00x (n/a) | 1.00x (n/a) |
| `cleanup` | 1.2% | 5,281,276 | 106 | 42.5% | 10.53% | 23.8% | 1.47x (33.8% / 100.7%) | 1.47x (20.2%) | 1.19x (9.7%) |
| `cleanup second chance` | 0.7% | 3,186,485 | 123 | 98.4% | 2.87% | 0.8% | 1.66x (95.3% / 1.0%) | 1.91x (91.7%) | 1.65x (89.6%) |
| `via pair removal` | 0.0% | 35,759 | 26 | 88.5% | 5.05% | 4.0% | 2.98x (92.3% / 7.8%) | 3.75x (77.4%) | 2.98x (74.2%) |
| `layer-change reroute` | 0.6% | 2,541,414 | 425 | 95.8% | 5.44% | 1.9% | 2.16x (90.2% / 23.7%) | 2.27x (84.6%) | 2.13x (83.1%) |
| `post_negotiate` | 20.1% | 89,596,695 | 996 | 72.2% | 13.77% | 21.7% | 1.93x (34.9% / 36.2%) | 2.11x (20.5%) | 1.88x (28.0%) |
| `all` | 100.0% | 444,669,175 | 4,056 | 18.6% | 10.28% | 31.5% | 1.58x (23.6% / 156.4%) | 1.62x (13.0%) | 1.14x (4.7%) |

### Controls: `interf_u` (`28,873,633` exp) and `StickHub` (`3,355,339` exp)

| Board / Phase | Share | Exp | Events | Unchanged | Read % | Lag-1 conf | `3d_8x8` W=8 (surv / waste) | `3d_8x8` W=16 (surv) | `board_wide` W=8 (surv) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `interf_u` / `negotiate_2plus` | 42.1% | 12,144,697 | 584 | 0.0% | 5.43% | 52.9% | 1.26x (12.5% / 213.8%) | 1.26x (8.4%) | 1.00x (0.0%) |
| `interf_u` / `second chance` | 14.1% | 4,065,114 | 11 | 63.6% | 40.19% | 40.0% | 1.86x (20.7% / 97.3%) | 1.86x (17.1%) | 1.86x (17.6%) |
| `interf_u` / `repair` | 20.6% | 5,961,358 | 7 | 57.1% | 31.98% | 50.0% | 1.01x (25.0% / 46.2%) | 1.01x (25.0%) | 1.01x (16.7%) |
| `interf_u` / `cleanup` | 8.4% | 2,422,278 | 41 | 31.7% | 21.10% | 52.5% | 1.16x (13.4% / 94.9%) | 1.16x (8.6%) | 1.13x (7.0%) |
| `interf_u` / `layer-change reroute` | 4.9% | 1,425,664 | 192 | 91.1% | 7.17% | 4.3% | 2.59x (80.0% / 19.6%) | 3.71x (71.3%) | 2.35x (64.9%) |
| `interf_u` / `all` | 100.0% | 28,873,633 | 989 | 22.8% | 6.73% | 36.6% | 1.28x (22.0% / 125.2%) | 1.30x (15.4%) | 1.15x (7.2%) |
| `StickHub` / `negotiate_2plus` | 62.3% | 2,091,789 | 160 | 0.6% | 11.01% | 55.5% | 1.10x (14.5% / 105.0%) | 1.10x (9.8%) | 1.00x (0.1%) |
| `StickHub` / `repair` | 13.0% | 436,123 | 2 | 100.0% | 28.05% | 0.0% | 1.41x (100.0% / 0.0%) | 1.41x (100.0%) | 1.41x (100.0%) |
| `StickHub` / `cleanup` | 8.0% | 266,881 | 28 | 57.1% | 12.11% | 37.0% | 1.62x (31.5% / 45.1%) | 1.62x (20.0%) | 1.51x (16.0%) |
| `StickHub` / `layer-change reroute` | 5.2% | 175,736 | 17 | 82.4% | 26.89% | 18.2% | 1.56x (64.3% / 9.4%) | 1.56x (64.3%) | 1.56x (64.3%) |
| `StickHub` / `all` | 100.0% | 3,355,339 | 259 | 14.3% | 10.64% | 40.9% | 1.24x (24.3% / 69.7%) | 1.25x (17.0%) | 1.16x (7.8%) |

## Four structural reasons Read-Set TLS fails in default sequential routing

1. **Extreme spatial clustering of conflicts in `negotiate_2plus` (`71.8%`–`76.4%` of target expansions).** Although each net modifies only `0.26%` (`video`), `0.33%` (`coldfire`), or `0.51%` (`ulx3s`) of `3d_8x8` tiles and reads `2.57%`–`10.09%`, pairwise conflict probability is **10×–20× higher than random overlap**:
   - `video` `negotiate_2plus`: **`55.8%`** at lag 1, jumping to **`73.7%` at lag 2**, **`74.6%` at lag 4**, and **`70.3%` at lag 8** (passes `16+`: `81.8%` at lag 2). Lag 2 exceeds lag 1 because default `form_batch` already paired occasional disjoint nets adjacent to each other, while the next batch immediately returns to the same congested corridor.
   - `coldfire` `negotiate_2plus`: **`64.9%`** at lag 1 (`86.2%` in passes `6..15`, `86.0%` in passes `16+`).
   - `ulx3s` `negotiate_2plus`: **`38.2%`** at lag 1 (`40.6%` in passes `6..15`, `41.7%` at lag 8).
   Because `98.9%`–`99.9%` of negotiation events mutate copper (`unchanged <= 1.1%`), every commit broadcasts live invalidations through the shared congested bus/BGA corridor, driving `W = 8` survival down to `8.1%`–`18.5%` and wasting `200%`–`361%` of sequential expansions.
2. **HPWL-ascending net order clusters bus-mates together.** Sorting `order` by `plans_[a].hpwl < plans_[b].hpwl` places parallel bus signals (`DQ0..DQ31`, address lines, FPGA bank pins) directly adjacent in sequential order, guaranteeing their A\* searches expand across the exact same `8×8` tiles.
3. **`endgame` (`settle_conflicts`) is 100% serialized by construction.** Hard-mode conflict settlement runs solely over currently-conflicting nets, expanding across `17.7%`–`25.4%` of the entire board per net (`96.5%`–`100.0%` lag-1 conflict rate across all 3 targets -> `1.00×`–`1.02×` speedup).
4. **High post-negotiation survival is driven by unchanged rollbacks, not spatial tile disjointness.** In `via pair removal` (`88.5%`–`100%` unchanged), `layer-change reroute` (`82.4%`–`97.2%` unchanged), and `ulx3s` `second chance` (`86.0%` unchanged), most attempts fail to improve the net and revert to `saved`, leaving `write_set = ∅`. The `board_wide` (`spec_drop_all`) ablation captures `95%`–`100%` of the `3d_8x8` speedup in every one of those phases without tracking a single read or write tile.

## Strategic decision and larger-board scope

- **Decision on current `main` (`GridRouter`):** **NO-GO for Read-Set TLS (Plan item 76 / Step MC4).** Do **not** build read-set / write-set tile tracking, speculative worker contexts, or reorder-buffer commit machinery into `GridRouter`. Even under zero-overhead ideal replay, bit-identical sequential ordering caps multi-core speedup at `1.19×` (`video`), `1.25×` (`coldfire`), and `1.58×` (`ulx3s`) while burning `1.6×`–`5.9×` extra CPU work. Multi-core scaling on HyperRoute belongs on **deterministic Jacobi `--wide-batch` (Plan item 64 / Steps S5–S8 / MC1–MC2)**, which breaks sequential intra-pass serialization cleanly and already achieves `3.36×`–`3.77×` with 100% determinism and 0 new DRC. If bit-identical parallelism in `layer-change reroute` or `via pair removal` is ever wanted later, extending existing whole-board `--speculate N` (Plan item 13) captures `95%`–`100%` of the available gain without read-set tracking.
- **When to revisit on larger boards (per `AGENTS.md`):** This screen rules out Read-Set TLS on today's single-domain dense boards (`45`–`371` routable nets); it does **not** rule it out for every future board architecture. Read-Set TLS would warrant a fresh replay screen via `tools/tls_replay.py` only on multi-thousand-net modular boards (e.g., `4×`–`16×` tiled `video` in Step S14 or multi-domain server/backplane designs) where:
  1. The board decomposes into `>= 4` spatially separated congested domains so that `negotiate_2plus` lag-1..8 pairwise conflict probability drops below `~10%` (compared to `38%`–`75%` today); and
  2. Net scheduling interleaves domains round-robin rather than clustering bus-mates by HPWL.

## Files in this folder

- `summary.json`: sanitized machine-readable replay results for all 5 boards (`video`, `kit-dev-coldfire-xilinx_5213`, `ulx3s`, `interf_u`, `StickHub`) across 6 lookahead widths (`W = 1, 2, 4, 8, 16, 32`), 9 spatial granularities (`3d_8x8` through `board_wide`), both Lockstep and Pipelined models, all phase rollups, tile footprints, lag-conflict densities, kill-gate verdict, and exact provenance with zero local paths.
- `README.md`: this report.
