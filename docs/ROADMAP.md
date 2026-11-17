# Roadmap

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
5. Benchmark against Freerouting (`bench.py` supports it: pass the jar as a second `--router`)
   and OrthoRoute, on the same boards with the same DRC scoring. Results still to be collected:
   [FREEROUTING.md](FREEROUTING.md) has the steps to run it locally.

## Later
Blind, buried and micro vias (partial-span padstacks); differential pairs; length matching;
~~a KiCad plugin that runs the round trip from inside the PCB editor~~ (done:
`kicad_plugin/`, with progress and cancel).
