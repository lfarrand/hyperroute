# Copperweft Lessons for a Deterministic PCB Autorouter

## Executive Summary

Copperweft's most useful lesson is not a particular search algorithm. It is the need to keep logical correctness, routability, geometric legality, emitted-file connectivity, and manufacturing readiness separate. Its source contains useful defensive checks, but its public examples also show why a high completion count is not a quality certificate.

- **Pin the Implementation**: v0.6.0 was published on **21 December 2026**. The release preparation PR is primarily a version bump, not a new routing algorithm. Keep that snapshot separate from the unmerged work opened on 22 December. [33][30][47] -> Use the specified immutable commit as the implementation baseline.
- **Make Costs Physically Meaningful**: The general router uses eight-direction planar search, directional state, and weighted A*. Its default via cost is adjusted for grid pitch, while several other costs are per step or turn. [18][32] -> Specify dimensions and scaling for every cost before tuning it.
- **Treat Vias as Volumes**: The implementation distinguishes trace occupancy, via-land clearance, and drill constraints. Later fixes expose failures when those representations disagree. [15][49] -> Check both ends, every traversed layer, and the hole independently.
- **Return Legal Partial Results**: Negotiated routing retains its best state and ultimately removes conflicting solutions rather than reporting overlapping copper as success. [34] -> Prefer an explicit unrouted net to an attractive but illegal completion score.
- **Verify the Manufacturing Representation**: The fabrication tests reconstruct connectivity from emitted Gerber and drill files, and deliberately remove a track or via to demonstrate detectable opens. [27] -> Adopt this representation boundary, but add an independently implemented reader and clearance oracle.
- **Do Not Confuse Counts With Measurements**: The benchmark asserts completion and congestion properties; the reviewed material does not establish independently measured speed, electrical performance, or fabrication success. Author examples include zero errors alongside **690** or **1,023 warnings**. [7][46] -> Publish a result vector, not a single success percentage.
- **Protect Human Intent Transactionally**: Routing proposals and local repair are bounded mechanisms, while component-follow editing explicitly does not shove or guarantee clearance. [56][14][54] -> Separate proposal generation, exact checking, acceptance, and persistence.
- **Keep the Core Local**: Copperweft exposes file and command workflows as well as an assistant-facing UI. Its libraries and application also have different licenses. [6] -> Build an independently usable local CPU core; make any agent integration optional.

## 1. From Routing Request to Committed Copper

### The general router is a grid-and-direction search, not continuous geometry

The relevant library files are `crates/copperweft-autoroute/src/{lib,grid,search,forbidden}.rs`. `RouteGrid` stores an origin, pitch, dimensions, layer plans, blocked cells, forbidden via sites, reservations, and actual pad ownership. Reservations and actual pad copper are distinct: a clearance claim must not erase the fact that a pad belongs to its own net. Grid construction conservatively blocks cells touched by obstacles, rather than testing cell centers alone. [15]

A search state includes the grid cell and incoming direction, with a separate no-entry-direction state. This makes turn cost part of the state rather than an after-the-fact preference. The search considers eight planar directions and has an expansion limit; its relevant functions include `find`, `relax`, `relax_via`, `push`, and `unwind`. [18]

| General-router cost | Default | Meaning and limitation |
|---|---:|---|
| Orthogonal step | 1,000 | Per grid step, not a length in nanometers |
| Diagonal step | 1,414 | Integer approximation to diagonal distance |
| Against preferred direction | 800 | Additional step penalty |
| Bend | 300 | Per 45-degree change; a 90-degree turn costs twice this |
| Via | 20,000 before pitch adjustment | `RouteCost::for_pitch` scales it to an equivalent 1.5 mm detour |
| Congestion coefficient | 2 | Negotiation penalty coefficient |
| History coefficient | 1,000 | Accumulated contention penalty |
| Heuristic weight | 1,600 | A weight of 1.6 relative to the 1,000 scale |

These are source defaults, not measured optimal settings. The planar heuristic is octile distance with weighting, plus a layer-change allowance; equal-priority heap entries are ordered by state index through `Reverse<(f, state)>`. [32]

**Analysis:** The default is weighted A*, so it should not be advertised as a shortest-path guarantee. Moreover, a deterministic heap does not by itself establish deterministic board routing: terminal enumeration, net order, candidate acceptance, and geometry conversion must also have total ordering.

### Tree growth and negotiation are separate from geometric acceptance

In `lib.rs`, `solve` grows a net as a tree. Each connection searches from the accumulated tree cells toward another terminal, rather than independently joining a fixed chain of pins. At the outer level, `route` delegates to `route_with_progress`; the library prepares nets in input order and rotates the processing order as `(step + iteration) % count`. After the initial iteration, settled, noncontending routes can remain, while other routes are ripped up and solved again. [16][34]

The library default is **30 iterations**. It records a best state using the lexicographic pair of overuse and unrouted counts, and stops on successful zero-overuse conditions or bounded lack of progress. At finalization it removes contested solutions until overlap is gone, preferring removal according to contention, solution length, and index tie-breaking. Removed solutions become routing failures, not committed conflicting copper. [16][34]

This is a useful failure policy. A clean-room implementation should preserve the distinction between temporary negotiation occupancy and accepted copper. The small falsification case is two nets competing for one exclusive corridor: one must remain explicitly unrouted if no legal joint solution exists.

### Application routing adds proposals, rules, cleanup, and rechecking

At application level, `crates/copperweft-app/src/layout.rs` contains `connect_pins`, `route_all`, `route_passes`, and routing-removal helpers. `propose.rs` produces a `ChangeSet`, uses per-net role widths, clearances, allowed layers, and ordering, and has a separate application iteration limit of **2,000**. It also retries stranded nets by reordering them. These are not the library's 30-iteration defaults. [20][56]

`local_route.rs` bounds repair by whole nets within a window. Everything outside that repair set remains an obstacle, and the candidate is subjected to global refill/checking rather than only a local visual test. The README states that ordinary autorouting preserves drawn or locked copper. That is a documented policy, not proof that every editing operation treats every lock identically. [14][6]

**Decision:** Copy the separation of search, proposal, and checked acceptance. Do not copy the numerical defaults without a dimensional specification and adversarial fixtures.

## 2. Specialized Engines, Placement, and Determinism

### There is no single universal board-routing algorithm

Copperweft contains specialized application routing paths in addition to the general library. Their assumptions matter as much as their algorithms.

| Mechanism | Source evidence | Important boundary |
|---|---|---|
| General grid router | Directional-state search, multi-source tree growth, congestion negotiation | A generic layer change has one price, independent of the number of layers crossed. [32] |
| Channel routing, `channels.rs` | 25,000 nm step; orthogonal/diagonal costs 10/14; bend cost 30; bounded searches and 12 occupancy-reset passes | Restricted board geometry and placement assumptions; uses through vias at ports. [28] |
| HDI routing, `channels/hdi.rs` | 50,000 nm pitch; bounded grid; span-aware via capabilities and drill masks | Four- or six-layer, single-outline, top-side cases with filled/capped-via capability; rejects certain keepout/zone situations. [24] |
| Cleanup, `tidy.rs` | Dead-copper pruning, chain merging, bend straightening | Must preserve connectivity and avoid worsening checked results. [23] |
| Interactive following, `edit/follow.rs` | Moves attached endpoints and repairs nearby segments | No clearance checking or shove; collisions are left to DRC. [54] |

The lesson is architectural: specialized routers can be valuable if unsupported cases are rejected explicitly. Their costs are not interchangeable. For example, HDI via prices of 85, 110, or 145 plus tax are not the general router's 20,000-unit default. [24]

Channel routing groups nets in ordered maps, builds a Prim-style terminal tree, retains parents on ties, and ranks difficult edges for subsequent passes. It then refills zones and performs connectivity repair. Its acceptance condition is unusually concrete: zero opens, zero DRC errors, and no preview blockers, otherwise the routing is discarded. [28]

That is stronger than returning a high connection count, but it remains acceptance under Copperweft's own checks. It does not establish timing, impedance, return-path quality, or compatibility with an arbitrary manufacturer's process.

### Placement is a separate optimization with routing consequences

`app/autoplace.rs` exposes `propose_placement` and `place_rest`. Already placed components remain fixed; candidate placement is stored separately until accepted. The placement engine considers pin offsets, board outline, keepout exclusions, overlap/off-board counts, estimated wire length, and remaining unplaced components. Its multistart path uses **32 starts**. [13]

`place/sa.rs` uses its own fixed-seed xorshift64* generator. Worsening-move acceptance is an integer-ratio rule, not an exponential calculation. This is useful evidence of deliberate reproducibility, but not a published cross-machine or cross-thread determinism result. [43]

The placement-routing interaction should therefore be evaluated as a candidate pipeline, not assumed beneficial from lower estimated wire length. A compact placement can improve escape routing or make it impossible. A clean-room multistart implementation should use fixed candidate budgets and deterministic winner reduction, not whichever worker finishes first.

### Schematic wire drawing is a different problem

`crates/copperweft-circuit/src/schematic.rs` routes visual schematic wires. Its search uses a Manhattan lower bound to a goal bounding box, bend cost `2 * STUB`, crossing cost `STUB`, and explicit tie behavior. It draws selected small signal connections while using labels for power, ground, cross-block, and other connections. Every pin should receive a wire or label. [44]

PR #78's import-wait improvement concerns this schematic detour search, not evidence of faster multilayer PCB routing. Likewise, schematic wires are not committed board copper. [35][44]

**Decision:** Benchmark board routing, schematic drawing, placement, and cleanup separately. A speed improvement in one says little about the others.

## 3. Geometry, Connectivity, Zones, and the Single Netlist

### Exact predicates coexist with approximation boundaries

`crates/copperweft-geom/src/predicates.rs` uses integer coordinates and `i128` orientation/cross-product calculations. Segment membership includes collinearity and bounded endpoints. The module distinguishes truncated integer square root from ceiling square root and includes a one-nanometer-offset regression case. [19]

However, integer predicates do not make the entire application exact. `model/routing.rs` computes track lengths with per-segment truncated integer square roots. The zone implementation includes floating-point-to-integer rounding. DRC also applies a **10,000 nm** keepout slack to accommodate approximation, with particular boundary-touch semantics. [21][26][29]

For the requested exact CPU implementation, these are important boundaries to redesign or formally bound. The trusted legality kernel should state coordinate limits, overflow behavior, squared-distance comparisons, rounding direction, and whether touching is legal. Optimization estimates can be approximate without allowing approximate acceptance.

### A shared logical circuit is not physical connectivity

The native `.cwft` project is a directory of JSON files: metadata, canonical netlist, placement, routing, zones, rules/checks, schematic placement, and footprints. Schematic wires are regenerated rather than stored as a second electrical connectivity model. `Board::netlist` is the canonical circuit. [42][38]

This removes one familiar synchronization failure: a separately edited schematic-wire graph need not be reconciled with an independently authoritative PCB netlist. It does not establish that the logical circuit was specified correctly, that every pin maps to the intended footprint pad, or that physical copper realizes that circuit. The README explicitly requires every netlist pin to have a physical pad. [6]

The physical checker makes the necessary second distinction. DRC connectivity islands require actual touching copper on a shared layer. A common net label is insufficient. Ratsnest lines form a tree between required islands; they are not simply a count of named nets. Manually owned connectivity can be excluded from unconnected reporting, which must be visible in any reported completion metric. [29]

ERC is different again. `circuit/lib.rs` checks netlist and symbol pin types, including conflicting outputs and undriven inputs. Passing ERC neither measures copper clearance nor validates the intended function of the circuit. [38]

### Zones require their own topology tests

`crates/copperweft-zone/src/lib.rs` clips fills against the board and edge clearance, subtracts obstacles and other-net clearances, applies minimum-width processing, adds thermal relief, and classifies/removes islands. Thermal spokes are added after minimum-width processing so they survive that operation. [26]

A revealing policy is that island removal retains all polygons when no anchoring connection shapes are available. This is not automatically a bug, but it means that "island removal enabled" is not equivalent to "every remaining pour is connected to a required terminal." Stored fills can also be stale after edits. [26][27]

**Decision:** Maintain separate invariants for logical identity, pad mapping, geometric contact, zone anchoring, and ERC. A single shared netlist simplifies consistency; it cannot replace those checks.

## 4. Editing, KiCad Interchange, Automation, and Scope

### Editing demonstrates why provenance is more precise than a global lock claim

`edit/follow.rs::slide_segment` refuses locked tracks and preserves neighboring directions while avoiding movement of fixed pads, vias, or multi-track junctions. Component following is deliberately limited to attached endpoints and nearby segments. It does not shove obstacles out of the way and does not perform a clearance guarantee. [54]

The editor groups a component move and its following changes into one undo operation. The source also permits connected locked routing to participate in certain component-follow transformations. Thus, "autorouting leaves locked copper alone" should not be generalized into "a locked object can never change under any operation." [53][6]

For a separate implementation, define permissions per operation: routing replacement, component movement, manual segment editing, cleanup, and import. A transaction should identify every object it may modify before acceptance.

### KiCad import is explicit conversion, not demonstrated equivalence

The pinned README advertises KiCad 9 board import with **2-32 even copper layers**. `io-kicad/board.rs` provides `read_board` and `inspect_board`, validates layer and net references, and rejects unsupported geometry/settings in several cases rather than silently inventing substitutes. [6][40]

The application preflight is especially instructive. `kicad_board/preflight.rs::Preview::read` constructs a candidate without immediately replacing the project. Errors block import; declared losses require approval. Saving the candidate creates a fresh native project, reloads it, compares relevant content, and writes an import report. Its JSON explicitly reports `kicad_drc_compared: false`.

| Interchange aspect | What the reviewed source establishes | What must not be inferred |
|---|---|---|
| Electrical authority | PCB connections remain authoritative; a matching flat schematic can supplement import | Preservation of all schematic semantics. [50] |
| Rules | Selected class dimensions, assignments, and minima are imported | Complete KiCad rule equivalence. [50] |
| Omitted content | Drawings, copper text, teardrops, sourcing/BOM information, placement exclusions, and other unsupported material can be lost | A lossless round trip. [57][50] |
| Cached fills | Imported fills reflect KiCad's rules and need rechecking | That Copperweft's subsequent refill is identical. [50] |
| Native reload comparison | Checks preservation of the converted candidate | Agreement with KiCad DRC or an external CAM tool. |

The right lesson is to make conversion losses machine-readable and user-visible. The reviewed evidence does not establish a full lossless KiCad board-export round trip.

### Local tools and optional agents

The README exposes commands for tracks, vias, pin connections, routing, local repair, and cleanup. Its assistant workflow can read files/pages, run commands, and log steps. The declarative circuit interface applies a whole circuit description rather than forcing a long sequence of partially valid edits. [6][5][52]

The author nevertheless describes layout as human-led and acknowledges incomplete hands-on validation of tool ergonomics. Preview proposals are not all shown as board overlays before acceptance. These are scope statements, not independent usability findings. [6]

The licensing boundary is explicit: libraries are **MIT OR Apache-2.0**, while `copperweft-app` is **GPL-3.0-or-later**. A separate clean-room design should learn from behavior and failure cases without accidentally treating application code as permissively licensed library code. [6]

**Decision:** Keep the router independently callable through local files and commands. Agent assistance should exercise the same checked transaction interface, not receive a privileged path around it.

## 5. Gerber and Drill Verification: Valuable, but Not Independent CAM

### Follow the emitted representation, not just the board model

`crates/copperweft-fab/src/export.rs::package` emits per-layer copper, outline, mask, paste, silk, drill data, BOM, component placement, and a Gerber job file. Placement uses the same output-frame abstraction. Through-hole mask/paste behavior, nonplated holes, and partial-span drill grouping have dedicated tests. [25]

Some tests are structural. They read each Gerber back with the project's `gerber::read_layer`, check primitive or hole counts, verify span-dependent filenames, and assert that two exports produce identical bytes. Those are useful serialization regressions, but a count is not a dimensional measurement and repeatable bytes are not proof of correct copper. [25]

The stronger boundary is `crates/copperweft-app/src/tests/fab_check.rs::fab_connectivity`. It calls the exporter, reads emitted copper layers and drill files, converts Gerber draws/flashes/regions into polygons, applies dark/clear operations, reconstructs copper pieces, and joins applicable layers through plated holes. Expected pins are then associated with those pieces. A net split across pieces is an open; multiple nets on one piece indicate a short; missing pad copper is separately detected. [27]

### The counterexamples make the oracle credible within its scope

The test board is not merely exported successfully. Removing a track produces an open. Removing a via and refilling the plane produces an open. Another regression protects a short pad-edge-to-via connection that cleanup might otherwise consider dispensable. [27]

This is the project's strongest reusable testing idea: mutate the emitted electrical path and require the oracle to change its answer. The cleanup implementation reinforces it by testing affected connectivity with automatic copper thinned to **2,000 nm**, reducing the chance that finite-width incidental touching hides a topological break. [23]

But independence has limits. The inspected read-back tests use Copperweft's own readers and geometry machinery. They cross a representation boundary, not an organizational or independently implemented parser boundary. In those tests I did not find invocation of an external Gerber/CAM reader. Nor does the reconstructed connectivity test itself establish minimum clearance, solder-mask integrity, paste suitability, annular-ring manufacturability, impedance, or return-path quality. [25][27]

| Check | What it can establish | Remaining blind spot |
|---|---|---|
| Board DRC | Legality under the modeled checks | Exporter or reader mistakes |
| Export/read-back structure | Parseability, expected primitives, holes, spans, repeatable bytes | Correct electrical interpretation |
| Emitted-copper connectivity | Opens, shorts, missing copper under reconstructed geometry | Full manufacturing clearances and process suitability |
| Independent CAM comparison | Proposed additional oracle | Not demonstrated in the reviewed tests |
| Fabricated and measured board | Physical process and electrical evidence | Not publicly confirmed by the material reviewed |

The optional project-wide fabrication read-back test is **ignored by default** and requires an explicit project path through `CW_FAB_CHECK`. Its existence must not be reported as evidence that every example board is checked on every normal test run. [27]

**Decision:** Retain emitted-file connectivity checks, add an independent reader, and run exact clearance checks on reconstructed copper and holes. I found no public fabrication result or independent physical evaluation sufficient to close that last validation gap, and no demonstrated fuzzing campaign in the inspected evidence.

## 6. Dated Defects Reveal the Real Design Priorities

The Japanese material is substantive primary evidence, but most reported results are the author's own development results. Review findings, test assertions, screenshots, and fabricated-board measurements are different evidence categories.

| Public record | Concrete failure or change | Interpretation |
|---|---|---|
| PR #5, available before the pinned release | Author's phone-class study: 12 layers, 215 parts, 197 nets; open-via constraints left escape problems; a filled/capped variant reached zero opens/errors with **690 warnings** | Fabrication capability changes routability; zero errors is not zero concern. [7] |
| PR #6, created 14 Dec, merged 15 Dec | Drill-to-copper, mask, and drill-spacing fixes; remaining drill conflicts checked | Via-center legality is insufficient. [49] |
| PR #7, 15 Dec | HDI/placement work; review identified layer-transition end-width, land-bound, and allowed-layer issues | Some defects were review findings, not reproduced routing failures. [46] |
| PR #9, 16 Dec | Compact placement trials and repair retention; author reports clean 14 x 12 mm and 18 x 18 mm examples | Useful regression cases, not independent fabrication evidence. [48] |
| PR #78, 21 Dec | Faster schematic detour search after import | Do not attribute this to PCB autorouting throughput. [35][44] |
| PR #79 / v0.6.0, 21 Dec | Release preparation and platform/startup improvements | The pinned release incorporates earlier work; the bump itself changes no application behavior. [30][33] |
| PR #80, opened 22 Dec | Save/discard/cancel protections, editing safeguards, and correction of a 3D representation of QFN thermal vias | Later direction, not part of the pinned commit. [47] |

The HDI example in PR #7 is particularly revealing. The author reports reducing a six-layer study from **275 opens** to zero opens/errors after **64 passes**, but with **1,023 warnings**. The same discussion says pin maps were placeholders and DDR timing, impedance, RF, and manufacturing remained unverified. [46]

That is not a failure of the connectivity result. It is a failure of any interpretation that promotes the result into a finished-board claim. Similarly, PR #9 contains both clean compact examples and a separate repair result with **440 DRC warnings** and **186 unconnected pins**. Results must remain attached to their exact board and acceptance criteria. [48]

The deterministic benchmark in `autoroute/tests/benchmark.rs` is a reproducible synthetic fixture: four layers, 100 nets, a 50 x 50 mm board, four QFP-like ICs and 64 passives. It uses 0.1 mm tracks, 0.15 mm clearance, and a 40-iteration configuration. Its assertions include completion/congestion requirements; they are not captured runtime measurements. [37]

**Evidence gap:** Broad English and Japanese searches did not locate a substantive independent Copperweft evaluation. The reviewed public results are source tests, author reports, and review observations. I did not establish independent timing benchmarks, cross-thread/cross-machine output comparisons, or fabricated-board measurements.

## 7. Prioritized Clean-Room Design Decisions

The following are recommendations and proposed falsification tests, not tests performed for this report. Each deliberately includes a reason to reject the idea or its implementation.

| Priority and design idea | Source and failure case | Small falsification test | Reject or redesign if... |
|---|---|---|---|
| **P0: Independent exact acceptance kernel** | Integer predicates are useful, but zones and approximation slack create boundaries. [19][26][29] | Two long near-collinear edges separated by 1 nm; touching and just-separated capsules; coordinates at declared bounds | Acceptance depends on floating rounding, overflow, or the router's occupancy raster |
| **P0: Separate via land, barrel, and drill constraints** | Drill/mask defects and layer-transition review findings. [49][46] | For 0.30 mm drills and 0.50 mm required gap, reject 0.75 mm centers and accept the 0.80 mm boundary; also test a wider trace on the destination layer. [7] | Only the via center or one end is checked; unsupported filled/capped assumptions are silently introduced |
| **P0: Transactional proposals and persistence** | `ChangeSet` routing plus later save/quit protections. [56][47] | Fail acceptance, cancel repair, and simulate failed saving; compare canonical project state before/after | A rejected proposal changes copper, or persistence failure destroys the previous usable state |
| **P1: Fully specified deterministic search** | Explicit heap tie and pitch-scaled via cost. [32] | Repeat with permuted input storage and 1, 2, and N workers; compare canonical outputs and failure reasons | Hash iteration, worker completion order, wall-clock budgets, or undefined equal-cost ties change the winner |
| **P1: Best legal negotiated state** | Best-state retention and final conflict removal. [34] | Two nets, one exclusive corridor; three-terminal net with a shared branch | An overlap survives, an unrouted terminal disappears from accounting, or the last iteration replaces a better legal state |
| **P1: Topology-preserving cleanup with file oracle** | Thin-copper and emitted-link regressions. [23][27] | Pad-edge via, short bridge, branch junction, then intentional track/via deletion | Same-net labels substitute for contact, or cleanup passes only because thick shapes accidentally touch |
| **P2: Deterministic placement portfolio** | Fixed-seed integer annealing and 32 starts. [13][43] | Symmetric equal-score candidates, fixed budgets, reversed worker completion order | The fastest worker wins or a lower wire-length estimate is accepted despite worse legal routability |
| **P2: Capability-scoped specialized routers** | Channel/HDI preconditions and rejection paths. [28][24] | Add a keepout, unsupported layer span, or forbidden via process to an otherwise routable fixture | The engine ignores the feature rather than rejecting or delegating safely |

These decisions should produce a stable result record containing routed terminals, opens, shorts, clearance violations, unsupported features, warnings, via types, geometric lengths, search effort, and emitted-file hashes. The record should distinguish counts, computed geometric quantities, and physical measurements.

For repeatability across machines and thread counts, deterministic random seeds are only the beginning. Use canonical entity ordering, explicit equal-score rules, bounded integer arithmetic, fixed work budgets, and schedule-independent reduction of candidates. Keep any approximate optimizer outside the exact acceptance boundary.

## Synthesis

Copperweft's approaches differ along mechanism, scope, and evidential strength. The general router offers flexible negotiated grid search; channel routing offers stronger structure under narrower geometry; HDI routing adds process-dependent via capabilities; placement explores candidate arrangements; and fabrication read-back checks a later representation. None subsumes the others. [34][28][24][13][27]

Three tensions are especially instructive:

1. **Conservatism versus routability.** Touched-cell blocking protects clearance but can lose narrow legal channels. Smaller or specialized grids recover routes at increased cost and with new assumptions. Exact acceptance should remain independent of whichever search approximation is chosen. [15][24]
2. **Logical unity versus physical truth.** One canonical netlist avoids competing circuit authorities, but physical contact, pad mapping, zone anchoring, and emitted-file geometry still need separate tests. [42][29][26][27]
3. **Automation success versus engineering completion.** Zero opens/errors can coexist with many warnings and explicitly unverified electrical or manufacturing properties. The author's human-led layout scope is consistent with those limits, not contradicted by them. [46][6]

For an independent deterministic multilayer autorouter, the strongest adoption is therefore a hierarchy of evidence: reproducible search, legal transactional copper, independently checked serialized geometry, and finally manufacturing and electrical measurements. Copperweft provides useful implementations and concrete counterexamples for the first three boundaries. It does not, in the reviewed public evidence, close the final one.

## References

1. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/git/trees/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806?recursive=1
2. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/issues?state=all&per_page=100
3. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/releases
4. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/commits?per_page=100
5. *GitHub - tdaira/copperweft: A PCB design CAD: schematic and board as two views of one netlist, autorouting, checks, Gerber output · GitHub*. https://github.com/tdaira/copperweft
6. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/README.md
7. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/pulls?state=all&per_page=100
8. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/LICENSING.md
9. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/Cargo.toml
10. *Ai Design*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/docs/AI_DESIGN.md
11. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/DESIGN.md
12. *Board Tools*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/board_tools.rs
13. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/autoplace.rs
14. *Local Route*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/local_route.rs
15. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/grid.rs
16. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/lib.rs
17. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/forbidden.rs
18. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/search.rs
19. *Copperweft Geom*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-geom/src/predicates.rs
20. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/layout.rs
21. *Copperweft Model*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-model/src/routing.rs
22. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/xtask/src/main.rs
23. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/tidy.rs
24. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/channels/hdi.rs
25. *Copperweft Fab*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-fab/src/export.rs
26. *Copperweft Zone*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-zone/src/lib.rs
27. *Fab Check*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/tests/fab_check.rs
28. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/channels.rs
29. *Copperweft Drc*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-drc/src/lib.rs
30. *Prepare Copperweft v0.6.0 by tdaira · Pull Request #79 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/79
31. *Issues · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/issues
32. *copperweft/crates/copperweft-autoroute/src/search.rs at 3b146f32cbdb6fd0ed75cc75e2826c0b3a197806 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/search.rs
33. *Release Copperweft v0.6.0 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/releases/tag/v0.6.0
34. *copperweft/crates/copperweft-autoroute/src/lib.rs at 3b146f32cbdb6fd0ed75cc75e2826c0b3a197806 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/blob/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/src/lib.rs
35. *回路図の迂回配線探索を高速化してインポート後の待ち時間を短縮 by tdaira · Pull Request #78 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/78
36. *Windows x64 のランタイム不足と OpenGL 非対応環境での起動失敗を修正 by tdaira · Pull Request #77 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/77
37. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-autoroute/tests/benchmark.rs
38. *Copperweft Circuit*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-circuit/src/lib.rs
39. *Copperweft Edit*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-edit/src/lib.rs
40. *Copperweft Io Kicad*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-io-kicad/src/board.rs
41. *Tidy Routing*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/tests/tidy_routing.rs
42. *Copperweft Project*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-project/src/lib.rs
43. *Copperweft Place*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-place/src/sa.rs
44. *Copperweft Circuit*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-circuit/src/schematic.rs
45. *A phone-class board as an example, and what the router needed to lay it by tdaira · Pull Request #5 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/5
46. *Add multi-start placement and negotiated HDI routing with blind microvia checks by tdaira · Pull Request #7 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/7
47. *作業を失う操作に確認を入れ、AI に頼めない理由と現在の値を表示し、3D の放熱ビアの誤表示を修正 by tdaira · Pull Request #80 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/80
48. *Compact board layouts, retain HDI routing and ask before relaxing constraints by tdaira · Pull Request #9 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/9
49. *Add Astra-assisted PCB design, dense routing and via fabrication checks by tdaira · Pull Request #6 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/6
50. *Kicad Board*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/kicad_board.rs
51. *Route Progress*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/route_progress.rs
52. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/circuit.rs
53. *Copperweft View*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-view/src/editor.rs
54. *Copperweft Edit*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-edit/src/follow.rs
55. *Copperweft Io Kicad*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-io-kicad/src/write.rs
56. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/propose.rs
57. *Kicad Board*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/kicad_board/preflight.rs
