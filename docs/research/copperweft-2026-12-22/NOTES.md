# Copperweft source checks, 22 December 2026

We found one gap in our fabrication check and two hypotheses to test.
[Phase AO](../../PLAN.md#phase-ao-2026-12-22-copperweft-source-review-items-318-to-320) adds items 318 to 320.
We compared the source with HyperRoute `d7d5d4cd`, items 1 to 317 and decisions 1 to 49.

## Sources and scope

Parallel CLI ran [this prompt](PROMPT.txt) on `ultra` as `trun_a9856c0370424028814bb90464d1f4e4`.
[REPORT.md](REPORT.md) is the reply as received. The prompt names neither this project nor its author.
We also used Parallel CLI `extract` on the issue and pull request lists and on pull requests 74 and 78.
We checked the lists against the [GitHub API](https://api.github.com/repos/tdaira/copperweft/issues?state=all&per_page=100).

We read [Copperweft v0.6.0](https://github.com/tdaira/copperweft/tree/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806) at
`3b146f32cbdb6fd0ed75cc75e2826c0b3a197806`. All file references below use that commit.

For brevity, `app/` means `crates/copperweft-app/src/`. The other crate names follow the same rule.
We read the source as text. We did not build Copperweft, run its tests, call its assistants or manufacture a board.
The examples and performance claims below come from that project. They give no measure of HyperRoute.

[LICENSING.md](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/LICENSING.md) and the manifests for
[the application](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/Cargo.toml) and
[the router](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/Cargo.toml) distinguish two layers.
The application uses GPL-3.0-or-later. The other 18 crates under `crates/` offer MIT or Apache-2.0.
A repository badge alone misses this distinction. We copied no code, board, library or asset.
The plan calls for independent implementations only.

## Board routing

1. [`route_specs` and `groups`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/propose.rs#L308-L473)
   select unfinished nets. Fewer permitted layers come first, then role priority, optional bus key and name.
   Nets with the same permitted layers and pitch share a grid. The pitch is width plus clearance.
   The application also prepares pad exits, narrow tracks and vias to planes.

2. [`route_with_progress`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/lib.rs#L321-L572)
   reserves the pad copper for all nets before it reserves clearance areas. Even a failed net keeps its pads.
   Each tree starts at the first prepared terminal. The search runs from the tree to the remaining terminals.
   The tree gains the path and the access nodes of the terminal it reaches.

   The search window has a margin of 24 cells times the iteration number. Failure triggers a full-grid retry.

3. [`Search::find`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/search.rs#L384-L676)
   uses weighted A* with eight planar steps. Each cell has nine states, one per arrival direction plus a start or via state.
   The heap orders by total estimate and then by state index. The planar heuristic uses the target box and an octile distance.

   Its default factor is 1.6. A layer gap adds one via cost. This gives no guarantee of a minimum-cost route.

4. [`RouteCost`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/search.rs#L91-L185)
   charges 1,000 for a straight step, 1,414 for a diagonal, 800 against the layer preference and 300 per 45° turn.
   The library default for a via is 20,000. The application uses 1,000 times the whole number of pitches in 1.5 mm.

   A track step costs the base plus history, times one plus the penalty times current occupancy.

   A diagonal also checks both side cells. It uses their maximum occupancy with the destination and sums the three histories.
   A via uses a yes-or-no conflict flag, destination history and the land history divided by the footprint cell count.

5. Ordinary negotiation starts with a penalty of 2. It increases by 2 per iteration.
   Only the explicit negotiation mode starts at zero in [`route_group`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/propose.rs#L738-L803).

   Each contested cell gains 1,000 history units per round. Net order rotates. Later rounds skip uncontested solutions and prior failures.
   The best snapshot minimizes contested cells first, then absent solutions. The router removes the worst conflicts until none remain.

   Full mode can put failed nets first up to four times. Reproducible order does not prove independence from net order.

6. The library default allows 30 iterations. The application uses 2,000 for full mode, eight for fast mode or the explicit negotiation limit.

   The search stops after four million expansions. Both a limit and an empty queue can return `None`.
   [`solve`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/lib.rs#L674-L748) can therefore report `Unreachable` without a proof.

   Generation stamps reuse search storage. The router updates via occupancy totals when copper changes and caches via room within a search.

7. [`accept_proposal`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/main.rs#L1295-L1320)
   applies the accepted changes, refills zones and invalidates the old checks.
   [`route_passes`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/layout.rs#L2042-L2118)
   can accept proposals automatically and check again.

   [Local repair](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/local_route.rs) limits removal to whole nets in a window.
   It checks defects and opens by net. It ranks candidates by opens, warnings, vias and length.
   [Cleanup](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/tidy.rs) removes redundant copper, joins chains and tries shorter paths with fewer bends.

The [edit tool](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-edit/src/follow.rs#L1-L60) can slide a segment or repair ends after a part move.
It can move locked copper with a part. It does not check clearance or push obstacles aside.
We found no general free-angle board search. Arbitrary outline geometry and schematic detours do not establish that capability.

## Geometry and checks

[`Nm`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-units/src/length.rs) stores signed 64-bit nanometers.
[Segment tests](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-geom/src/segment.rs) use wide integer comparisons.
Distance for display and intersection coordinates can lose precision.
[`drc/item.rs`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-drc/src/item.rs) uses an R-tree and polygon tests.
A precise predicate on a polygon does not remove error in a curve approximation.

The [grid](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/grid.rs#L183-L204) permits a smaller area than the whole cell.
The [application](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/propose.rs#L27-L50) sets a 1 µm touch margin and defines a 3 µm row allowance.
Do not transfer these values to HyperRoute.

[Zone fill](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-zone/src/lib.rs#L176-L254)
clips the outline, removes obstacles and narrow copper, then forms thermal reliefs and checks islands.
[DRC](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-drc/src/lib.rs) covers clearance, edges, holes, annular rings, dimensions, keepouts and connectivity.
Manual copper can join islands but the open check requires only items with automatic connectivity.
Edge contact can count as a connection.

[ERC](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-circuit/src/erc.rs#L43-L105) checks driver and power conflicts,
wired no-connect pins, single-pin nets, undriven inputs, absent power sources and unknown pins.
The user can change severity. Neither check proves circuit function.

## One netlist, edits and interchange

[`Board`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-model/src/board.rs#L31-L64) owns the netlist.
[`schematic.json`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-project/src/lib.rs) holds symbol positions.
The [schematic router](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-circuit/src/schematic.rs) derives wires and labels.
[`disconnect_pin`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/sheet_edit.rs#L389-L410)
removes eligible machine copper from the affected net and changes the pin assignment in one edit.

[`apply`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-edit/src/lib.rs#L432-L475) checks protection and supplies Undo.
Physical copper can still disagree with the logical connections. The DRC checks that separately.

A `.cwft` directory separates JSON for the netlist, placement, rules, library, tracks, vias and zones.
The project checks file digests. [Save recovery](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-project/src/transaction.rs)
uses a lock, a stage and rollback. An interruption during installation can still require manual recovery.

The [board reader](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-io-kicad/src/board.rs#L586-L617) requires KiCad 9 format `20241229`.
The [linked sheet](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-io-kicad/src/schematic.rs#L106) must be flat.
The PCB supplies the connections. The sheet supplies symbols and positions. This can hide a prior schematic mismatch.

The [import guide](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/README.md#importing-a-kicad-board) describes a separate check, a loss report and explicit consent for omissions.
Curves can become segments. Only some project rules transfer. Footprint and symbol writers do not establish board round-trip support.
We found no KiCad 10 board exchange path suitable for the 29-board comparison.

## Files for manufacture

[Production export](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/board_tools.rs#L665-L711) refills zones and checks the board before it writes files.
The preview mode has a different stop list. The [package](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-fab/src/export.rs) includes Gerber artwork,
an Excellon drill set, a job file and assembly data. Drills can have separate spans.
[`publish.rs`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-fab/src/publish.rs) checks the previous file set before replacement.

The [fabrication test](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/tests/fab_check.rs#L51-L156)
reads the copper and drill text from the in-memory package. It builds copper islands and joins them at plated holes over their spans.
It compares the result with pin locations and nets. It uses the project's own readers and the original footprints and transforms.

A declared tie can alias two net names across the board. A second bridge elsewhere can then escape this comparison.
This test does not run on every export. It supplies neither an independent CAM check nor evidence of manufacture.

## Placement, user interface and examples

The [placer](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-place/src/lib.rs#L151-L245)
uses attraction, overlap removal and simulated annealing with a fixed seed. Locked parts stay outside the move set.
The score across starts gives priority to movable overlap, then parts outside the board, then half-perimeter wire length.

The [window](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/README.md#the-window) has schematic, layout and 3D views, checks and a proposal list.
[`ai.rs`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/ai.rs) starts an external assistant.

The [AI guide](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/README.md#the-ai-bar) describes Claude Code, Astra and a custom command.
The assistant can use commands for the library, circuit and board. Project data can reach the provider.
Revert can discard later hand edits. We did not check a live provider.

The [test of 100 nets](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/tests/benchmark.rs#L201-L236)
uses a synthetic four-layer board. It asserts more than 95% completion and also requires `is_complete()`, which excludes any failed net.
The [examples](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/README.md#examples) include a four-layer radio board, a current logger and a memory bus.
Their long route tests in `app/tests/example_board.rs`, `loop_logger.rs` and `pattern_player.rs` carry `#[ignore]`.
The [bus test](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/tests/pattern_player.rs#L387-L446) expects completion on six layers and opens on four.

[CI](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/.github/workflows/ci.yml) includes Linux, periodic macOS, release checks and license checks.
We found no dedicated fuzz target. We did not reproduce run times, example results or cross-platform determinism.

## Direction and limits

On 22 December, the [issues list](https://github.com/tdaira/copperweft/issues) showed no open issues.
The [pull requests](https://github.com/tdaira/copperweft/pulls) included three open proposals.
Numbers 69 and 71 concerned Linux fonts and Nix. Number 80 concerned confirmations, AI feedback and a 3D via display error.
These changes were outside the source snapshot.

[PR 74](https://github.com/tdaira/copperweft/pull/74) added the KiCad import review.
[PR 78](https://github.com/tdaira/copperweft/pull/78) sped up schematic detours. Its import time says nothing about PCB route speed.

The [design notes](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/DESIGN.md#known-limits) exclude global routing, dense BGA fan-out, differential pairs and length matching.
The general router creates through vias. Import retains partial spans. The separate HDI command can create them.

One limit is stale. The notes say the antenna has no resonance calculation.
The [field solver](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/fdtd/solver.rs) and [antenna trials](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/antenna_design.rs#L553)
now support a frequency sweep and length trials. Grid resolution can change connectivity. We found no hardware validation in those tests.

## What the Parallel report got right and wrong

The checks above confirm the main mechanism in each section. These details affect how to use the report.

| Report | Check against source or primary record |
|---|---|
| Section 1, grid and costs | Confirmed the numbers, the heap tie rule, the tree, order rotation and the final removal of conflicts. Whole-cell blocking applies by default in the library. It overstates the protection in the application. The pitch adjustment uses integer division. The final tie uses occupied cell count, which includes diagonal and via areas. |
| Section 2, channels | Confirmed in [`channels.rs`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/channels.rs#L528-L769). This path requires an unrouted rectangular board, parts on top, at least four layers and no keepouts. It uses a 25 µm grid, costs 10 and 14, a bend cost of 30 and **up to** 12 passes. It keeps a parent on equal tree cost. Opens, DRC errors or preview blockers cause an error. |
| Section 2, HDI | Confirmed in [`channels/hdi.rs`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/channels/hdi.rs#L522-L550). This separate 50 µm search checks both trace ends, via spans and drill masks. Its via costs are 85, 110 and 145 before congestion. It requires four or six layers, top placement, one outline, filled and capped vias, no zones and no keepouts. It can add blind vias. The through-via limit in `DESIGN.md` is too broad. |
| Section 2, acceptance | [`cli.rs`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/cli.rs#L761-L781) allows 1 to 64 HDI passes. HDI can return a partial result. Repair adds a clean-result check. The channel acceptance test does not cover every router. |
| Section 2, placement and drawing | Confirmed the optional 32 starts in [`multi_place`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/autoplace.rs#L417-L448), the fixed generator and integer acceptance rule in `place/sa.rs`. The schematic detour costs two stub lengths per bend and one per crossing. A label can replace a wire. |
| Section 3 | Confirmed integer predicates, truncated segment lengths, rounded zone geometry and the 10 µm keepout allowance. [Island removal](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-zone/src/lib.rs#L343-L366) keeps all polygons when it has no anchors. The ratsnest joins required islands. Manual exclusions affect its count. |
| Section 4 | Confirmed the edit limits, command interface and split license. [Import preflight](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/kicad_board/preflight.rs#L661-L724) reports losses, compares the new project on reload and sets `kicad_drc_compared` to false. [`apply_circuit`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/circuit.rs#L162) takes a circuit description. This gives no guarantee that an assistant always follows the guide. |
| Section 5 | Confirmed the drill spans, file counts, repeat export test, open and short fixtures, and optional `CW_FAB_CHECK`. The tests remove copper **before** export. They do not corrupt an emitted file. [`firm_unrouted`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/tidy.rs#L188-L225) temporarily sets automatic tracks and via lands of one net to 2 µm. This tests contact, not minimum width. |
| Section 6, PR 5 | **Wrong attribution.** [PR 5](https://github.com/tdaira/copperweft/pull/5) describes eight layers, 183 parts, 245 nets and six opens. It closed without merge. [PR 6](https://github.com/tdaira/copperweft/pull/6) reports the 12-layer board with 215 parts, 197 nets and 690 warnings. Its reroute used filled and capped vias. The 0.75 and 0.80 mm drill test also comes from PR 6. |
| Section 6, PRs 7 and 9 | Confirmed as **author reports**. [PR 7](https://github.com/tdaira/copperweft/pull/7) reports 275 opens before the trial and zero after it, with 1,023 warnings. The trial used manual moves on nine parts and specified via spans. The review found risks at the other trace end and in the land bounds. Its pin maps were provisional. [PR 9](https://github.com/tdaira/copperweft/pull/9) separates the two LED layouts from the repair with 440 warnings and 186 unconnected pins. |
| Section 6, release and tests | Confirmed the [release date](https://github.com/tdaira/copperweft/releases/tag/v0.6.0) and [version change](https://github.com/tdaira/copperweft/pull/79). The 50 mm square benchmark uses four ICs, 64 passives, 0.10 mm tracks, 0.15 mm clearance and a limit of 40 iterations. These are test inputs. |
| Section 7 | These are proposals. We found no independent timing, hardware or fabrication result that establishes their benefit. The public records lack the private trial boards. We could not reproduce their results or isolate the effect of one change. |

## What to take into the plan

### 318. One identity for each unassigned pin

[`fab_check.rs`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/tests/fab_check.rs#L105-L153)
gives each unassigned pin its own key. It ignores opens for those pins but can detect a short between two of them.
[Our checker](../../../tools/fab_output_check.py) uses one `has_nc` flag for a complete group.
This flag can distinguish a named net joined to an unassigned pin. It cannot count two different unassigned pins.

We reproduced this case on HyperRoute `d7d5d4cd` with a local MinGW Release build.
We used [the two-net fixture](../../../tests/python/test_fab_output_check.py) in a temporary directory.
We replaced both `SIG_B` records in the IPC-D-356 file and cleared their X2 net attributes on both layers.

The two plated pad centers are 10 mm apart. We removed or kept the 0.5 mm top track between them.
All four runs matched every test point. The attribute check passed each time.

| U1-2 | U2-2 | Track | Geometry verdict | Shorts |
|---|---|---|---|---|
| N/C | N/C | absent | pass | 0 |
| N/C | N/C | present | **pass** | **0** |
| N/C | SIG_B | present | fail | 1 |
| SIG_C | SIG_B | present | fail | 1 |

The second row is a missed short under the fixture's requirement that the two pins stay separate.
This is a synthetic test. It gives no estimate of the number of affected boards.
Item 318 preserves separate identities only where the data supports them.

### 319. A grid shift with the same pitch

[`groups`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/propose.rs#L413-L473)
selects offsets of zero or half a pitch on each axis. The initial choice depends on the number of automatic tracks and vias.
When a round adds nothing, `route_passes` tries the other offsets within its budget.
[`blocked_routes_try_each_grid_offset_within_the_round_budget`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/tests.rs#L4578-L4595)
checks the sequence. It does not show a gain.

[Our grid](../../../src/router_grid.cpp) chooses one offset from the modal pad coordinates.
Item 127 found one grid-only exit in 778 open connections. Item 128 stopped there. Item 234 repeats that audit on larger boards.
These checks do not decide if a channel between two legal exits falls between grid rows.

Item 319 tests that hypothesis on item 240's windows. It holds angles and pitch fixed.
This separates the effect of the origin from the effect of a free-angle path. It changes no baseline or default.

### 320. Identify work after reload

[`Provenance`](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-model/src/provenance.rs#L25-L156)
separates the author, lock and permission to regenerate.
[The writer](https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-project/src/lib.rs#L498-L530) separates replaceable tracks and vias from protected ones.
An import can allow movement while it forbids automatic removal.

[Our Apply operation](../../../kicad_plugin/hyperroute_ipc/hr_kicad.py) returns counts.
[Preview](../../../kicad_plugin/hyperroute_ipc/route_preview.py) compares geometry and checks for stale state.
Neither establishes that an unlocked track after reload still belongs to the last job.
Item 320 tests whether a read-only comparison can do that. Identical geometry alone is unsafe because a session import can change IDs.
The item adds no automatic removal and changes no lock rule.

## Overlap and exclusions

We checked the full plan and its closed trials. These items cover the other proposals in section 7.

| Finding | Existing work or reason to stop |
|---|---|
| Exact acceptance and limits | Items 40, 143 and 315 cover agreement, ±1 nm boundaries and arc error. Do not adopt a fixed slack from another geometry kernel. |
| Via, drill and process | Items 66, 158, 173, 190, 235, 263 and 267 cover spans, holes, process limits, tiers and via protection. A clean result on a private board gives no basis to assume filled vias. |
| Protection, review and recovery | Items 6, 7, 63, 92, 122, 171, 275 and 276 cover incremental routing, protected copper, selection, preview, cancellation and Undo. KiCad owns document recovery. Decision 41 leaves elastic part moves outside this work. |
| Deterministic search and speed | Items 8, 9, 12, 144, 207 and 309 cover search storage, bounds, parallel order, ties and input order. Decision 46 governs any baseline change. Compare direction states in item 207 against the [earlier study](../../LITERATURE.md). |
| Negotiation, access and repair | Items 10 to 15, 53, 94, 129 and 233 cover occupancy, conflict removal, escape, local repair and shove. Items 238 to 245 cover free-angle tests under decision 49. A blocked edit gives no evidence for a new shove algorithm. |
| Cleanup and output | Items 16, 50, 108, 139, 147, 167, 190 and 310 cover exact acceptance, independent pins, disagreement records, fabrication files, fault tests and a second checker. Do not globally alias nets or suppress manual opens. |
| Placement and special routes | Items 42, 46, 49, 66, 131, 217 and 299 cover locks, placement trials, routed scores, span rules, bus order and board shape. The channel and HDI commands rely on narrower input conditions. |
| Circuit and import | Items 62, 65, 67, 68, 187, 198 and 237 cover intent, rules, conversion loss, parity and zone connectivity. Keep the schematic as an independent comparison. Do not recreate a CAD editor or a circuit simulator. |
| Results and repeatability | Items 138, 142, 145, 146, 277, 283, 286 and 314 cover quality measures, scope, fuzz tests, review records and local operation. No cloud dependency or vendor defaults. Decision 24 governs speed evidence. |

The grid threshold is a proposed screen for further work only.
No new decision is necessary. None of these items authorizes a code transfer or a change to the route contract.
