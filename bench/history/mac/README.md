# `mac` benchmark history series

This folder holds benchmark records measured on Apple Silicon hosts under the [Apple hardware timing protocol](../../../docs/BENCHMARKS.md#apple-hardware-timing-protocol) (plan item 296).

- Record runs with `tools/bench_history.py record RESULTS.json --series mac ...` using KiCad's bundled Python on macOS.
- Never compare seconds in this series with `bench/history/pc/` or cloud records.
- Verify byte-identical `.ses` SHA-256 hashes and expansion counts against the PC baseline.

## M5 Max records for 26 December 2026

Records 0001 to 0003 cover the eight demos. Records 0004 to 0006 cover all 21 KRT boards.
The first KRT block exceeded the spread limit on four boards. The records use a separate
warm-up and three complete KRT passes. All ten boards with a median above 5 s passed
the 3% limit in the recorded blocks. The [sweep report](../../sweeps/2026-12-25_item296-mac-m5max/README.md)
includes both KRT blocks, full session hashes and the Metal comparison.
