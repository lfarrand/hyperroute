# Roadmap

## Done: v0.1, correct CPU baseline
- Clean-room DSN reader and SES writer; KiCad 10 round trip verified.
- Grid router with negotiated congestion, through vias and exact clearance enforcement.
- Exact verifier; zero new KiCad DRC violations on the demo set.
- KiCad harness and benchmark runner; about 95% unit-test line coverage.

## Next: quality
1. ~~Neck-down at pads~~ (done: `--neckdown-um`).
2. ~~Planes and pours~~ (first step done: `--skip-net`, and `--keep-pours` in the harness).
   Next: drop a via or a short stub to the pour for pads it doesn't reach.
3. ~~Per-connection rip-up instead of whole nets in the endgame~~ (done).
4. ~~Wire keepouts that still allow vias~~ (done). KiCad's DSN export still writes every rule
   area as a full `keepout`; teaching the harness to emit `wire_keepout`/`via_keepout` from
   the rule area's flags is a follow-up.
5. Post-route clean-up: ~~removing redundant vias~~ (done: clean-up pass); pull-tight and 45°
   smoothing next.

## Next: speed (the goal of the project)
1. ~~Profile and tighten the A* inner loop~~ (done: via-legality cache, single-cell fast
   paths, reused heap; interf_u 42 s → 26 s with byte-identical output).
2. ~~Route independent nets in parallel~~ (done: deterministic batches of disjoint windows).
   Next: run the endgame in parallel too, and choose batches by congestion rather than order.
3. Then GPU: the CPU router is the reference to beat. Candidate first kernel is wavefront
   expansion within a window (see `docs/research/grok-handover`), on Vulkan or wgpu so one
   kernel covers the AMD card on Windows and Apple Silicon.
4. Benchmark against Freerouting (`bench.py` supports it: pass the jar as a second `--router`)
   and OrthoRoute, on the same boards with the same DRC scoring. Results still to be collected.

## Later
Blind, buried and micro vias (partial-span padstacks); differential pairs; length matching;
a KiCad plugin that runs the round trip from inside the PCB editor.
