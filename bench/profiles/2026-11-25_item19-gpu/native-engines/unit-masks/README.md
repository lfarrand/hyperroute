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

## Full video scan opportunity

An untimed M4 Pro diagnostic counted the scalar work that remained after the existing square shortcuts on the whole board. It reconstructed the unit-cost predicate from the live inputs for eligible scans that returned at unit cost. It counted the original visits up to early return. All 1,182 builds matched the independent demand trace for requests, scans and eligible unit returns. The canonical session and every non-time routing counter matched scalar. [Diagnostic](scan_opportunity.py) · [Per-build records, scan-length histogram, session, report and pins](m4-whole-video.zip)

Of 33,147,822 scans, 24,746,663 could return unit cost from a current mask. Those scans accounted for 47,852,253 of 180,500,756 original cell visits (26.51%). Within the certified scans, 20,719,211 already returned on their first cell (83.73%). Testing the first cell before a mask lookup would leave at most 23,105,590 further visits to remove. The cost of refreshing masks and intersecting them with routing restrictions is outside this opportunity count.

## Certifying an impassable square

Two more masks flag static track prohibitions and occupied cells. The CPU includes terminal exceptions to the static rule, excludes occupied cells during hard routing, and applies the window, corridor and forbid mask. If no candidate cell remains, the square price is positive infinity. Negotiated routing allows occupied cells and cannot discard them on occupancy alone.

The paired Metal kernel and the independent host model certified 2,935 of 3,507 impassable requests on the six captures. Combined with the 15,559 unit-cost requests, the GPU fields certified 18,494 of 21,108 square prices (87.62%). Every returned price matched the saved scalar bits. The remaining 2,614 requests require the ordinary calculation under these predicates. These counts assume the GPU has current inputs and all outputs are available. [Metal device rows and binary pins](m4-paired-replay.txt) · [Scalar test](blocked.py) · [Counts by build](blocked-replay.json)

A second whole-video diagnostic tested the impassable predicate after the existing shortcuts. It could prove that 4,154,806 of 6,019,229 eligible scans returning infinity had no usable cell. These scans visited 66,381,387 cells. Together with the disjoint unit-cost scans above, perfect current masks could remove at most 114,233,640 of the 180,500,756 visits (63.29%). The full original route, 1,182 per-build scan counts and scalar work matched again. This percentage applies to cell visits within one coarse track callback. [Impassable diagnostic](blocked_scans.py) · [Per-build evidence and route](m4-blocked-video.zip)

The first integrated candidate targets impassable squares. It builds one 16-bit static prohibition mask per square and layer in a single board-wide pass. The M5 Max GPU arm builds it with Metal. The CPU arm constructs the same mask while scanning the static grid. The CPU maintains a second mask as hard occupancy crosses zero during stamping and rip-up. Both arms can then perform the lookup without waiting for a GPU dispatch. A full-square rejection is valid for any clipped subset. When a square contains a terminal, the candidate ignores the static mask and can still use the hard-occupancy mask. The simpler lookup deliberately leaves corridor-only, forbid-only and partial-square rejections to the existing scan. The audit compares every static bit and runs the original scalar scan for every predicted live rejection. [Private source preparation](integrate.py) · [Metal board-wide kernel](board_masks.mm)

The M5 Max integration audit checked 4,035,796 live rejections on video across all 1,182 coarse builds. Every original scalar scan returned infinity. That captures 97.14% of the 4,154,806 opportunities identified with the more detailed predicate. It also checked 4,269 rejections on StickHub. Ecc83-pp did not enter the coarse callback. Both audit and optimized builds matched all three independent scalar routes and every non-time work counter. The optimized video kept 715,034,267 expansions and 1,347/1,458 connections. [Six complete Metal routes, audit log, binary identities and input metadata](m5-integrated-checks.zip)

On StudyPC, [after-live.ps1](after-live.ps1) waits for seven checked live-square observations before building the two board-mask routers in private directories. The separate [HIP kernel](board_masks.hip) builds the static field on the RX 9070 XT and the host resolves its entry point beside the selected executable. Both timing arms use the November 26 installed native pricing module and matching app-local ROCm runtime. The three audit and three optimized verification routes precede the interleaved comparison.

In the M5 Max three-board screen, the 4,035,796 certified track rejections on video translated into overlapping full-route timing ranges. Metal took 99.117 s [98.834–99.202] with the control and 99.176 s [99.092–99.305] with board masks. CPU medians were 99.490 and 99.523 s. All 36 routes matched the scalar reference. KiCad imports of the three release candidates matched the paired scalar imports for copper, connectivity and DRC. [All board and phase ranges](m5-max-timings.md) · [KiCad measurements](m5-max-three-imports.json)

## Coarse via squares on the full video route

A separate M4 Pro diagnostic exercised all 1,182 coarse builds and retained the original via scans and cache writes. It checked whether the existing immutable via-owner field admitted this net anywhere in each aligned four-by-four square, including the cells outside a clipped query. Where the field ruled out every cell, the original destination-layer scan always returned infinity. The route retained scalar copper, 715,034,267 expansions, 37,011 searches and every non-time work counter. [Diagnostic and record layout](via_square_demand.py) · [Complete route, 1,182 records, totals and reference](m4-via-square-demand.zip)

| Owner field rejection | Full scans | Original cell visits | Calls to via_check | Fresh cache entries | Scans with zero fresh entries | Visits in those scans |
|---|---:|---:|---:|---:|---:|---:|
| No net permitted anywhere | 2,173,990 | 34,726,212 | 25,397,888 | 11,998,117 | 1,280,993 | 20,467,430 |
| Owners present, current net excluded | 4,655,459 | 74,403,480 | 42,579,288 | 16,769,948 | 3,077,458 | 49,186,106 |

Across 36,401,062 requests, 31,278,035 reached the via scan. Those scans visited 444,320,246 cells. Whole-square rejection could account for 109,129,692 visits (24.56%). Of these, 69,653,536 were in scans that left the via cache untouched. On the others, a shortcut must account for the original cache writes to preserve the downstream work counters. The diagnostic tests membership directly at each request. A board-wide GPU reduction could encode permitted owners per square and via class once, then let each CPU lookup reuse the result. These counts bound work within this callback.
