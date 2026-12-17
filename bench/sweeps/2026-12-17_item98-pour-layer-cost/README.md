# Item 98. Track cost on inner layers with copper pours

The reference commit is `8f44be78`. Use KiCad 10.0.9 and ordinary pages on Lee's PC.
The PC is in use. These checks give no speed result.

## Checks

1. Compare the default session with the reference session for each of the 8 demos and 21 KRT boards.
2. Compare the connection counts and the new DRC violations with and without `--pour-layer-cost`.
3. Keep the same input, project rules and manual layer costs for each pair.
4. Check the input for pours. If the harness removes them, identify that run as a check of the inactive option.
5. Use a separate input with pours to check that the cost changes a route.

The route share of a layer is its new track length divided by the total new track length.
The inner share includes all layers between the two outer layers. The lengths exclude vias and fixed copper.
The reference route uses the same board without the automatic cost.

## Input check on 17 December 2026

[The input data](inputs.json) give separate results for the stripped DSN and the original KiCad board.
The DSN body and session hashes agree with the [16 December ledger](../2026-12-16_open-connection-ledger/README.md) on all 29 boards.
The DSN hash omits the first line because it contains the export path.
I used `session_copper.session_items` and the session resolution to calculate the reference track lengths in millimeters.
Each total agrees with the previous KiCad length within 0.2 mm.
The `ledger_*` fields describe those previous sessions only.

The stripped DSNs have no pours. I used `pour_cover` at `fcb89a6f` with the original KiCad zones and the same board outlines.
Only two boards have an inner layer with at least 80% cover.

| Board | In1.Cu cover | In2.Cu cover |
|---|---:|---:|
| kit-dev-coldfire-xilinx_5213 | 94.03% | 95.26% |
| video | 95.60% | 93.92% |

These input checks give no result for a new route or a new DRC check.
