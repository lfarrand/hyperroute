# HyperRoute roadmap

## Done: v0.1, correct CPU baseline
- Clean-room DSN reader and SES writer; KiCad 10 round trip verified.
- Grid router with negotiated congestion, through vias and exact clearance enforcement.
- Exact verifier; zero new KiCad DRC violations on the demo set.
- KiCad harness and benchmark runner; about 95% unit-test line coverage.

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
   (`tools/other_routers.py update` + `bench.py --others` + `tools/bench_history.py record`).

## Checked, nothing to do
- Per-layer widths and clearances: KiCad 10's DSN export writes none (only class width and
  clearance, plus `smd_smd` pad-to-pad clearances, which the reader already handles), so
  supporting Specctra `layer_rule`s would not help KiCad users. Custom `.kicad_dru` rules
  aren't exported either; the harness passes the project's board-wide minimums.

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
