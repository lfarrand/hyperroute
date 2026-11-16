# Roadmap

## Done: v0.1, correct CPU baseline
- Clean-room DSN reader and SES writer; KiCad 10 round trip verified.
- Grid router with negotiated congestion, through vias and exact clearance enforcement.
- Exact verifier; zero new KiCad DRC violations on the demo set.
- KiCad harness and benchmark runner; about 95% unit-test line coverage.

## Next: quality
1. **Neck-down at pads**: route the class width but narrow it near pads too small for it.
   Unblocks power nets on fine-pitch parts (kit-dev-coldfire +3.3V).
2. **Planes and pours**: let nets that a pour will connect (GND/power) skip routing or route
   only stubs, then refill zones in the harness.
3. Per-connection rip-up instead of whole nets in the endgame.
4. ~~Wire keepouts that still allow vias~~ (done). KiCad's DSN export still writes every rule
   area as a full `keepout`; teaching the harness to emit `wire_keepout`/`via_keepout` from
   the rule area's flags is a follow-up.
5. Post-route clean-up: pull-tight and 45° smoothing, removing redundant vias.

## Next: speed (the goal of the project)
1. ~~Profile and tighten the A* inner loop~~ (done: via-legality cache, single-cell fast
   paths, reused heap; interf_u 42 s → 26 s with byte-identical output).
2. ~~Route independent nets in parallel~~ (done: deterministic batches of disjoint windows).
   Next: run the endgame in parallel too, and choose batches by congestion rather than order.
3. Then GPU: the CPU router is the reference to beat. Candidate first kernel is wavefront
   expansion within a window (see `docs/research/grok-handover`), on Vulkan or wgpu so one
   kernel covers the AMD card on Windows and Apple Silicon.
4. Benchmark against Freerouting and OrthoRoute on the same boards with the same DRC scoring.

## Later
Blind, buried and micro vias (partial-span padstacks); differential pairs; length matching;
a KiCad plugin that runs the round trip from inside the PCB editor.
