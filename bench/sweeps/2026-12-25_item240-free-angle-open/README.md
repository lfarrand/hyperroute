# Open connections checked for free-angle paths (item 240, 2026-12-25)

This record measures how many open connections on the 29 benchmark boards have a legal free-angle path in a bounded window.
It changes no router code.
The PC was in use. This record gives functional counts and counted operations only, with zero wall-clock speed claims.

## Provenance and open-connection count

- Base commit: `8df7a18c` (no change to `src/router*.cpp`).
- KiCad version: `10.0.9` (`kicad-cli` and `pcbnew`).
- Default sessions verified against `pc/0037` (8 demos: 2,805 of 2,835 routed, 30 open, 0 new DRC) and `krt-boards/0031` (21 KRT boards: 3,924 of 4,688 routed, 764 open, 0 new DRC).
- All 29 boards match the expansion counts of those two records.
- `multichannel_mixer-unrouted` has 40 off-board pads. Plan item 36 excludes off-board pads, so this board has 0 counted open connections.
- Reconciliation with item 227: item 227 measured 778 open connections before item 384 merged.
  Item 384 (`krt-boards/0031`) updated nine KRT DSN files and added 16 open connections across four boards:
  `glasgow_revC` (`66 -> 72`), `orangecrab_ext_pll` (`187 -> 193`), `rp2350_fpga_eensy_prePlane` (`46 -> 48`), and `ulx3s` (`136 -> 138`).
  All 25 other boards keep the same open count. The current total is `794` open connections across 14 of the 29 boards.

## Result and kill-criterion verdict

Per plan item 227, this study separates `off_grid_45_only` (off the routing grid at multiples of 45 degrees) from `free_angle_only` (a true non-45-degree angle is necessary).

- **Bare board (static pads, holes, keepouts, mask keepouts, outline, and cutouts):**
  - `grid_path`: **502** of 794 (63.2%)
  - `off_grid_45_only`: **7** of 794 (0.9%)
  - `free_angle_only`: **0** of 794 (0.0%)
  - `no_path`: **285** of 794 (35.9%)
  - All 509 found paths pass `verify_routes()` with zero violations.
- **Routed copper (bare board plus all foreign nets' tracks and vias from the default session):**
  - `grid_path`: **64** of 794 (8.1%)
  - `off_grid_45_only`: **17** of 794 (2.1%)
  - `free_angle_only`: **0** of 794 (0.0%)
  - `no_path`: **713** of 794 (89.8%)
  - All 81 found paths pass `verify_routes()` with zero violations.
- **Kill criterion (threshold: 20 connections with `free_angle_only`):**
  - Measured `free_angle_only` count is **0** against the bare board and **0** against routed copper.
  - Even if `off_grid_45_only` is added to `free_angle_only`, the total is **7** (bare board) and **17** (routed copper). Both totals remain below 20.
  - Verdict: **KILL_241_245**. Close plan items **241** and **245** without code and record these counts.

## Counts by board (all 29 boards)

| Board | Open | Bare: grid | Bare: off-grid 45 | Bare: free-angle only | Bare: no path | Routed: grid | Routed: off-grid 45 | Routed: free-angle only | Routed: no path |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `StickHub` | 4 | 4 | 0 | 0 | 0 | 1 | 0 | 0 | 3 |
| `complex_hierarchy` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `ecc83-pp` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `interf_u` | 2 | 2 | 0 | 0 | 0 | 0 | 0 | 0 | 2 |
| `kit-dev-coldfire-xilinx_5213` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `multichannel_mixer-unrouted` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `pic_programmer` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `video` | 24 | 22 | 2 | 0 | 0 | 1 | 0 | 0 | 23 |
| `cap_chain` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `esp_prog` | 1 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 1 |
| `fb_t2q_fresh` | 24 | 24 | 0 | 0 | 0 | 1 | 0 | 0 | 23 |
| `fb_t2q_human` | 21 | 21 | 0 | 0 | 0 | 2 | 0 | 0 | 19 |
| `fb_t2q_pairs` | 24 | 24 | 0 | 0 | 0 | 1 | 0 | 0 | 23 |
| `fb_t2q_pairs2` | 21 | 21 | 0 | 0 | 0 | 0 | 0 | 0 | 21 |
| `flat_hierarchy` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `glasgow_revC` | 72 | 39 | 0 | 0 | 33 | 14 | 0 | 0 | 58 |
| `haasoscope_pro_max_test` | 208 | 97 | 0 | 0 | 111 | 5 | 8 | 0 | 195 |
| `lvds_converter_dualclk` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `orangecrab_ext_pll` | 193 | 103 | 1 | 0 | 89 | 23 | 1 | 0 | 169 |
| `qfn_csi_underpad_diff` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `qfn_diffpair_escape` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `qfn_interior_pads` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 48 | 12 | 3 | 0 | 33 | 4 | 2 | 0 | 42 |
| `sonde_u` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `splitflap_driver` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `tigard` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `ulx3s` | 138 | 133 | 1 | 0 | 4 | 12 | 6 | 0 | 120 |
| `watchy` | 14 | 0 | 0 | 0 | 14 | 0 | 0 | 0 | 14 |
| **All (29 boards)** | **794** | **502** | **7** | **0** | **285** | **64** | **17** | **0** | **713** |

## Counted operations

All work is counted in deterministic operations. No wall-clock time is used for budgets or comparisons.

| Counter | Bare board | Routed copper |
|---|---:|---:|
| `grid_expansions` | 9,107,655 | 13,144,644 |
| `offgrid45_expansions` | 200,006 | 366,636 |
| `free_angle_expansions` | 199,506 | 369,562 |
| `clearance_checks` | 48,846,787 | 118,992,267 |
| `via_checks` | 2,383,441 | 7,322,700 |
| `exact_predicates` (`kr::exact`) | 0 | 241,609,797 |
| `verify_calls` (`verify_routes`) | 509 | 81 |
| `waypoints_built` | 1,827,809 | 3,965,720 |
| `total_operations` | 60,737,904 | 381,805,687 |

## Method and limits

1. For each open connection, `tools/gridless_window_replay.py` extracts the two disconnected pad groups from KiCad's DRC report and the routed PCB. In the routed-copper case, it also extracts same-net routed copper vertices for each group.
2. `kr_verify_fixture BOARD.dsn free-angle` (`include/kr/free_angle_window.hpp`, `src/free_angle_window.cpp`) builds a bounded window around the two groups and runs three deterministic search stages in order:
   - Stage 1 (`grid_path`): bidirectional weighted A* on the board's exact routing grid and phase, with legal pad terminals and stubs.
   - Stage 2 (`off_grid_45_only`): fine 45-degree sub-grid plus Voronoi obstacle-gap midpoints with 45-degree doglegs.
   - Stage 3 (`free_angle_only`): any-angle visibility-graph A* over Voronoi gap midpoints, 12-gon obstacle-clearance rings, pad rim points, and legal via sites, using `kr::exact` integer predicates (item 239) for routed copper clearance and `kr::exact::order_candidates` for tie-breaking.
3. If Stage 3 finds a legal path, the solver tries to replace every non-45-degree segment with a legal 45-degree dogleg. If all segments convert cleanly and pass `verify_routes()`, the connection is classified as `off_grid_45_only`.
4. Every accepted path in all three stages must pass `verify_routes()` with zero violations.
5. Limits:
   - The search operates inside a bounded window (`margin = clamp(0.25 * span, 4 mm, 12 mm)`). A path that must detour outside that window is reported as `no_path_in_window` (50 bare, 67 routed).
   - Under the default DSN rules (200 um track, 200 um clearance on the six KRT boards without project rules), 285 bare-board connections have no legal path at any angle because adjacent fine-pitch pads do not leave enough copper gap. That matches item 227's finding that 452 of 564 designer paths use narrower tracks, smaller vias, or tighter clearances than the default rules.
   - These counts apply to the 29 benchmark boards. Larger boards with rotated packages or staggered BGA arrays could differ; they must be measured directly before reopening free-angle routing.

## Run it again

```bash
cmake --build build --target kr_verify_fixture
python3 tools/gridless_window_replay.py \
  --free-angle-runs RUNS/demos \
  --free-angle-runs RUNS/krt \
  --verifier build/tests/kr_verify_fixture \
  --out-json bench/sweeps/2026-12-25_item240-free-angle-open/results.json
```
