# Step R1: Replay — choose among earlier paths with a conflict graph (2026-12-14)

Evidence for **Step R1** ([docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md), unlocked by **Step M5** [#175](../../profiles/2026-12-14_m5-post-112-profile/README.md)): test the first experiment proposed in [docs/PCB_ROUTING_SPEED_RESEARCH.md](../../../docs/PCB_ROUTING_SPEED_RESEARCH.md) — whether saving the distinct paths each net already found in earlier negotiation passes, freezing the surrounding board, and solving an exact conflict graph over recurring conflicts restores connections and avoids later negotiation searches on `video` (with `StickHub` as quality control).

> [!IMPORTANT]
> **Verdict: NO-GO for building earlier-path conflict-graph selection into `GridRouter`.**
> Across **7 checkpoints on `video`** (passes 5, 10, 15, 20, 25, 30, 38) and **6 checkpoints on `StickHub`** (passes 3, 5, 8, 10, 12, 15), **0 of 21** isolated natural conflict components on `video` and **0 of 13** on `StickHub` resolve conflict-free under frozen surrounding copper (**+0 connections restored** over the pass-`t`-only clean subset, **0 searches and 0 A* expansions strictly avoided**). Every localized hotspot cluster (`k = 6, 10, 16`; `0/35` on `video`, `0/5` on `StickHub`) likewise resolves zero clusters. Even relaxing the problem to freeze *only* settled clean nets across the whole board recovers at most `+2` to `+5` nets (`+4` to `+22` connections out of `899`–`1,201` conflicting connections), leaving `361`–`613` connections open where HyperRoute's existing hard-mode `endgame` + `second chance` reaches `1,424 / 1,458`.
>
> **No wall-clock speed claims.** Every figure here is a deterministic, machine-independent count (A* expansions, searches, connections, conflict nets, pairwise geometry checks, and branch-and-bound solver nodes). No default routing code, baseline, or golden hash was changed.

## Provenance and exact parity

- **Branch base:** `origin/main` at `26086991` (after Step M5 `#175`, Step M2 `#174`, Step S11 `#171`, Step R4 `#166`).
- **Trace capture:** Scratch read-only trace instrumentation built outside the repository with AMD clang `24.0.0git` (`x86_64-pc-windows-msvc`, Ninja Release `-O3 -DNDEBUG -ffp-contract=off`) from `a8a4548a` (identical C++ router source to `26086991`). Default routing behavior is completely untouched.
- **Inputs (KiCad `10.0.8` prepared DSNs matching `pc/0015`):**
  - `video` (DSN SHA-256 `60d3a1a392c8c7ba144a77d5902d97ec6cd68f65d608faef368f57d5d7f288cd`, options `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0`): `371` routable nets, `38` negotiation passes, **`913,937,936`** negotiation expansions (**exact match** to `pc/0015`, Step S11, and Step M5), `1,162,155,631` total expansions (`-7,744` / `-0.00067%` in `endgame`/`second chance` vs `pc/0015` from Step R4 `#166`'s pad-contact interval fix), **`1,424 / 1,458`** routed (`76.92%` of total expansions spent in negotiation passes `2..38`).
  - `StickHub` (DSN SHA-256 `a0d890b62de361388a10ba74c1591268a711cc95b6a3d877795cbab5147553e1`, options `--edge-clearance-um 0.0 --min-clearance-um 150.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0`): `45` routable nets, `15` negotiation passes, **`3,252,462`** total expansions (**exact match** to `pc/0015`), **`224 / 226`** routed (`64.31%` of total expansions in passes `2..15`).
- **Replay tool:** [tools/conflict_graph_replay.py](../../../tools/conflict_graph_replay.py), unit-tested in [tests/python/test_conflict_graph_replay.py](../../../tests/python/test_conflict_graph_replay.py).
- **Exact clearance checker parity:** At every single checkpoint on both boards (`13` checkpoints, `1,130` conflicting net-pass observations), our exact Python segment/via clearance checker (matching `GridRouter::net_exact_conflict` and `segment_exact_conflict_with` including `routed_margin_um = 1 µm`, `hole_clearance_um`, `hole_to_hole_um`, neckdown `w_def_um`, and `kZeroGap`) agreed **100.00%** with HyperRoute's C++ `conflicts()` (`only_hyperroute = 0`, `only_exact_pairwise = 0` at every pass). Every selected compatible set was independently verified uncached (`verified_clean = True` on `74 / 74` cluster runs and `13 / 13` whole-board controls).

## Checkpoint summary: `video`

At each checkpoint pass `t`, every conflicting net already had nearly `t` distinct whole-net candidates in its pool (`mean = 4.98` at pass 5 up to `35.81` at pass 38; `0` nets stuck on a single path). Yet across all 7 checkpoints:

| pass `t` | exact conf nets (`= HR`) | mean cands / net | conflict comps (largest) | natural resolved | Δconns vs pass-`t` clean | strict avoided exp (% tail) | graph geom checks | solver nodes | remaining tail exp |
|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|
| 5 | 205 | 4.98 | 6 (max 195) | 0 / 5 | +0 | 0 (0.00%) | 207 | 35 | 746.55M |
| 10 | 163 | 9.82 | 5 (max 153) | 0 / 4 | +0 | 0 (0.00%) | 462 | 59 | 602.90M |
| 15 | 153 | 14.74 | 4 (max 146) | 0 / 3 | +0 | 0 (0.00%) | 1,901 | 133 | 478.53M |
| 20 | 140 | 19.51 | 4 (max 134) | 0 / 3 | +0 | 0 (0.00%) | 4,131 | 65 | 365.03M |
| 25 | 141 | 23.88 | 4 (max 132) | 0 / 3 | +0 | 0 (0.00%) | 4,925 | 44 | 260.10M |
| 30 | 140 | 28.40 | 3 (max 136) | 0 / 2 | +0 | 0 (0.00%) | 2,083 | 18 | 154.82M |
| 38 | 134 | 35.81 | 2 (max 132) | 0 / 1 | +0 | 0 (0.00%) | 1,522 | 6 | 0 |

### Representative clusters on `video` (isolated natural components and top-1 recurring hotspots)

For each cluster, **pass-`t` clean** is the maximum conflict-free connections achievable using *only* pass-`t` routes against the frozen surrounding board; **R1 frozen** uses *all* distinct paths from passes `1..t` against the same frozen board; **R1 unfrozen** drops the frozen-board constraint to separate boundary collisions (`frozen_blocked`) from insufficient path generation (`path_generation_shortage`).

| pass | cluster | nets (sample) | cands (surv frozen) | pass-`t` clean / poss | R1 frozen | R1 unfrozen (all?) | outcome | V / E | geom checks | solver nodes | orig future exp (searches) |
|---:|---|---|---:|---:|---:|---:|---|---:|---:|---:|---:|
| 5 | `natural_comp_1_n2` | `/buspci.sch/P_REQ#`, `/DQ17` | 10 (6) | 2 / 3 | 2 | 2 (no) | `path_generation_shortage` | 6 / 8 | 103 | 5 | 79,834 (4) |
| 5 | `natural_comp_5_n2` | `Net-(U10-XTAL1_IN)`, `XTAL1_OUT` | 9 (4) | 3 / 6 | 3 | 6 (yes) | `frozen_blocked` | 4 / 4 | 30 | 8 | 1,419,919 (30) |
| 5 | `hotspot_1_GND_k16` | `+5V`, `GND`, `/PTADR-`, `/DQ0` +12 | 80 (0) | 0 / 463 | 0 | 274 (no) | `path_generation_shortage` | 0 / 0 | 108 | 17 | 166.61M (26,808) |
| 10 | `natural_comp_2_n3` | `/TVRAM26`, `/TVRAM25`, `/TVRAM23` | 30 (5) | 18 / 27 | 18 | 27 (yes) | `frozen_blocked` | 5 / 5 | 173 | 9 | 1,855,966 (791) |
| 10 | `natural_comp_4_n2` | `/WRAM-`, `/TVRAM8` | 18 (2) | 9 / 17 | 9 | 17 (yes) | `frozen_blocked` | 2 / 1 | 33 | 3 | 725,479 (174) |
| 10 | `hotspot_1_+5V_k16` | `+5V`, `GND`, `/IRQ_SRL`, `/PTADR-` +12 | 160 (7) | 5 / 448 | 5 | 280 (no) | `path_generation_shortage` | 7 / 0 | 599 | 27 | 125.60M (22,021) |
| 15 | `natural_comp_1_n3` | `Net-(U1-SCL)`, `/X_IRQ`, `/buspci.sch/EA12` | 45 (24) | 3 / 5 | 3 | 5 (yes) | `frozen_blocked` | 24 / 95 | 556 | 101 | 411,772 (54) |
| 15 | `natural_comp_2_n2` | `/TVG2`, `/TVG1` | 30 (6) | 3 / 6 | 3 | 3 (no) | `path_generation_shortage` | 6 / 8 | 1,073 | 10 | 5,924,206 (184) |
| 15 | `hotspot_1_+5V_k16` | `+5V`, `/PTADR-`, `/DQ0`, `/DQ1` +12 | 240 (1) | 2 / 219 | 2 | 175 (no) | `path_generation_shortage` | 1 / 0 | 547 | 17 | 91.83M (8,593) |
| 20 | `natural_comp_2_n2` | `/TVB5`, `/TVB1` | 40 (5) | 3 / 6 | 3 | 6 (yes) | `frozen_blocked` | 5 / 6 | 897 | 9 | 3,751,651 (45) |
| 20 | `natural_comp_3_n2` | `/TVG2`, `/TVG1` | 40 (21) | 3 / 6 | 3 | 3 (no) | `path_generation_shortage` | 21 / 108 | 2,689 | 32 | 4,400,696 (144) |
| 20 | `hotspot_1_+5V_k16` | `+5V`, `GND`, `/PTATN-`, `/DQ0` +12 | 320 (0) | 0 / 452 | 0 | 279 (no) | `path_generation_shortage` | 0 / 0 | 774 | 17 | 90.92M (14,277) |
| 25 | `natural_comp_1_n4` | `/TVB6`, `/TVB3`, `/TVB2`, `/TVB0` | 97 (15) | 9 / 12 | 9 | 12 (yes) | `frozen_blocked` | 15 / 56 | 1,392 | 17 | 7,568,321 (210) |
| 25 | `natural_comp_2_n3` | `/TVG3`, `/TVG2`, `/TVG1` | 60 (22) | 6 / 9 | 6 | 6 (no) | `path_generation_shortage` | 22 / 73 | 3,422 | 24 | 4,322,563 (152) |
| 30 | `natural_comp_1_n2` | `/DQ22`, `/RDFIFO-` | 60 (7) | 2 / 4 | 2 | 4 (yes) | `frozen_blocked` | 7 / 10 | 1,243 | 11 | 310,016 (64) |
| 30 | `hotspot_1_/DQ7_k16` | `+5V`, `/PTADR-`, `/DQ0`, `/DQ1` +12 | 480 (6) | 8 / 216 | 8 | 178 (no) | `path_generation_shortage` | 6 / 7 | 2,768 | 17 | 31.40M (2,951) |
| 38 | `natural_comp_1_n2` | `/buspci.sch/EA6`, `/buspci.sch/EA9` | 54 (3) | 1 / 2 | 1 | 2 (yes) | `frozen_blocked` | 3 / 2 | 1,522 | 6 | 0 (0) |

**Graph build/solve work was cheap** (`11`–`3,422` exact primitive geometry checks and `3`–`101` branch-and-bound nodes per isolated cluster — negligible compared to millions of A* expansions at `~400 ns/exp` in Step M5). The technique does **not** fail because the graph is expensive to build or solve; it fails because **no compatible earlier-path combination exists**.

## Quality control: `StickHub`

`StickHub` (`45` routable nets, `15` passes, `3.25M` total exp, `224/226` routed) reproduces the exact same result: **0 / 13** natural components and **0 / 5** hotspot clusters resolve conflict-free (`+0` connections restored, `0` searches/expansions avoided).

| pass `t` | exact conf nets (`= HR`) | comps (largest) | natural resolved | outcome split (natural) | clean-frozen compat edges | mono-ext Δnets / Δconns | total clean conns / 226 |
|---:|---:|---|---:|---|---:|---:|---:|
| 3 | 23 | 1 (max 23) | 0 / 1 | 1 path shortage | 3 / 24 (12.5%) | +0 / +0 | 152 / 226 |
| 5 | 13 | 3 (max 9) | 0 / 3 | 2 path shortage, 1 frozen blocked | 5 / 10 (50.0%) | +0 / +0 | 176 / 226 |
| 8 | 6 | 3 (max 2) | 0 / 3 | 2 path shortage, 1 frozen blocked | 1 / 3 (33.3%) | +0 / +0 | 183 / 226 |
| 10 | 4 | 2 (max 2) | 0 / 2 | 1 path shortage, 1 frozen blocked | 0 / 2 (0.0%) | +0 / +0 | 217 / 226 |
| 12 | 4 | 2 (max 2) | 0 / 2 | 1 path shortage, 1 frozen blocked | 0 / 2 (0.0%) | +0 / +0 | 217 / 226 |
| 15 | 4 | 2 (max 2) | 0 / 2 | 1 path shortage, 1 frozen blocked | 0 / 2 (0.0%) | +0 / +0 | 217 / 226 |

On `StickHub` passes 10–15, the two remaining conflicts are `(+3.3V, +1V8)` (a pure `path_generation_shortage`: zero compatible pairs exist across all 15 passes even with the entire rest of the board removed) and `(/U3D-, /U3D+)` (a `frozen_blocked` pair: the only earlier routes of `/U3D-` compatible with `/U3D+` came from passes `1..4` and crossed copper where `GND`, `+5V`, and `+3.3V` later converged).

## Three structural reasons earlier-path conflict-graph selection fails

Whole-board relaxation controls (`board_controls` in `summary.json`) isolate why the failure is structural rather than an artifact of cluster size or frozen-boundary selection:

| `video` pass `t` | conf nets | largest comp | signal-only largest comp (`pads < 15`) | cands surviving clean-frozen | active edges compat vs clean-frozen | active edges compat unfrozen | pass-`t` greedy clean | mono-ext Δnets / Δconns | total clean / 1,458 |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 5 | 205 | 195 | 171 | 821 / 1,021 (80.4%) | 368 / 569 (64.7%) | 469 / 569 (82.4%) | 74n / 588c | +0n / +0c | 845 / 1,458 |
| 10 | 163 | 153 | 141 | 1,083 / 1,601 (67.7%) | 204 / 343 (59.5%) | 317 / 343 (92.4%) | 78n / 612c | +2n / +11c | 1,040 / 1,458 |
| 15 | 153 | 146 | 135 | 1,514 / 2,255 (67.1%) | 174 / 297 (58.6%) | 279 / 297 (93.9%) | 71n / 576c | +2n / +4c | 1,053 / 1,458 |
| 20 | 140 | 134 | 124 | 1,614 / 2,731 (59.1%) | 132 / 258 (51.2%) | 242 / 258 (93.8%) | 66n / 539c | +4n / +22c | 1,077 / 1,458 |
| 25 | 141 | 132 | 121 | 1,986 / 3,367 (59.0%) | 131 / 242 (54.1%) | 230 / 242 (95.0%) | 77n / 581c | +2n / +4c | 1,097 / 1,458 |
| 30 | 140 | 136 | 127 | 2,502 / 3,976 (62.9%) | 130 / 235 (55.3%) | 223 / 235 (94.9%) | 70n / 581c | +2n / +5c | 1,075 / 1,458 |
| 38 | 134 | 132 | 124 | 2,506 / 4,798 (52.2%) | 206 / 284 (72.5%) | 275 / 284 (96.8%) | 63n / 483c | +5n / +19c | 1,061 / 1,458 |

1. **Conflicts do not decompose into small local clusters.** On `video`, **93.6%–98.5%** of all conflicting nets (`132`–`195` nets) sit in a single connected component across passes `5..38`. Removing all high-fanout power nets (`pads >= 15`, including `GND`, `+5V`, `+3.3V`) still leaves a single signal-net conflict web of **`121`–`171` nets** (`88%`–`93%` of conflicting signal nets). Any local cluster (`k = 6, 10, 16`) carved around a recurring hotspot cuts active conflict edges to frozen nets, leaving `0`–`7` surviving candidates across `30`–`608` candidates (`0/35` resolved).
2. **Frozen-board drift invalidates earlier passes (`16/21` isolated `video` components, `5/13` on `StickHub`).** Between pass `p < t` and pass `t`, surrounding nets converge onto space that earlier pass-`p` paths crossed. By pass `20..38`, **`37%`–`48%`** of all earlier candidates collide with *already-settled clean nets* alone. Across active conflict edges `(u, v)`, **`27.5%`–`48.8%`** of pairs have zero mutually compatible earlier paths surviving the settled clean board — even before considering 3-way or global interactions.
3. **Negotiation does not generate the missing compatible paths (`5/21` isolated `video` components, `8/13` on `StickHub`, `33/35` `video` hotspots).** As [docs/PCB_ROUTING_SPEED_RESEARCH.md](../../../docs/PCB_ROUTING_SPEED_RESEARCH.md) predicted (*"If even an exhaustive choice among the recorded candidates cannot restore the connections, the missing ingredient is path generation"*), PathFinder-style whole-net re-routing under rising `pres`/`hist` produces correlated perturbations around the same bottlenecks rather than a basis of mutually disjoint alternatives. Even in the whole-board clean-frozen monotonic extension, earlier paths add at most `+2` to `+5` nets (`+4` to `+22` connections), leaving `361`–`613` connections open — far behind HyperRoute's existing hard-mode `endgame` (`59.7M` exp) and `second chance` (`110.4M` exp), which generate new obstacle-respecting paths and reach `1,424 / 1,458`.

## Go / No-Go verdict and larger-board scope

- **Decision on current `main` (`GridRouter`):** **NO-GO.** Do **not** build an earlier-path conflict-graph selector into `GridRouter`'s negotiation loop. The negotiation-tail cost on `video` is already far better addressed by **Step S1** (cutting `41%–44%` of per-expansion cost from `#112` exact checks, zero routing change), **Step S11 -> S12** (marginal-yield stop rule cutting `28%–44%` of `video` expansions with zero lost connections at `M = 40M`), and **Steps S5–S8** (`--wide-batch` CPU parallelism).
- **When to revisit on larger boards (per `AGENTS.md`):** This screen does **not** rule out conflict-graph selection for every future board size or architecture — it rules out selecting among *whole-net routes already generated by HyperRoute's current PathFinder negotiation*. Conflict-graph selection would only warrant a fresh prototype if two prerequisites hold simultaneously on larger multi-thousand-net boards (such as `2×`–`16×` tiled `video` in Step S14 or modular multi-block designs in Step E4):
  1. **Spatial separability:** The active conflict graph decomposes into independent sub-blocks (`<= 16` nets per component, not one board-spanning web), which can be measured directly by running `tools/conflict_graph_replay.py` on saved traces of those boards; and
  2. **Explicit diverse path generation / connection-level splicing:** Candidates are generated explicitly to be spatially disjoint (e.g., k-shortest disjoint corridors or per-connection trunk/branch splices with explicit multi-pin connectivity verification) against a stable frozen background, rather than harvested passively from whole-net negotiation passes whose surrounding copper drifted.

## Files in this folder

- `summary.json`: sanitized machine-readable results for all `7` checkpoints on `video` (`56` clusters + `7` whole-board controls) and all `6` checkpoints on `StickHub` (`18` clusters + `6` whole-board controls), with exact provenance and zero local paths.
- `README.md`: this report.
