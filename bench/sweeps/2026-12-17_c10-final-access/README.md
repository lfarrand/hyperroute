# Item 41, Step C10 — access after via reduction

The [demo ledger](../2026-12-16_open-connection-ledger/README.md#the-32-open-demo-connections)
has 25 fine-pitch opens and three more with no blocker on fine-pitch pads.
All 28 have a path when crossing other nets is allowed. None is evidence of
physical impossibility.

On `video`, the [phase report](../2026-12-16_open-connection-ledger/bench_demos.json)
shows why a clean path in the final explanation merits another look. The last
search for missing connections ran **before** via reduction. It used 7,772,038
expansions after repair had been denied all work. Via-pair removal then removed
14 vias, layer-change rerouting removed 106 more on 41 nets, and pull-tight
straightened 1,187 wires. The explanation saw different copper.

Four probes isolate a test for this gap in the order of work. The ledger's
rows 13, 14 and 32 have no reported blocker. Row 18 (`/TVG1` at U10-73) has a
reported `+5V` blocker but closes on resume without moving that net. A resume
closes 13, 18 and 32 together. Row 14 closes separately. Test whether the
router can reach those pads on the changed grid before smoothing, without
moving any other net, borrowing work from another board or relying on
`--explain-unrouted`.
