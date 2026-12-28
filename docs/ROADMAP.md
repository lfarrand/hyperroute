# HyperRoute roadmap

**The order of future work is in [PLAN.md](PLAN.md)** (numbered items, re-planned 2026-11-18 and re-assessed 2026-11-19: 20 open, 21 to 26 added).
This page records what was built and why. Where a "Next" list below disagrees with the plan, the
plan is right: speed and incremental routing now come before the remaining completion work.

## Track width and clearance (item 499, 26 December 2026)

A [route stage](USER_GUIDE.md#track-widths-and-clearances) can use a nominal value above each minimum.
This lets a track cross a narrow channel and return to its nominal width.
The plan report identifies each section below target.

## Topology lock (item 500, 26 December 2026)

The [native board API](USER_GUIDE.md#move-one-bend-with-a-topology-lock) can move one bend to increase clearance.
It keeps the path on the same side of each obstacle. KiCad locks stay rigid.

## Mask and paste openings (item 446, 26 December 2026)

The [aperture check](USER_GUIDE.md#check-mask-and-paste-openings) compares each face of the board with the actual KiCad plots.
It can find a change in shape when the pad center stays in the same position.

## Differential pair names (item 447, 26 December 2026)

The [pair check](USER_GUIDE.md#check-differential-pair-names) reports differences between HyperRoute and KiCad.
KiCad can omit the gap check for a pair that HyperRoute accepts. The check preserves the original names and pair intent.

## Schematic viewer (item 419, 26 December 2026)

The [desktop viewer](USER_GUIDE.md#view-a-schematic) shows each use of a child sheet in the tree.
The full sheet path identifies the instance. The viewer keeps a separate view for each path.

## Local PCB workspace (items 415 and 416, 26 December 2026)

The [desktop workspace](USER_GUIDE.md#edit-a-local-board) shows the board and its layers beside the document tools.
The inspector and the board property controls use the same undo history. Item 417 will supply the upper 3D view.

## Copper density and layer symmetry (item 269, 25 December 2026)

The [board audit](USER_GUIDE.md#review-copper-density-and-layer-symmetry) shows each copper layer after a zone refill.
It compares opposite cells, layer totals and dielectric gaps. Use these results for review only.

## KiCad 10 custom rules (item 374)

The placement loop and cross-format router use the native rule engine. The engine
recognizes board layer names, separates via kinds and checks the minimum via drill.
See [the user guide](USER_GUIDE.md#custom-rules-in-a-native-job) for unsupported conditions
and checks that still need KiCad.

## Done: v0.1, correct CPU baseline
- Clean-room DSN reader and SES writer; KiCad 10 round trip verified.
- Grid router with negotiated congestion, through vias and exact clearance enforcement.
- Exact verifier; zero new KiCad DRC violations on the demo set.
- KiCad harness and benchmark runner; about 95% unit-test line coverage.

## Floorplan signals

Item 349 added pin groups and bus counts to the input floorplan.
The report keeps the groups that do not fit in the picture.
The placer does not use the angles or crossings to move parts.

Item 464 added [row guides](USER_GUIDE.md#check-a-row-of-parts) to the floorplan.
The check measures the body of each part against its slot. A named vacancy keeps its pitch.

## Connector placement

Item 103 added edge selection from block regions and outward rotation from the
footprint body and pad bounds. The floorplan can override both decisions.
The placement report records the selected edge and the reason for the turn.

## Compare board revisions

Item 109 added `--board-facts FILE` for Git. It groups copper by net name.
A change to the order of board items leaves the summary unchanged.

## Layout reuse for board revisions

Item 101 added an optional placement command for board revisions.
It keeps legal poses or moves the new placement toward the old layout.
Items 46 and 61 still use reference-free placement for evaluation.

## Next: quality
1. ~~Neck-down at pads~~ (done: `--neckdown-um`).
2. ~~Planes and pours~~ (done: `--skip-net`, `--keep-pours` in the harness, and plane fan-out
   for pads off the pour layer). Next: keep room for thermal spokes around pour-net pads on
   the pour layer, and route pads that tracks cut off from the pour.
3. ~~Per-connection rip-up instead of whole nets in the endgame~~ (done).
4. ~~Wire keepouts that still allow vias~~ (done, and the harness now writes track-only and
   via-only rule areas as `wire_keepout`/`via_keepout` instead of KiCad's full `keepout`).
5. ~~Post-route clean-up~~ (done: a via-removing reroute pass, and pull-tight with 45° doglegs).

## Next: speed (the goal of the project)
1. ~~Profile and tighten the A* inner loop~~ (done: via-legality cache, single-cell fast
   paths, reused heap; interf_u 42 s → 26 s with byte-identical output).
2. ~~Route independent nets in parallel~~ (done: deterministic batches of disjoint windows).
   Next: run the endgame in parallel too, and choose batches by congestion rather than order.
3. ~~Profile the 4-layer boards~~ (done: about 88% of video's time was A*, in a few dozen
   searches that flood large windows) and ~~coarse-grid corridors~~ (done: video's first pass
   2.5x faster). Next: run the endgame in parallel, and order and batch nets by congestion.
4. Then GPU: the CPU router is the reference to beat. Candidate first kernel is wavefront
   expansion within a window (see `docs/research/grok-handover`), on Vulkan or wgpu so one
   kernel covers the AMD card on Windows and Apple Silicon.
5. ~~Benchmark against other autorouters~~ (done: Freerouting, fastroute, AutoRoute and KiCad
   Routing Tools, each at its latest version, recorded as the baseline in
   [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md); see [BENCHMARKS.md](BENCHMARKS.md)).
   hyperroute is the only one with zero new DRC violations, and the fastest to finish
   coldfire, but Freerouting and fastroute complete interf_u cleanly (200 vs 188), and
   fastroute routes more of video (1458 vs 1351, with track-width violations). Next: close those gaps without giving up DRC-clean output,
   and benchmark each routing change against the latest of the others
   (2026-11-19, record 0013: pcb-routing joined the comparison, and it too leaves no new DRC
   violation on the six boards it finishes, routing interf_u 200/200; "the only one" above is
   as found on 2026-11-17)
   (`tools/other_routers.py update` + `bench.py --others` + `tools/bench_history.py record`).

## Next: close the gaps to the other routers (planned 2026-11-17)
1. ~~Failure diagnostics~~ (done: `--explain-unrouted` names, per unrouted pad, the nets on its
   least-conflicting path, the congestion there and the stage that lost it). Used on interf_u,
   it found two things: a legal 84 mm detour the no-sharing second chance couldn't see (now a
   penalised whole-board pass), and our 10 µm margin between our own tracks, which Freerouting's
   clean route undercuts 142 times (now `--routed-margin-um`, 1 µm). Rip-up repair moves the nets
   in the way. interf_u 188 → 193 and StickHub 215 → 224 (of 226), still DRC-clean; video
   1351 → 1343 and coldfire 2x slower are the costs.
   **Not reached:** interf_u 200/200. The 7 left are on the PGA (U9) and the bus connector;
   each needs 2-7 nets moved at once, and deeper repair (depth 3, 6 blockers) found nothing.
   That points at negotiation quality around the PGA rather than the endgame.
2. ~~Benchmark regression gate in CI~~ (done: five demo boards on every push and PR, failing
   on fewer routed connections, any new DRC violation, A* expansions over 5% above the
   baseline, wall time over 1.5x, or any difference between runs and thread counts; see
   [BENCHMARKS.md](BENCHMARKS.md#the-regression-gate)). The `--explain-unrouted` blocker
   search now also allows for the diagnosed net's own clearance zone.
3. ~~Escape planner for fine-pitch parts~~ (done, opt-in: `--escape-planner`). Every pin of a
   fine-pitch part gets a reserved stub and via (straight or dog-leg, alternately outward and
   inward, most constrained pins first), kept only where a connection uses it. KiCad's count,
   0 new DRC: coldfire 514 → 529/534, video 1343 → 1362/1458; StickHub, interf_u and the rest
   unchanged (StickHub's QFN takes too few escapes to be planned). The cost is vias (coldfire
   273 → 406, video 705 → 1005) and, on video, time (913 → 1872 s; coldfire gets faster,
   300 → 207 s), so it is off by default.
   **Not reached:** coldfire 534/534 (5 left). The pins left are ones whose escape exists but whose way
   out on the inner layers is taken: at 0.5 mm pitch a 0.6 mm via every other pin leaves no
   room for a track between vias. Smaller vias (where the fab allows) or negotiation that knows
   about escapes (item 4) are the next levers. interf_u's PGA is 0.1-inch pitch, so the planner
   doesn't apply there.
4. Endgame and repair in parallel, nets batched by congestion: video under 300 s.
5. video to full completion. 6. Post-route via minimisation. 7. Own boards and rule fidelity
   (re-planned as the next item after the gate; part 1 done: custom `.kicad_dru` clearance and
   width minimums reach the router as floors, a rule-fidelity corpus of demo variants with
   POWER-width and 1.5 mm HV-clearance rules is in the CI gate, and the gate fails a net routed
   without its class width. Still to do: Lee's own boards as a second corpus).
8. Incremental routing and the plugin in the GUI. 9. GPU spike with a go/no-go. 10. v0.2.

## Done under the 20-item plan
- **Item 1, the dense-negotiation branch (2026-11-18).** A penalised whole-board search can
  find a path clean by its own vertices that still sits inside a wider net's clearance; the
  cells near that net's conflicting vertices are barred and the search runs again (at most 6
  times). Incomplete nets get the penalised passes once more after clean-up. interf_u 193 → 194
  (/PROG-), 15% more expansions there; the other boards route the same. `--explain-unrouted`
  now checks that direction too and names such a net (`reverse_cells`). The negotiation
  tuning flags (`--pres-growth`, `--hist-increment`, `--astar-weight`) are documented; the
  sweep found no better setting for any of them.
- **Item 2, checks that nothing performed (2026-11-18).** The options are checked against the usage
  text and the README, the version is written once and a release tag must match it, three golden
  sessions must hash the same on Linux, Windows and macOS (they do), the plugin's live flow and a
  Python coverage floor run in the KiCad job, coldfire with the escape planner is gated weekly, and
  MSVC warnings are errors. Each check was seen to fail on a deliberately broken build.
- **Item 4, `router.cpp` split (2026-11-18).** The 3,700-line router is one class declared in
  `src/router_internal.hpp`, with its threading rules, and defined over eight files by stage: the
  run and diagnostics, grid, search, negotiation, endgame, repair, escape planner and clean-up.
  Sessions and work counts are byte-identical on all 8 demos, and the time is unchanged.
- **Item 6, incremental routing (2026-11-19).** Existing copper joins the pads it touches: those
  connections count as routed, a new connection may end on an existing track part-way, and
  `--only-nets`, `--only-parts`, `--reroute-nets` and `--drop-dangling` choose what is routed and
  removed. Moving one part on coldfire and re-routing takes 0.8 s instead of 380 s, with no new
  DRC violation and nothing else changed. Boards without tracks route exactly as before.
- **Item 8, A* memory layout and open list (2026-11-19).** A radix-heap open list on 64-bit keys,
  each node's search state in one 32-byte record, and division-free decoding. Output is
  byte-identical; single-threaded interf_u is 1.31x faster and video 1.25x, short of the plan's
  1.8x (why is in the plan). With two threads the 8 demos take 887 s instead of 1468 s.
- **Item 21, checks that nothing performed, second round (2026-11-19).** The libFuzzer harness is
  built and run in CI, and on its first run found that one existing track far from the board made
  the pull-tight index ask for gigabytes; every bucket table is now bounded by one function. The
  release build can be tried without publishing, and each of its six zips is checked for its own
  contents and a working binary. The weekly gates also run on pull requests that touch their
  source. The one test that waited for the clock no longer does (`cancel_poll_ms`). The briefs
  test checks the required checks, the architecture page's file list and the research archive's
  table against the repository.
- **Item 26, a gate on all 8 demos (2026-11-19).** `full-gate.yml` routes every KiCad demo at
  default settings and holds it to `FULL_BASELINES`: weekly, by hand, and on a pull request that
  edits the baselines. 13 to 17 minutes on a GitHub runner. Until now nothing gated default
  coldfire, video or multichannel. A release needs a green run at the commit being tagged.
- **Item 7, a plugin on KiCad's IPC API (2026-11-19, in progress).** `kicad_plugin/hyperroute_ipc`,
  beside the SWIG plugin: Route unrouted, Route selected nets, Re-route selected parts, Explain
  unrouted. The result is one commit (one undo), read from the session without `pcbnew`
  (`tools/session_copper.py`); the DSN export still goes through `pcbnew`, in a helper process,
  because KiCad 10's API cannot export. Run against a real KiCad 10.0.8 PCB editor with no
  screen, in CI (`tools/ipc_headless_check.py`). Not yet used in KiCad's window by a person, nor
  on Windows: that check on the PC is what keeps the item open.
- **Item 25, corpus tooling and a synthetic stand-in (2026-11-19).** `tools/bench.py --boards`
  routes a folder of KiCad projects with their own rules, `tools/corpus.py` writes its manifest,
  and `tools/bench_history.py record --series` keeps it apart from the demos. The rule corpus
  no longer puts its high-voltage class on fine-pitch pins, which did not make StickHub-rules
  fast (193 s against 248 s). A synthetic stand-in made from the demos is recorded
  as the series `synthetic-hv`: 0 new DRC on all of them. It is not evidence about real boards.
  Since 2026-11-20 it has 19 boards: an HV clearance step is made only where a net has that much
  copper gap, its sources are pinned by hash, and `bench.py` can explain what is left unrouted
  and reads each result against the board's own routing.

- **Item 38, benchmark gap reporting (2026-11-23).** Explained runs classify KiCad open connections,
  retain unmatched evidence from both KiCad and the router, and record the per-board counts.
  PC record `pc/0007` accounts for all eight demos.

## Checked, nothing to do
- Per-layer widths and clearances: KiCad 10's DSN export writes none (only class width and
  clearance, plus `smd_smd` pad-to-pad clearances, which the reader already handles), so
  supporting Specctra `layer_rule`s would not help KiCad users. Custom `.kicad_dru` rules
  aren't exported either: the harness and plugin now translate the clearance and track-width
  minimums they can into rule floors (item 7 below).

## Next: escape routing
coldfire's 24 remaining misses are all on one LQFP-100 (0.5 mm pitch). Negotiation plateaus
at about 74 nets in conflict around it: 80 passes reach 520 of 542 against 516 with 40, and a
cheaper via (`--via-cost 4`) reaches 517. That points at an escape planner: reserved fan-out
stubs (and vias on 4-layer boards) from fine-pitch pads, which other nets can't take, routed
before negotiation.

## Later
Blind, buried and micro vias (partial-span padstacks); differential pairs; length matching;
~~a KiCad plugin that runs the round trip from inside the PCB editor~~ (done:
`kicad_plugin/`, with progress and cancel).
