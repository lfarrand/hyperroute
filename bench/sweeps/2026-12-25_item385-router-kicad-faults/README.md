# Item 385. Four faults between the router and the KiCad check

Date: 25 December 2026
Base commit: `6bd19235`
KiCad: `10.0.9` (`kicad-cli` and `pcbnew` `10.0.9-10.0.9~ubuntu24.04.1`)
Compiler: GCC `13.3.0` (`-O3 -std=c++20 -ffp-contract=off -DKR_WERROR=ON`)
Host: AMD Ryzen 9 9950X3D2, Ubuntu 24.04 WSL, PC in use (functional checks only; no speed claims)

## 1. Copper contact rule in KiCad 10.0.9

We tested 31 small boards with both `kicad-cli pcb drc` and `pcbnew.BuildConnectivity()`.
Each board places two pads on net `SIG` and tests one contact geometry on `F.Cu` (tracks of width 0.40 mm, radius 0.20 mm; vias of diameter 0.60 mm, radius 0.30 mm; rectangular and circular pads of size 1.00 mm).

| Case | Pair geometry | Edge gap | KiCad 10.0.9 result | HyperRoute after fix |
| --- | --- | ---: | --- | --- |
| Endpoint inside other track | Collinear tracks, end 0.05 mm inside copper | −50 µm | Connected (0 open) | Connected |
| Endpoint inside other track | Collinear tracks, 1 nm overlap | −1 nm | Connected (0 open) | Connected |
| Overlap without an endpoint | Two tracks cross at 90 degrees (X crossing) | −400 µm | Connected (0 open) | Connected |
| Overlap without an endpoint | Parallel tracks, 1 nm overlap | −1 nm | Connected (0 open) | Connected |
| Edges touch only (collinear) | Collinear track ends, centre distance 0.40 mm | 0 nm | Open (1 open) | Open |
| Edges touch only (parallel) | Parallel tracks, centre distance 0.40 mm | 0 nm | Open (1 open) | Open |
| Edges touch only (T-junction) | Track end at outer edge of perpendicular track | 0 nm | Open (1 open) | Open |
| Track to rectangular pad | Edge touch vs 1 nm overlap | 0 nm / −1 nm | Open / Connected | Open / Connected |
| Track to circular pad | Edge touch vs 1 nm overlap | 0 nm / −1 nm | Open / Connected | Open / Connected |
| Track to via | Edge touch vs 1 nm overlap | 0 nm / −1 nm | Open / Connected | Open / Connected |
| Via to via / via to pad | Edge touch vs 1 nm overlap | 0 nm / −1 nm | Open / Connected | Open / Connected |
| Circle pad to circle pad | Edge touch vs 1 nm overlap | 0 nm / −1 nm | Open / Connected | Open / Connected |
| Track to zone fill | Edge touch vs 1 nm overlap | 0 nm / −1 nm | Open / Connected | Open / Connected |
| Rectangular pad to rectangular pad | Edge touch or corner touch | 0 nm | Connected (0 open) | Connected |

Rule:
- Any pair that includes a round copper shape (track capsule, via circle, or circular pad with positive radius) connects only when the two shapes overlap past their edges (`dist < rA + rB`). Zero-gap edge contact is open in KiCad 10.0.9.
- Two polygon shapes (such as two rectangular pads) connect when their edges touch or overlap (`dist <= 0`).

Implementation:
- `kr::shapes_connect(const Shape&, const Shape&)` in `src/geometry.cpp` implements this exact rule with `kZeroGap = 1e-6 µm` (1 pm, 1000x smaller than KiCad's 1 nm coordinate grid).
- Every connection check in `src/existing.cpp`, `src/router.cpp`, `src/router_incremental.cpp`, `src/router_escape.cpp`, `src/router_search.cpp`, `src/smooth.cpp`, `src/route_tidy.cpp`, `src/pour_cost.cpp`, and `tests/route_checks.hpp` uses this rule.
- `GridRouter::add_existing_terms()` in `src/router_incremental.cpp` now adds only grid cells strictly inside an existing track or via (`dist < r - kZeroGap`), so two edge-touching existing tracks cannot share a terminal cell and skip routing.
- `GridRouter::reconcile_copper_connectivity()` in `src/router.cpp` checks the final routed copper before tallying `connections_routed`, so any connection that KiCad does not accept is reported open.

## 2. Net class sizes below board minimums

When a KiCad project sets a net class value below one of the four board minimums (`min_track_width`, `min_clearance`, `min_via_diameter`, `min_through_hole_diameter`), `find_net_class_below_minimum()` in `src/rule_coverage.cpp` and `warn_net_class_below_minimums()` in `src/cli.cpp` emit one warning per conflict on both `--pcb-in` and the DSN path (when a companion `.kicad_pro` exists).

Each message names:
- the net class;
- the net class value and the project board minimum (with the board rule key);
- the value that the router uses (`router uses X mm`).

A `1e-3 µm` (1 nm) tolerance avoids false warnings from binary floating-point rounding in JSON project files (for example `0.19999999999999998` vs `0.2`).
The router does not change the value in use. Changing the value in use can move routes and waits for a decision from Lee.

## 3. Custom `.kicad_dru` rules on the DSN path

On the DSN path without `--pcb-in`, `src/cli.cpp` reads any companion `.kicad_dru` file and calls `analyze_dsn_custom_rules()` in `src/rule_coverage.cpp`.
That function reuses Item 374's `parse_dru_rules()` and `extract_dru_condition_net_selectors()` directly (no second DRU reader).
For each rule that did not reach the router, the CLI writes a warning to standard error and adds the same line to `notes` in the JSON report, naming the rule, the constraint type, and why it did not reach the router.

### Rule types that the DSN path can and cannot carry

| KiCad `.kicad_dru` rule form | DSN path can carry? | How carried on DSN path | Notes |
| --- | --- | --- | --- |
| Unconditional `clearance (min)` | Yes | DSN class/default clearance or `--min-clearance-um` | All-layer board-wide floor only |
| Unconditional `track_width (min)` | Yes | DSN class/default track width | All-layer board-wide floor only |
| Unconditional `edge_clearance (min)` | Yes | `--edge-clearance-um` | Board-wide floor only |
| Unconditional `hole_clearance (min)` | Yes | `--hole-clearance-um` | Board-wide floor only |
| Unconditional `hole_to_hole (min)` | Yes | `--hole-to-hole-um` | Board-wide floor only |
| Single `A.Net` or `A.NetClass` `clearance (min)` / `track_width (min)` (all layers) | Yes | DSN net/class rule or `--min-class-*` / `--min-net-*` | Only simple unconditional single-selector rules |
| Object-type conditions (`A.Type == 'Track' && B.Type == 'Pad'`, etc.) | No | — | Requires `--pcb-in` |
| Pairwise net or class conditions (`A.inDiffPair`, `A.NetClass == ... && B.NetClass == ...`) | No | — | Requires `--pcb-in` (or explicit `--keep-away` on CLI) |
| Layer-filtered rules (`(layer ...)`) | No | — | Requires `--pcb-in` |
| `max` bounds (`track_width (max)`, `clearance (max)`, etc.) | No | — | Requires `--pcb-in` |
| `via_diameter`, `hole_size`, `annular_width`, `silk_clearance`, `courtyard_clearance` | No | — | Requires `--pcb-in` |
| `disallow`, `length`, `skew`, `diff_pair_gap`, `diff_pair_uncoupled`, `creepage`, `assertion`, `zone_connection`, `fromTo()` | No | — | Requires `--pcb-in` |

### Proposed next step

Do not extend the Specctra DSN format to encode KiCad custom rules.
Instead, pass `--pcb-in` automatically whenever a companion `.kicad_pcb` exists alongside the DSN in `tools/kicad_roundtrip.py` and the KiCad plugin, so Item 374's `DruRuleEngine` compiles and enforces the `.kicad_dru` rules directly while keeping the DSN path warning for standalone DSN-only calls.

## 4. `Invalid plane window` on `Miceuz__i2c-moisture-sensor__i2c-moist-sensor`

### Cause

In `unrouted.kicad_pcb` of `Miceuz__i2c-moisture-sensor__i2c-moist-sensor`, zone 3 (`GND` on `In2.Cu`) contains a degenerate 2-vertex cutout hole from `(97.0, 56.8)` mm to `(97.0, 95.3)` mm.
KiCad 10.0.9 `pcbnew.ExportSpecctraDSN` writes this cutout as:

```lisp
(window (polygon In2.Cu 0  97000 -56800  97000 -95300  97000 -56800))
```

Live check in KiCad 10.0.9 (`ZONE_FILLER::Fill`):
- KiCad accepts the zone without error.
- KiCad fills completely across the 2-vertex zero-area cutout (`holes=[0]`, `contains(97.0, 75.0) == True`, filled area `2006.04 mm^2`).

Previously, `src/dsn_reader.cpp` dropped the repeated closing vertex, left 2 vertices, returned an empty polygon from `plane_polygon()`, and stopped routing with `input.geometry: GND: Invalid plane window`.

### Fix

`read_planes()` in `src/dsn_reader.cpp`:
- Reads the outer plane polygon before validating windows, so window order inside `(plane ...)` does not fail.
- Reads valid `(window (polygon ...))` and `(window (rect ...))` shapes on the plane's layer.
- Ignores only a zero-area degenerate window (`< 3` unique points, zero polygon area, or zero-width/zero-height rect) on the plane's own layer, and emits a warning with the net, layer, point count, coordinates in mm, and DSN line number. Because a zero-area cutout removes no copper in KiCad, ignoring only that window keeps the plane safe.
- Keeps the `InputFact::Geometry` stop (with net, layer, shape kind, position in mm, and line number) for any damaged window whose removal could make the plane unsafe: wrong layer, empty polygon, empty window, or unsupported non-polygon shape (for example `circle`).

### Live KiCad 10.0.9 result on `Miceuz__i2c-moisture-sensor__i2c-moist-sensor`

Exported from `unrouted.kicad_pcb` with KiCad 10.0.9 `pcbnew.ExportSpecctraDSN`, routed with `hyperroute --threads 4`, imported back with `apply_session(..., refill=True)`, and checked with `kicad-cli pcb drc --format json --severity-all`:
- Warning emitted: `plane 'GND' on In2.Cu: ignored zero-area plane window (2 points) at (97, -56.8) mm..(97, -95.3) mm (line 63)`
- Routed: `48/48` connections (`16/16` nets complete, `1,140,576` expansions, 6 iterations)
- KiCad 10.0.9 DRC on unrouted board: `0` errors, `48` unconnected items
- KiCad 10.0.9 DRC on routed board: `0` errors, `0` unconnected items

## 5. Default routes of the 29 benchmark boards

All 29 benchmark boards (8 KiCad demos and 21 `bench/corpus/krt` boards) were prepared with KiCad 10.0.9 `pcbnew` (`tools/kicad_roundtrip.py prepare`), routed with `--threads 4` and each board's `project_rules()` options, and compared byte for byte against the `origin/main` baseline (`bench/sweeps/2026-12-25_item390-rule-areas/results.json`).

- **Result:** `29/29` default sessions are byte-identical (`diffs=[]`), with exact routed counts, via counts, expansion counts, and zero new KiCad 10.0.9 DRC violations.
- `tools/determinism.py` (`--threads 4` vs `1`) passed on `ecc83-pp` and `pic_programmer`.
- `tools/incremental_check.py --part Q1 --dy 3` passed on `pic_programmer` (`unrouted 0`, `new DRC 0`).
- Live KiCad 10.0.9 suite `tests/python/test_item385_kicad.py` passed (`KR_REQUIRE_LIVE=1`).
- Catch2 tests (`[item385]`, `[golden]`, `[item220]`, `[router]`, `[dru_router]`, `[incremental]`, `[dsn]`, `[rule_coverage]`, `[smooth]`, `[route_tidy]`, `[live_view]`) all passed.
- Changed-line coverage under GCC 13 `KR_COVERAGE=ON`: `531/553` executable lines (`96.02%`).
