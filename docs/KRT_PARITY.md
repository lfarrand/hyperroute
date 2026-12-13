# What KiCad Routing Tools does that HyperRoute does not

**Lee, 2026-11-23:** "Hyper Route should support all of the features that KiCadRoutingTools
does." This page is the list that requirement is measured against: each feature of
[KiCad Routing Tools](https://github.com/drandyhaas/KiCadRoutingTools) (KRT), what HyperRoute has
today, and what is missing. **Nothing on it is built.** It is a reading of KRT's documentation at
commit `61565f3` (version 0.24.2, 2026-11-22), not a test of KRT: no feature of KRT's was run
for this page, and "KRT does X" means its documentation says so. HyperRoute's column is from
[ARCHITECTURE.md](ARCHITECTURE.md), the README's option table and [USER_GUIDE.md](USER_GUIDE.md).

How the reading was done: KRT's `docs/README.md` and every page it links (34 pages, 1.9 MB).
Read in the main: the README, the routing architecture, rip-up, net ordering, differential pairs,
length matching, power nets, plane routing, the skills page and the configuration page's option
tables. Read in part: bus routing (by a summary), the two fanout guides (their feature lists),
the bus solver's page (its first 140 lines and two sections) and the utilities page (its tool
list and `autoroute.py`). Read by outline and opening only: the design brief, floorplan intent,
placement guide, the six API pages, the release pipeline, contributing, the test guides, the
movie guide, the Rust module's page and the historical design-rules proposal. Not read: KRT's
`CLAUDE.md`, its conventions for contributors. A feature described only on a page read by
outline may be missing from the tables.

Whether KRT is a router we compare against: yes. It is `krt` in `tools/other_routers.py` and one
of the seven jobs of `.github/workflows/benchmark.yml`, run at its newest commit on every push
to `main` ([OTHER_ROUTERS.md](OTHER_ROUTERS.md)). The benchmark runs its `py_router/autoroute.py`.

## The short of it

KRT is a toolchain round a router: placement, plane pours, package fanout, differential pairs,
routing, length matching, clean-up, a dozen checkers, renderers, a plugin and agent skills.
HyperRoute is a router: one fast, deterministic engine with incremental routing and two plugins.
The gap is therefore wide, and most of it is not routing speed.

**One thing decides how much of it can be built at all: what the router is given.** KRT reads
and writes the `.kicad_pcb` itself. HyperRoute takes a Specctra DSN and returns a session. A DSN
does not carry the stackup (needed for impedance, delay and via barrel length), pad-to-die
lengths, rule areas and their conditions, mask layers, groups, locks, user-layer drawings or
part courtyards, and a session cannot return a zone, a moved part or a changed pad net. About
half the rows below need one of those. **Lee, 2026-11-23: a reader and writer for `.kicad_pcb`,
beside the DSN path** (decision K1, below). It is the first thing to build from this page.

## Routing engine

| Feature | KRT | HyperRoute today | Missing |
|---|---|---|---|
| Search | A* on a grid, 8 directions, vias, in Rust; a weighted heuristic (2.3 by default); a probe from each end before the full search | A* on a grid, 8 directions, through vias, in C++; an octile heuristic made aware of obstacles (plan item 9); negotiated congestion (PathFinder) as the core loop; threads; the same output on every machine and thread count | Nothing. KRT lists "no coarse grid assignment" as a limit of its own; HyperRoute has `--global-route` |
| When a net fails | One net at a time in an order, then rip-up: the nets on the failed search's frontier are ranked (five rankings), ripped one more at a time up to `--max-ripup`, and re-routed from a queue; a soft cost round a ripped net's old corridor; a history cost | Negotiation over all nets, then an endgame, a second chance and rip-up repair of depth 1 | Nothing that is a feature. Its blocker rankings (`mincut`, `bidir`) are ideas for plan item 14 |
| Recovery ladder | A net still open is retried in a small window on a finer grid, then narrower down to a fab floor with every narrowing disclosed, then at half the grid with the right to rip | Neck-down to the narrowest class width near a pad; no retry at other sizes | A finer-grid retry for boxed-in nets; stepping width and via down to a declared floor, reported per net |
| Net order | Maximum planar subset from the order of pads round two chips (the default), inside-out, as given, buses first | Not applicable to negotiation; pin order within a net is Prim's | Nothing as a feature. The crossing count is the same quantity as [LITERATURE.md](LITERATURE.md)'s escape ideas use |
| Multi-pad nets | Longest edge of a spanning tree first, the rest as taps onto it after length matching | A spanning tree whose connections may end anywhere on the net's copper | Nothing |
| Layer costs and direction | A cost multiplier per layer; a preferred direction per layer | `--layer-direction-cost`; no per-layer multiplier | A per-layer cost (KRT uses it to keep signals off plane layers) |
| Vias | Through by default; one span of micro, blind or buried vias per route step (`--via-span`) | Through only | Partial-span vias (on the roadmap's "later" list) |
| Push and shove | No (its own limit) | No | Nothing |
| Existing copper | Kept unless a net is named to be ripped; locked and protected nets are never ripped; `--preview`, `--undo` | Incremental routing: existing copper joins what it touches and is never moved; `--drop-dangling`; `--reroute-nets`; in KiCad the result is one undo step | Reading KiCad's lock on a track; protected nets; a preview that writes nothing |
| Scope of a run | Net patterns with exclusions; by part; by group (schematic sheet, KiCad group, name prefix, a chip and its capacitors) | `--only-nets`, `--only-parts`, `--skip-net`; the IPC plugin routes a selection | Patterns and exclusions; groups |

## Rules and manufacturability

| Feature | KRT | HyperRoute today | Missing |
|---|---|---|---|
| Net classes and custom rules | One resolver in KiCad's order: pad overrides, classes, `.kicad_dru`, board minimums, then a fab floor; per-layer rules; rules scoped to one rule area in part | Class widths and clearances from the DSN; `.kicad_dru` rules as floors that only tighten; the rest left to KiCad's DRC and counted | Per-layer clearances; rules inside a rule area |
| Fab tiers | JLCPCB floors (`standard`, `advanced`, `auto`), an overrides file, `--escalation` saying how far below a requested size a net may go, `--strict-sizes` to fail instead | None: the board's rules are the rules | A declared manufacturing floor and a disclosed step-down |
| Keep-outs | KiCad rule areas, net-filtered; polygons drawn on a User layer; solder-mask openings kept clear by default; a ring round mounting holes; ball-array zones | Keepouts as the DSN carries them; a 10 µm margin. The round trip (`tools/kicad_roundtrip.py`, `add_graphic_keepouts`, called when a board is made ready for export) adds a keep-out, a bounding box, over each solder-mask opening and each copper text or graphic before the DSN is written; the router itself, given a DSN from elsewhere, knows no mask layer | Mask openings by their shape and not their bounding box, and for a DSN that did not come through the round trip (STATUS.md records solder-mask bridges on StickHub, and the first look found six on ulx3s); user-layer polygons; mounting-hole rings |
| Keep-away between nets | `--keep-away` between two net groups, as a cost or a rule | No | The option |
| Kelvin sense branches | A KiCad group named `sense:REF.PAD` is joined only at its star pad | No | Needs groups from the board |
| Impedance | Track width per layer solved from the stackup for a target impedance, single or differential, microstrip, stripline or coplanar; recorded in the project and audited by a checker | No | Needs the stackup |
| Teardrops | `--add-teardrops` | No | The option |
| Writing the rules back | The sizes a board was routed at are written into the `.kicad_pro` so that KiCad's DRC grades at them | No: the project is never changed | Only if fab tiers are built |

## Differential pairs

HyperRoute has none of this ([ARCHITECTURE.md](ARCHITECTURE.md), "Known limitations").

| Feature | KRT |
|---|---|
| Finding pairs | By name: eight conventions (`_P`/`_N`, `+`/`-`, `_t`/`_c`, USB `DP`/`DM`, indexed forms), paired only within one convention; a skill finds them by pin function |
| Routing | One centre line searched in (x, y, heading) with a Dubins-path heuristic and a minimum turning radius, then P and N offset from it; mitred corners |
| Ends | A ladder of setback distances and angles in front of the pads; bare pads; pads on another layer; connectors; an escape via to launch on an inner layer |
| Vias | Both vias placed across the centre line with approach and exit tracks; ground return vias beside them |
| Polarity | A P/N mismatch resolved by swapping pad nets, only for pairs named as allowed |
| More than two ends | Routed as a chain; a pair too short to couple is routed as two single nets |
| Width and gap | From the net class, or solved for a differential impedance |
| Matching | P against N within a pair; a pair against a group; across series capacitors end to end |

## Length and delay

HyperRoute has none of this.

| Feature | KRT |
|---|---|
| Groups | Named by net patterns, or `auto`: DDR2 to DDR5 and LPDDR4/5 nets sorted into byte lanes and command/address by name |
| Meanders | Trombone bumps with 45° corners, each bump checked for clearance, spilling over several straight runs |
| What is measured | Copper, via barrels from the stackup, and each pad's pad-to-die length |
| Delay | `--time-matching`: picoseconds per layer from the stackup, microstrip against stripline; KiCad 10 tuning profiles |
| Protection | A matched net is recorded as protected and not ripped by a later step |

## Power and planes

| Feature | KRT | HyperRoute today | Missing |
|---|---|---|---|
| Wide power tracks | Widths by net pattern or class; a failed wide route retried narrow, wide again where it fits, with a stepped taper | Class and per-net widths; neck-down that is all or nothing within a zone round a pad | The taper; wide again past the pinch |
| Pours | Creates the zones, on chosen layers; several nets on one layer split round routed spines; pads welded to the pour by the route step | None created. A pour in the DSN can be left to its net (`--skip-net`, `--plane-fanout-um`); the benchmark strips pours | Creating pours and choosing their layers: plan item 17, and Lee's requirement of 2026-11-21 that current decides width or pour |
| Stitching | A lattice of vias across a plane pair, a pitch from a maximum frequency, a via fence along the board edge, thermal via arrays under exposed pads | No | All of it |
| Return vias | A ground via beside each signal via, where the ground is poured on two layers | No | All of it |
| Repair | Regions of a pour cut off by other copper are found and joined; pads the fill cannot reach are tapped | No | Needs the filled zones |
| Reports | Plane resistance and current capacity; a power-drop report; track widths after IPC-2221 | No | Item 17 names the current-to-width step |

## Package escape

| Feature | KRT | HyperRoute today | Missing |
|---|---|---|---|
| Ball arrays | `bga_fanout.py`: channels between balls, dog-bones, under-pad vias for full arrays; pairs escaped together; layers shared out; plane balls dropped to their plane; any angle, either face | The escape planner (`--escape-planner`, off by default) gives fine-pitch surface pins a stub and a through via; no ball array is in the benchmark's 8 demos | A ball-array escape. Four of the copied real designs have arrays, and the four `fb_t2q_*` boards are a bus between two of them (`bench/corpus/krt`) |
| QFN and QFP | `qfn_fanout.py`: a straight stub and a 45° fan per pad, room shared with a neighbouring chip, an under-pad escape | The escape planner, as above | The fan; via-in-pad |
| Decoupling capacitors | Moved off fanout vias after a fanout | No: parts are never moved | Needs a writer for part positions |
| Pin and target swaps | Interchangeable nets re-assigned to targets by the Hungarian method; stubs moved to the other layer before routing to save a via | No | Both; a swap changes pad nets, which a session cannot say |

## Buses and guidance

| Feature | KRT | HyperRoute today | Missing |
|---|---|---|---|
| Buses | `--bus`: nets whose ends cluster are found, one corridor planned for the group, members routed middle-out and drawn towards their routed neighbour | No | All of it |
| The whole-route bus step | `awx/route_bus.py`: a bus between two ball arrays planned whole by CP-SAT and a linear program (Haas, arXiv:2610.35601) | No | Read on 2026-11-23: minutes for 51 nets by its own figures, and KRT's README accepts different copper on different machine types, so not for the core as it stands |
| Guide corridors | A polyline drawn on a User layer is followed as waypoints | No | Needs user-layer drawings |

## Placement

HyperRoute places nothing. KRT: parts sorted into functional groups and annealed under one
objective over 12 seeds, the best six judged by a fast route; a design brief stating what the
board is for (which connectors face the user, which edge); a floorplan intent that a board is
graded against; part heights from 3D models so that a part may stand under a module; datasheet
layout templates; tidy reference labels. **Lee, 2026-11-23: placement is for a future phase**
(decision K2). It is a second product beside a router, and it needs the writer of decision K1 for
part positions. The plan now holds it as items 42 to 49, placement with thermals, the last step
of the order of work ([PLAN.md](PLAN.md), decisions 35 to 40).

## Checking, clean-up and reports

| Feature | KRT | HyperRoute today | Missing |
|---|---|---|---|
| DRC and connectivity | Its own checkers, cross-checked against `kicad-cli`; a route of the exact links KiCad reports open | A clearance verifier and `copper_connected()` in the tests; the harness scores with KiCad's own DRC | Nothing needed for routing; a standalone checker is KRT's convenience |
| Hygiene | Orphan stubs, redundant loops, soft joints, dangling vias, long off-grid segments, pad geometry, mounting holes | `--drop-dangling`; smoothing | A hygiene pass and its report |
| Signal-integrity audits | Impedance against the declared target, a reference plane under each signal, return-via coverage | No | Follow from impedance and planes |
| One verdict | `check_complete.py`: done, incomplete, or clean only against lowered floors; an improvement gate that reverts a step that made the board worse | Exit codes 0 and 2; the regression gate in CI | A single "is it done" verdict for a user |
| Clean-up | One ordered pipeline reconciled against connectivity | Clean-up reroutes each net with vias for fewer vias; pull-tight smoothing | Plan item 16 |
| Why a net failed | Blockers named per failed net in a JSON summary; a diagnosis skill | `--explain-unrouted`, per pad, with the nets in the way | Nothing |

## Interfaces

| Feature | KRT | HyperRoute today | Missing |
|---|---|---|---|
| KiCad plugin | One dialog with tabs: Auto, Route, Advanced, Differential, Fanout, Planes, Log, About; settings kept between sessions | The IPC plugin (route, route a selection, re-route moved parts, explain) and the older SWIG plugin | Tabs for whatever is built from this page |
| Whole board in one command | `autoroute.py`: reads the board and runs planes, fanouts, capacitor moves, pairs and route passes, each graded, the best kept | One command routes the signal nets | An orchestrator, once there are steps to orchestrate |
| Plans | A routing chain saved as JSON, replayed headless or loaded in the plugin | No | As above |
| Agent skills | Eleven Claude Code skills: placement, routing plans, power nets, high-speed nets, pairs by pin function, stackup, plane mapping, failure diagnosis, board review, stress test, 3D movie | None | A future phase (decision K3) |
| Pictures | PNG stills of a board, a power view, movies of a routing run and of a placement, in 2D and 3D | No | A future phase (decision K3) |
| A library | Its Python modules documented for use as one: parser, writer, net queries, impedance | A C++ library (`kr_core`) with no documented API | Not asked for |

## What HyperRoute has that KRT's pages do not claim

Not a comparison of quality, which only the benchmark gives: negotiation over all nets at once
as the core; a coarse global route; the same session on every platform and thread count, with
budgets in expansions; incremental re-routing of moved parts from inside KiCad; a per-pad answer
to why a connection was left; threads; and no dependency beyond a C++ compiler.

## Decisions, all four settled by Lee on 2026-11-23

| | Question | Lee's answer |
|---|---|---|
| K1 | How does HyperRoute get what a DSN cannot carry (stackup, rule areas, mask layers, groups, locks, user-layer drawings) and return what a session cannot (zones, moved parts, swapped nets)? | "a `.kicad_pcb` reader and writer sounds more flexible" (than going through the IPC plugin, which was this page's assumption). So: a reader and a writer for `.kicad_pcb` beside the DSN path, needing no KiCad. The DSN path stays; the plugins may use either |
| K2 | Is placement in scope? | "for a future phase" |
| K3 | Are the agent skills, the renders and the movies in scope? | "for a future phase" |
| K4 | Turn the list into plan items now, or after the speed and completeness items? | "after". The original list was deferred. Items 55–60 now cover the researched escape and pair work; "speed on the PC" (plan decision 27) and the completeness items come first |

What K1 leaves open, for the item that builds it: the writer must leave everything it does not
understand in a board file as it found it; KiCad's file format changes between releases (KRT's
parser page lists versions 6 to 10 and its differences between 9 and 10); and the IPC plugin
today exports a DSN, so it either keeps doing so or moves to the new reader.

## A proposed order, if all of it is wanted

This is the original parity sequence. The [research follow-ups](PLAN.md#phase-m-routing-research-and-validation) now schedule the native pair data, coupled routing, delay and tuning work. K4 keeps implementation behind the current speed and completeness work. The remaining entries retain their earlier status.

1. A reader and a writer for `.kicad_pcb` (decision K1).
2. Differential pairs: found by name, routed coupled, vias in pairs. The largest single gap,
   and what `lvds_converter_dualclk` and the `qfn_*` boards of `bench/corpus/krt` test.
3. Pours and power: plan item 17 widened to creating pours, welding pads and stitching.
4. Package escape for ball arrays and a QFN/QFP fan: plan item 15 widened.
5. Length and delay matching, after pairs.
6. Partial-span vias.
7. Fab floors with a disclosed step-down, the finer-grid retry, a tapered neck-down.
8. Keep-outs from user layers, and mask openings by their shape (the round trip already keeps
   their bounding boxes clear), keep-away, guide corridors, teardrops.
9. Bus detection and corridors.
10. Impedance from the stackup, and the three audits that follow from it.
11. A hygiene pass, a single verdict, an orchestrator and the plugin tabs for the above.
12. A later phase (decisions K2 and K3): placement, agent skills, renders and movies.
