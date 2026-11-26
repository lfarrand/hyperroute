# Precomputing exact unit-cost cells

A cell can prove that a coarse track square has the minimum possible cost. For a single-cell track without necking, a cell that allows tracks for every net, has zero occupancy in the current occupancy map, and has zero history costs exactly 1.0 under both hard and negotiated routing. The GPU packs one bit per qualifying cell into a 16-bit mask. The CPU intersects it with the active cells for this window, corridor and forbid set. A nonempty intersection proves the square minimum. An empty intersection leaves the original calculation in charge. This predicate excludes some legal net-specific and terminal cells.

On six saved video builds, the M4 Pro Metal kernel generated masks for 21,108 requested squares. All mask bits agreed with an independent host implementation. The masks certified 15,559 requests (73.71% of all requests and 98.18% of the 15,847 original unit-cost returns). Every certified result equalled the recorded float bits. [Kernel](mask.metal) · [Host verifier](check.mm) · [Device results and hashes](m4-replay.txt) · [Original capture](../coarse-square-replay/README.md)

| Build | Requests | Original cost of 1.0 | Certified by mask |
|---:|---:|---:|---:|
| 161 | 122 | 50 | 39 |
| 530 | 542 | 390 | 373 |
| 540 | 8,266 | 6,082 | 5,992 |
| 560 | 1,926 | 1,309 | 1,296 |
| 1,121 | 8,192 | 6,433 | 6,380 |
| 1,164 | 2,060 | 1,583 | 1,479 |

The kernel reads the saved cell state. Its predicate is independent of the goal, window and net. Reuse between live searches requires the correct occupancy map and a current history and occupancy revision for every bit consumed. Applying a stale positive bit could route through occupied copper. The screen assumes current data and measures coverage. It excludes the cost of keeping that data current and includes requests the CPU can already answer cheaply.

Compile the verifier with `clang++ -O2 -std=c++20 -ffp-contract=off -fobjc-arc -framework Metal -framework Foundation check.mm -o check`. Run it with `./check mask.metal /path/to/captures/build-*.bin`. Sixteen lanes check one square and a group of 128 lanes handles eight squares. Coordinates outside the captured window cannot certify a request because the CPU intersects the result with the active mask.
