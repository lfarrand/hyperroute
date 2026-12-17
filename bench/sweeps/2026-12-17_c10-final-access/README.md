# Item 41, Step C10 — access after via reduction

The [demo ledger](../2026-12-16_open-connection-ledger/README.md#the-32-open-demo-connections)
shows 25 open connections in the `fine-pitch` group.
Three more fine-pitch pads have no reported blocker.
The diagnostic search found a path for all 28 pads with permission to cross other nets.
These results do not show a physical barrier.

The [phase report](../2026-12-16_open-connection-ledger/bench_demos.json)
shows the order of work on `video`. Repair had no remaining budget.
The last search for missing connections used 7,772,038 expansions **before** via reduction.
The router then removed 14 vias in pairs and 106 more vias on 41 nets.
The `pull-tight` phase changed 1,187 wires.
The diagnostic search used the new copper.

Rows 13, 14 and 32 in the ledger have no reported blocker.
Row 18 (`/TVG1` at U10-73) shows `+5V` as a blocker.
A second run from the saved session closed rows 13, 18 and 32 together.
It did not move `+5V`. A separate run closed row 14.
