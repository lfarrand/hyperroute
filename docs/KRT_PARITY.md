# What KiCad Routing Tools does that HyperRoute does not

> **Status update (2026-12-16, `main` = `713f881e`):** The tables below preserve the historical
> 2026-11-23 KRT documentation reading (`61565f3`, v0.24.2) and the 2026-12-13 Step K3 costed mapping.
> Since then, **Phase N items `65`–`72`** (full native `.kicad_pcb`/`.kicad_pro`/`.kicad_dru` I/O,
> partial-span blind/buried/micro-vias & via-in-pad, `.kicad_dru` resolver & fab-tier ladder,
> automatic native power/split planes & stitching, single-ended & bus delay matching, BGA/QFN escape
> parity / `--bus` corridors / `User.*` guides / Hungarian pin swaps, stackup impedance / SI &
> hygiene audits / teardrops / verdict engine, and declarative JSON routing plan orchestrator /
> 8-tab IPC plugin parity model) **plus items `14`–`17` (`W1`–`W3`), `42`–`49`, `53`, and `55`–`63`**
> have all been implemented on `main` (`713f881e`). See [ARCHITECTURE.md](ARCHITECTURE.md) for the
> shipped modules and [PLAN.md](PLAN.md) Phases R–T (items `88`–`126`) for remaining hardening and
> follow-up items.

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
beside the DSN path** (decision K1, below). It is the first thing to build from this page: plan
item 56 starts it for differential pairs and stackup data, and plan item 65 extends it to full
native `.kicad_pcb`, `.kicad_pro` and `.kicad_dru` board I/O.

**Step K3 costed mapping (2026-12-13, decision K4).** Every remaining feature below is now mapped
to numbered, costed plan items in [PLAN.md](PLAN.md) — existing items 14–17, 42–49 and 55–63, plus
new phase N items **65 to 72** — grounded in Step K1's cause ledger (PR #154 against
[krt-boards/0008](../bench/history/krt-boards/0008_2026-12-13_pr-112-item-40-check-agreement-on-krt-boards_1e6664f.json):
1,045 open connections across 12 of the 21 KRT boards — 666 `boxed-in` [633 BGA], 202 `no-terminal`
[199 grid/pad clearance + 3 footprint copper-graphic], 80 `fine-pitch`, 68 `congestion` [54 on
`fb_t2q_*`], and 29 `no-blocker` on `fb_t2q_*`, with 249 opens sitting on power/ground rails across
six multi-layer boards built for planes). Per decision K4 and decision 40, items 65–72 sit in step
9 of the order of work: after the current speed, completeness and v0.2 release work, and before
placement with thermals.

## Routing engine

| Feature | KRT | HyperRoute today | Missing | Plan item |
|---|---|---|---|---|
| Search | A* on a grid, 8 directions, vias, in Rust; a weighted heuristic (2.3 by default); a probe from each end before the full search | A* on a grid, 8 directions, through vias, in C++; an octile heuristic made aware of obstacles (plan item 9); negotiated congestion (PathFinder) as the core loop; threads; the same output on every machine and thread count | Nothing. KRT lists "no coarse grid assignment" as a limit of its own; HyperRoute has `--global-route` | Done (`9`, `11`) |
| When a net fails | One net at a time in an order, then rip-up: the nets on the failed search's frontier are ranked (five rankings), ripped one more at a time up to `--max-ripup`, and re-routed from a queue; a soft cost round a ripped net's old corridor; a history cost | Negotiation over all nets, then an endgame, a second chance and rip-up repair of depth 1 | Nothing that is a feature. Its blocker rankings (`mincut`, `bidir`) are ideas for plan item 14 | `14`, `53` |
| Recovery ladder | A net still open is retried in a small window on a finer grid, then narrower down to a fab floor with every narrowing disclosed, then at half the grid with the right to rip | Neck-down to the narrowest class width near a pad; no retry at other sizes | A finer-grid retry for boxed-in nets; stepping width and via down to a declared floor, reported per net | `67` |
| Net order | Maximum planar subset from the order of pads round two chips (the default), inside-out, as given, buses first | Not applicable to negotiation; pin order within a net is Prim's | Nothing as a feature. The crossing count is the same quantity as [LITERATURE.md](LITERATURE.md)'s escape ideas use | `55`, `70` |
| Multi-pad nets | Longest edge of a spanning tree first, the rest as taps onto it after length matching | A spanning tree whose connections may end anywhere on the net's copper | Nothing | Done |
| Layer costs and direction | A cost multiplier per layer; a preferred direction per layer | `--layer-direction-cost`; no per-layer multiplier | A per-layer cost (KRT uses it to keep signals off plane layers) and per-net layer restrictions | `67` |
| Vias | Through by default; one span of micro, blind or buried vias per route step (`--via-span`) | Through only | Partial-span vias (blind, buried, micro, via-in-pad, drill-pair/backdrill rules) | `66` |
| Push and shove | No (its own limit) | No | Nothing (bounded local shove screen in item 53) | `53` (screen) |
| Existing copper | Kept unless a net is named to be ripped; locked and protected nets are never ripped; `--preview`, `--undo` | Incremental routing: existing copper joins what it touches and is never moved; `--drop-dangling`; `--reroute-nets`; in KiCad the result is one undo step | Reading KiCad's lock on a track; protected nets; a preview that writes nothing | `63` (preview), `65` (locks/protected) |
| Scope of a run | Net patterns with exclusions; by part; by group (schematic sheet, KiCad group, name prefix, a chip and its capacitors) | `--only-nets`, `--only-parts`, `--skip-net`; the IPC plugin routes a selection | Patterns and exclusions; groups and schematic sheets | `65` |

## Rules and manufacturability

| Feature | KRT | HyperRoute today | Missing | Plan item |
|---|---|---|---|---|
| Net classes and custom rules | One resolver in KiCad's order: pad overrides, classes, `.kicad_dru`, board minimums, then a fab floor; per-layer rules; rules scoped to one rule area in part | Class widths and clearances from the DSN; `.kicad_dru` rules as floors that only tighten; the rest left to KiCad's DRC and counted | Full KiCad precedence resolver, per-layer widths/clearances, and rules scoped to rule areas | `65` (I/O), `67` (resolver) |
| Fab tiers | JLCPCB floors (`standard`, `advanced`, `auto`), an overrides file, `--escalation` saying how far below a requested size a net may go, `--strict-sizes` to fail instead | None: the board's rules are the rules | A declared manufacturing floor and a disclosed opt-in step-down (`--strict-sizes` remains the default) | `67` |
| Keep-outs | KiCad rule areas, net-filtered; polygons drawn on a User layer; solder-mask openings kept clear by default; a ring round mounting holes; ball-array zones | Keepouts as the DSN carries them; a 10 µm margin. The round trip (`tools/kicad_roundtrip.py`, `add_graphic_keepouts`, called when a board is made ready for export) adds a keep-out, a bounding box, over each solder-mask opening and each copper text or graphic before the DSN is written; the router itself, given a DSN from elsewhere, knows no mask layer | Mask openings by their exact shape and not their bounding box, working natively without the round-trip helper (STATUS.md records solder-mask bridges on StickHub, and earlier runs found them on ulx3s); user-layer polygons; mounting-hole rings; ball-array zones | `65` (I/O), `67` (geometry) |
| Keep-away between nets | `--keep-away` between two net groups, as a cost or a rule | No | The option (cost or hard clearance rule) | `67` |
| Kelvin sense branches | A KiCad group named `sense:REF.PAD` is joined only at its star pad | No | Needs groups from the board and star-point routing | `65` (groups), `67` (star routing) |
| Impedance | Track width per layer solved from the stackup for a target impedance, single or differential, microstrip, stripline or coplanar; recorded in the project and audited by a checker | No | Stackup impedance solver and whole-board audit (pair impedance estimate starts in item 58) | `58` (pair), `71` (solver & audit) |
| Teardrops | `--add-teardrops` | No | Opt-in teardrop generation verified against KiCad DRC | `71` |
| Writing the rules back | The sizes a board was routed at are written into the `.kicad_pro` so that KiCad's DRC grades at them | No: the project is never changed | Opt-in `.kicad_pro` write-back only when disclosed fab-floor escalation is explicitly requested | `67` |

## Differential pairs

HyperRoute has none of this yet ([ARCHITECTURE.md](ARCHITECTURE.md), "Known limitations"). Items **56 to 60** schedule the core differential-pair stack, with partial-span paired vias in **66**, return vias in **68**, pair-to-group / series-capacitor matching in **69**, BGA/QFN pair fanout and allow-listed polarity swaps in **70**, and impedance-solved widths/gaps in **71**.

| Feature | KRT | Plan item |
|---|---|---|
| Finding pairs | By name: eight conventions (`_P`/`_N`, `+`/`-`, `_t`/`_c`, USB `DP`/`DM`, indexed forms), paired only within one convention; a skill finds them by pin function | `56` (skill: decision K3) |
| Routing | One centre line searched in (x, y, heading) with a Dubins-path heuristic and a minimum turning radius, then P and N offset from it; mitred corners | `57` |
| Ends | A ladder of setback distances and angles in front of the pads; bare pads; pads on another layer; connectors; an escape via to launch on an inner layer | `57`, `70` (BGA/QFN) |
| Vias | Both vias placed across the centre line with approach and exit tracks; ground return vias beside them | `57` (paired vias), `66` (spans), `68` (return vias) |
| Polarity | A P/N mismatch resolved by swapping pad nets, only for pairs named as allowed | `57` (check), `70` (allow-listed swap via `65`) |
| More than two ends | Routed as a chain; a pair too short to couple is routed as two single nets | `57` |
| Width and gap | From the net class, or solved for a differential impedance | `56` (rules/floors), `71` (impedance solver) |
| Matching | P against N within a pair; a pair against a group; across series capacitors end to end | `58`–`60` (intra-pair), `69` (pair-to-group & series-cap) |

## Length and delay

HyperRoute has none of this yet. Items **58 to 60** cover differential-pair delay/skew and validated meanders; item **69** extends them to single-ended nets, DDR/bus groups and cross-component chains.

| Feature | KRT | Plan item |
|---|---|---|
| Groups | Named by net patterns, or `auto`: DDR2 to DDR5 and LPDDR4/5 nets sorted into byte lanes and command/address by name | `69` |
| Meanders | Trombone bumps with 45° corners, each bump checked for clearance, spilling over several straight runs | `59`–`60` (pairs), `69` (single-ended & groups) |
| What is measured | Copper, via barrels from the stackup, and each pad's pad-to-die length | `56`, `58` (pairs), `65`, `69` (all nets) |
| Delay | `--time-matching`: picoseconds per layer from the stackup, microstrip against stripline; KiCad 10 tuning profiles | `58` (pairs), `69` (groups & tuning profiles) |
| Protection | A matched net is recorded as protected and not ripped by a later step | `65` (protected flag), `69` (matched protection) |

## Power and planes

| Feature | KRT | HyperRoute today | Missing | Plan item |
|---|---|---|---|---|
| Wide power tracks | Widths by net pattern or class; a failed wide route retried narrow, wide again where it fits, with a stepped taper | Class and per-net widths; neck-down that is all or nothing within a zone round a pad | Current-driven widths, stepped taper, and widening again past a pinch | `17`, `68` |
| Pours | Creates the zones, on chosen layers; several nets on one layer split round routed spines; pads welded to the pour by the route step | None created. A pour in the DSN can be left to its net (`--skip-net`, `--plane-fanout-um`); the benchmark strips pours | Creating native pours, split planes and choosing their layers (plan item 17 plus native zone I/O; 249 of K1's 1,045 opens sit on power/ground rails across six multi-layer boards) | `17`, `68` |
| Stitching | A lattice of vias across a plane pair, a pitch from a maximum frequency, a via fence along the board edge, thermal via arrays under exposed pads | No | All of it | `68` |
| Return vias | A ground via beside each signal via, where the ground is poured on two layers | No | All of it | `68` |
| Repair | Regions of a pour cut off by other copper are found and joined; pads the fill cannot reach are tapped | No | Needs native filled zones, island repair and thermal-spoke clearance checks | `17`, `68` |
| Reports | Plane resistance and current capacity; a power-drop report; track widths after IPC-2221 | No | Current-to-width & IPC-2152 check (`17`); DC plane resistance and drop (`45`) | `17`, `45` |

## Package escape

| Feature | KRT | HyperRoute today | Missing | Plan item |
|---|---|---|---|---|
| Ball arrays | `bga_fanout.py`: channels between balls, dog-bones, under-pad vias for full arrays; pairs escaped together; layers shared out; plane balls dropped to their plane; any angle, either face | The escape planner (`--escape-planner`, off by default) gives fine-pitch surface pins a stub and a through via; no ball array is in the benchmark's 8 demos | Full ball-array escape (K1 found 633 of 666 `boxed-in` opens are BGA balls across `haasoscope_pro_max_test`, `ulx3s`, `orangecrab_ext_pll` and `glasgow_revC`, plus four `fb_t2q_*` BGA-to-BGA bus benches) | `55` (lanes), `66` (spans), `70` (full BGA parity) |
| QFN and QFP | `qfn_fanout.py`: a straight stub and a 45° fan per pad, room shared with a neighbouring chip, an under-pad escape | The escape planner, as above | Selective QFP escape (`15`); 45° fan, shared room and under-pad escape (`70`) | `15`, `70` |
| Decoupling capacitors | Moved off fanout vias after a fanout | No: parts are never moved | Needs a writer for part positions; deferred to placement (decision K2) | `42`, `46` (later phase) |
| Pin and target swaps | Interchangeable nets re-assigned to targets by the Hungarian method; stubs moved to the other layer before routing to save a via | No | Both; pad-net swaps written natively with an ECO report via item 65 | `70` (via `65`) |

## Buses and guidance

| Feature | KRT | HyperRoute today | Missing | Plan item |
|---|---|---|---|---|
| Buses | `--bus`: nets whose ends cluster are found, one corridor planned for the group, members routed middle-out and drawn towards their routed neighbour | No | Ordered bus exits (`55`) and endpoint-clustered middle-out bus corridors (`70`, targeting `fb_t2q_*`'s 54 congestion opens) | `55`, `70` |
| The whole-route bus step | `awx/route_bus.py`: a bus between two ball arrays planned whole by CP-SAT and a linear program (Haas, arXiv:2610.35601) | No | Read on 2026-11-23: minutes for 51 nets by its own figures, and KRT's README accepts different copper on different machine types, so kept out of the deterministic core | Out of core (noted in `70`) |
| Guide corridors | A polyline drawn on a User layer is followed as waypoints | No | User-layer polyline parsing (`65`) and waypoint guidance (`70`) | `65`, `70` |

## Placement

HyperRoute places nothing. KRT: parts sorted into functional groups and annealed under one
objective over 12 seeds, the best six judged by a fast route; a design brief stating what the
board is for (which connectors face the user, which edge); a floorplan intent that a board is
graded against; part heights from 3D models so that a part may stand under a module; datasheet
layout templates; tidy reference labels. **Lee, 2026-11-23: placement is for a future phase**
(decision K2). It is a second product beside a router, and it needs the writer of decision K1 for
part positions. The plan now holds it as items **42 to 49** and **61**, placement with thermals,
the last step of the order of work ([PLAN.md](PLAN.md), decisions 35 to 40).

## Checking, clean-up and reports

| Feature | KRT | HyperRoute today | Missing | Plan item |
|---|---|---|---|---|
| DRC and connectivity | Its own checkers, cross-checked against `kicad-cli`; a route of the exact links KiCad reports open | A clearance verifier and `copper_connected()` in the tests; the harness scores with KiCad's own DRC | Nothing needed for routing; whole-net & independent pad-group scoring is item 50 | `50` |
| Hygiene | Orphan stubs, redundant loops, soft joints, dangling vias, long off-grid segments, pad geometry, mounting holes | `--drop-dangling`; smoothing | Final-copper audit metrics (`16`) and a hygiene pass, mask/silk checks and report (`71`) | `16`, `71` |
| Signal-integrity audits | Impedance against the declared target, a reference plane under each signal, return-via coverage | No | Single-pair inspector (`58`) widened to whole-board impedance, plane and return-via audits (`71`) | `58`, `71` |
| One verdict | `check_complete.py`: done, incomplete, or clean only against lowered floors; an improvement gate that reverts a step that made the board worse | Exit codes 0 and 2; the regression gate in CI | A single designer verdict and step-level improvement gate | `71` |
| Clean-up | One ordered pipeline reconciled against connectivity | Clean-up reroutes each net with vias for fewer vias; pull-tight smoothing | Remaining post-route optimisation (`16`) and gated pipeline (`71`) | `16`, `71` |
| Why a net failed | Blockers named per failed net in a JSON summary; a diagnosis skill | `--explain-unrouted`, per pad, with the nets in the way | Nothing in the engine; changed-connectivity & selected-pad UI in items 52 and 62 (skill: decision K3) | Done (`38`), `52`, `62` |

## Interfaces

| Feature | KRT | HyperRoute today | Missing | Plan item |
|---|---|---|---|---|
| KiCad plugin | One dialog with tabs: Auto, Route, Advanced, Differential, Fanout, Planes, Log, About; settings kept between sessions | The IPC plugin (route, route a selection, re-route moved parts, explain) and the older SWIG plugin | Preview (`63`), pad-open inspector (`62`), and parity tabs with persisted settings (`72`) | `7`, `62`, `63`, `72` |
| Whole board in one command | `autoroute.py`: reads the board and runs planes, fanouts, capacitor moves, pairs and route passes, each graded, the best kept | One command routes the signal nets | Deterministic multi-stage orchestrator once the stages exist | `72` |
| Plans | A routing chain saved as JSON, replayed headless or loaded in the plugin | No | Declarative JSON routing plans replayed from CLI or plugin | `72` |
| Agent skills | Eleven Claude Code skills: placement, routing plans, power nets, high-speed nets, pairs by pin function, stackup, plane mapping, failure diagnosis, board review, stress test, 3D movie | None | A future phase (decision K3) | Future phase (decision K3) |
| Pictures | PNG stills of a board, a power view, movies of a routing run and of a placement, in 2D and 3D | No | A future phase (decision K3; item 47 adds a deterministic SVG floorplan preview) | Future phase (decision K3) |
| A library | Its Python modules documented for use as one: parser, writer, net queries, impedance | A C++ library (`kr_core`) with no documented API | Not asked for | Not asked for |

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
| K4 | Turn the list into plan items now, or after the speed and completeness items? | "after". The original list was deferred. Items **55–60** schedule the researched escape and differential-pair work, and Step K3 (2026-12-13) turned the remaining parity list into costed plan items **65–72** in [PLAN.md](PLAN.md#phase-n-added-on-2026-12-13-krt-feature-parity-decision-k4); "speed on the PC" (plan decision 27), the completeness items and v0.2 still come first, and placement (decision 40) stays last |

What K1 leaves open, for the items that build it (items **56** and **65**): the writer must leave everything it does not
understand in a board file as it found it; KiCad's file format changes between releases (KRT's
parser page lists versions 6 to 10 and its differences between 9 and 10; `bench/corpus/krt/`
already contains schema versions `20211014`, `20241229` and `20260206`); and the IPC plugin
today exports a DSN, so it either keeps doing so or moves to the new reader.

## Costed parity sequence in `PLAN.md` (Step K3, 2026-12-13)

The original 12-step parity sequence is now mapped to numbered plan items in [PLAN.md](PLAN.md),
scheduled in steps 8 and 9 of the order of work (after speed, completeness and v0.2, and before
placement with thermals per decisions 27, 34 and 40). Each item's scope, representative boards,
cost estimate and **Done when** are in [Phase M](PLAN.md#phase-m-routing-research-and-validation)
and [Phase N](PLAN.md#phase-n-added-on-2026-12-13-krt-feature-parity-decision-k4):

1. **Native `.kicad_pcb` / `.kicad_pro` / `.kicad_dru` I/O (decision K1):** item **56** (pair and
   stackup intent first), then item **65** (full native board I/O: tracks, vias, zones, rules,
   keepouts, mask openings, user layers, locks, groups, net patterns).
2. **Differential pairs:** items **56–60** (pair intent, coupled routing and paired vias, delay and
   signed skew reporting, offline meander validation, local skew tuning). Tested on
   `lvds_converter_dualclk` and the `qfn_*` boards of `bench/corpus/krt`.
3. **Partial-span vias:** item **66** (blind, buried and micro-via spans, via-in-pad, drill-pair and
   backdrill rules; directly targets BGA interior access behind K1's 633 BGA `boxed-in` opens on
   `haasoscope_pro_max_test`, `ulx3s`, `orangecrab_ext_pll` and `glasgow_revC`).
4. **Full custom rules, keepouts and disclosed recovery ladder:** item **67** (KiCad `.kicad_dru`
   precedence, rule areas, per-layer rules and costs, per-net layer restrictions, exact-shape
   solder-mask openings, user-layer keepouts, `--keep-away`, Kelvin sense star points, opt-in
   disclosed fab-floor escalation and finer-grid local retry; directly targets K1's 199
   grid/pad-clearance `no-terminal` opens, 80 `fine-pitch` opens and 3 copper-graphic opens).
5. **Pours, planes and stitching:** item **17** widened natively by item **68** (creating KiCad
   zones and split planes, welding pads, thermal-spoke checks, island repair, plane-pair stitching
   lattices, edge fences, thermal via arrays, ground return vias, and tapered wide power tracks;
   directly targets K1's 249 power/ground-rail opens across six multi-layer boards plus the demo
   pours).
6. **Single-ended and bus/group length and delay matching:** item **69** (net patterns, KiCad 10
   tuning profiles, `auto` DDR2–DDR5 / LPDDR4/5 grouping, via barrel + pad-to-die delay,
   cross-series-component chains, multi-run 45° meanders and matched-net protection; mapped to
   `fb_t2q_*`, `haasoscope_pro_max_test` and `orangecrab_ext_pll`).
7. **Dense BGA/QFN escape parity, bus corridors and guide polylines:** item **55** widened by item
   **70** (full BGA dog-bone/channel/under-pad/staggered/rotated escapes, QFN 45° fans and
   under-pad escapes, endpoint-clustered middle-out `--bus` corridors, user-layer guide polylines,
   and Hungarian-method interchangeable pin/target swaps written natively with an ECO report;
   directly targets K1's 633 BGA `boxed-in` opens and 54 `fb_t2q_*` congestion opens).
8. **Post-route electrical, manufacturing and hygiene audits, impedance solver and teardrops:**
   item **16** and item **58** widened by item **71** (stackup microstrip/stripline/coplanar
   impedance solver, whole-board impedance / reference-plane / return-via audits, hygiene pass and
   report for stubs/loops/acute acid traps/soft joints/mask/silk, `--add-teardrops`, single
   designer verdict and step-level improvement gate).
9. **Whole-board orchestrator, declarative JSON plans and IPC plugin parity tabs:** item **72**
   (multi-stage headless pipeline, replayable JSON routing plans, and IPC plugin tabs with
   persisted settings).
10. **Later phases (decisions K2 and K3):** placement with thermals (items **42–49** and **61**,
    including moving decoupling capacitors off fanout vias), agent skills, and 2D/3D renders and
    movies.

## Overlap with TopoR's 15 numbered gaps (decision 41)

Step K3 also cross-checked [TOPOR_COMPARISON.md](TOPOR_COMPARISON.md)'s 15 numbered gaps against
this parity plan so Lee can decide whether any non-KRT TopoR gap should become an item
([PLAN.md](PLAN.md#3-decisions-for-lee), decision 41):

- **Covered by existing and KRT parity items (8 gaps):** gap 2 (differential pairs: items 56–60,
  69), gap 3 (octilinear delay/length matching: items 58–60, 69), gap 4 (blind/buried/in-pad vias:
  item 66), gap 5 (BGA escape: items 15, 55, 70), gap 6 (router-created pours: items 17, 68),
  gap 10 (PCB pin swapping + ECO: item 70 via 65), gap 11 (layers allowed per net: item 67), and
  gap 14 (teardrops, channel neck-down, per-layer widths, region rules: items 67, 71).
- **Partially covered, scope question for Lee (2 gaps):** gap 8 (item 16 slides parallel segments
  apart; ask whether a full board-wide nominal-vs-minimum clearance/width model is wanted) and
  gap 15 (placement is items 42–49 and 61, and incremental re-route is items 6–7; ask whether
  elastic post-route part nudging on a routed board is wanted).
- **Distinct candidates for Lee to promote or decline (5 gaps, plus gate/schematic ECO from gap
  10):** gap 1 (any-angle and arc geometry, plus arbitrary-angle serpentines from gap 3), gap 7
  (Pareto / convex-hull choice of multiple variants by via price), gap 9 (flexible fixing: keep
  topology while copper moves), gap 12 (complete illegal draft with violations marked, which
  conflicts with the zero-new-DRC standing gate), and gap 13 (single-layer boards with automatic
  jumpers). None becomes a plan item until Lee says so.
