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

## M5 Max records after Merge Train 18 on 26 December 2026

Records 0007 to 0009 cover the demos at `7684f177`. Records 0010 to 0012 cover the full KRT repeat.
The [second sweep](../../sweeps/2026-12-26_item296-train18/README.md) includes the first KRT block.
All eight KRT boards over 5 s exceeded 3% in that block. All eight passed on the repeat.
All 324 measured Mac sessions matched the full session hashes in `pc/0038` and `krt-boards/0032`
at the same commit. The expansion counts and net results matched on all 29 boards.
