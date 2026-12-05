# A GPU wavefront that finds complete paths

Each lane expands an active (cell, incoming direction) pair, including layer changes. Within one generation, all lanes read a frozen set of source distances, try lower costs in parallel and queue improved destinations once. Recording the direction keeps a route approaching a bend from the east distinct from one approaching from the south. On convergence the dense-readback variant recovers a path on the host by following exact winning costs, breaking ties by predecessor cell then direction. The input comprises the captured legal movement masks and CPU-rounded steps and bends for each layer. Positive movements make the recovery descend in cost at every step.

All 30 windows are real first-pass fine searches from the KiCad video route. The GPU did the search; the host checked every path's endpoints, directed moves, via permissions, recent-via spacing and binary32 cost against the captured graph. Via-spacing history is checked on recovery. Search state itself retains only the heading, and a candidate failing that final check must be rejected. The CPU reference recomputed the directional graph's minimum independently with Dijkstra's algorithm. [Original windows](../forward-batches/video.zip)

| Apple M5 Max, 30 real windows | All active labels | Priority band of 4 with geometric pruning |
|---|---:|---:|
| Labels expanded | 3,910,684 | 374,350 |
| Largest number expanded in one generation | 11,411 | 2,737 |
| Median peak per window | 6,547 | 800 |
| Paths passing the captured legality and spacing checks | 30 | 30 |
| Paths identical to the production CPU path | 17 | 17 |

The priority band defers entries above the lowest current estimated total cost plus four. Once a goal supplies an upper bound, it drops states whose floored cost plus the minimum remaining Chebyshev distance to the goal bounding box exceeds that bound. Each planar step costs at least one, and each via preserves x/y. Below the guarded upper bound the integers are exactly representable, so each planar move increases the floored cost by at least one. The test refuses unsupported edge costs. The priority estimate only orders deferred work. Both variants produced identical path hashes and minimum cost bits for all 30 windows. [Full frontier](apple-wide.json) · [Priority band and CPU oracle](apple-band4.json)

The band reduced expanded labels by 90.4%. The production CPU A* expanded 14,431 nodes across these same windows. Different search state and more parallel work can still cost more elapsed time. Of the 13 paths that differed from the CPU, four tied its cost bit for bit, eight were cheaper by one to four binary32 units in the last place, and one was cheaper by 0.5 cost units. A different early connection can alter the rest of the board. These are window candidates and have not been substituted into a full route.

Extract the windows outside the checkout and run `python wavefront.py <windows> output.json --band 4 --oracle` with wgpu 0.31.1 and NumPy. Omit `--band` for the full frontier. The CPU replay is built from `forward-batches/cpu.cpp`. On StudyPC, `python timing.py <windows> <cpu-replay-exe> timing.json` measures one warm-up and five seeded, shuffled rounds. GPU timings include upload, search, readback and path recovery. Host-side preparation of window tables is outside the replay timer. The CPU replay times its ordered search after loading the inputs. The current replay submits each original window separately.

## Recovering only the winning path

With `--compact`, a parallel reduction selects the lowest winning (goal, direction) pair. A GPU lane then walks its winning predecessors and returns the path length and cell IDs. On all 190 real windows the path hash and cost bits matched dense readback. Four additional fixtures exercise a charged seed already on the goal, an unreachable goal, tied goals and tied via predecessors. [Boundary cases](check_recovery.py)

| Metal correctness screen | Windows | Same path as production CPU | Minimum cost and spacing checks passed | Dense result bytes | Compact result bytes |
|---|---:|---:|---:|---:|---:|
| First negotiation pass | 30 | 17 | 30 | 68,044,480 | 6,236 |
| Congested negotiation passes 2–3 | 160 | 146 | 160 | 360,949,440 | 46,640 |

The byte counts cover result readback only. Upload, device buffers and a 48-byte control read every 16 generations still cost time. The Radeon replay checks every compact path against dense recovery and measures all of these transfers. [First-pass results](apple-first-compact.json) · [Congested compact results](apple-weighted-compact.json) · [Congested dense results](apple-weighted-dense.json)

The second set includes source charges and per-destination track and via prices. The host rounds the product of each distinct price and step to binary32 before adding the turn cost. Across those 160 windows the GPU expanded 3,444,766 directional labels. Every returned path matched the cost bits from an independent C++ Dijkstra search built from the raw inputs. Its graph retains incoming direction and omits recent-via history. Each recovered path passed a separate history check. Whole-board negotiation and KiCad qualification remain open.

Build `oracle.cpp` with `c++ -O3 -std=c++20 -ffp-contract=off oracle.cpp -o directional-oracle`. Run `python wavefront.py <windows> results.json --band 4 --compact --oracle-exe ./directional-oracle`, then repeat without `--compact` to compare recovered path hashes. The ordered CPU replay also reproduced the production trace, boundary flag and path on all 190 captures. [Weighted input capture procedure](../forward-batches/README.md)

## Skipping redundant arrivals at the same cell

With `--dominance`, each active lane can skip an incoming direction when a competing arrival at that cell covers every legal exit at equal or lower rounded cost. It compares labels from the frozen generation. The rival must have a smaller (cost, direction) pair and must be able to take a via whenever the original arrival can. Both arrivals reach the same destination direction after each compared exit. This argument applies to the captured directional graph. Recent-via spacing still needs the recovered-path check.

| Band of 4, compact result | Expanded without / with dominance | Frontier entries visited without / with dominance | Total generations without / with dominance |
|---|---:|---:|---:|
| 30 first-pass windows | 374,350 / 252,851 | 8,372,457 / 3,042,183 | 1,939 / 1,937 |
| 160 congested windows | 3,444,766 / 2,288,598 | 93,246,249 / 28,648,852 | 13,734 / 13,731 |

All 190 recovered path hashes remained identical to the preceding GPU variant, and all 190 cost bits matched independent Dijkstra. On the congested set the test removed 33.6% of expansions and 69.3% of frontier visits. The number of sequential generations moved by just three. Scanning rival directions and pricing exits has a cost of its own. The Radeon timing driver includes both variants. [First-pass rows](apple-first-dominance.json) · [Congested rows](apple-weighted-dominance.json)

## Keeping deferred labels out of the active queue

The dominance screen still inspected 28.6 million frontier entries across the congested windows. With `--parked --dominance --band 4 --compact`, the GPU holds the current priority band fixed until active work drains. Each label above that band gets one slot in a waiting list. An improved label may re-enter the active queue immediately. On promotion the GPU reads the latest cost and skips a label that already expanded at that cost. A new band starts at the lowest remaining estimated cost plus four. Three additional 32-bit words per directional state hold membership, waiting IDs and the last expanded cost.

| Window set | Visits with dominance | Visits with waiting list | Expanded with waiting list | Generations with waiting list |
|---|---:|---:|---:|---:|
| 30 first-pass | 3,042,183 | 778,463 | 248,189 | 2,054 |
| 160 congested | 28,648,852 | 7,050,563 | 2,280,648 | 14,693 |

Compared with dominance alone, the waiting list removed 75.4% of frontier visits on congested windows and required 7.0% more sequential generations. Every recovered path hash still matched the preceding GPU variant, every cost matched independent directional Dijkstra, and every recovered path passed the captured spacing check. The StudyPC timing screen includes this trade-off. [First-pass rows](apple-first-parked.json) · [Congested rows](apple-weighted-parked.json)

## Accepting the GPU paths during a complete video route

A separate one-worker build at `cf53e5e` offered the first 160 eligible successful searches in negotiation passes 2 and 3 of a current KiCad 10.0.8 video export to the Apple GPU. Each request was captured from the live routing state. The CPU search ran to completion first so both arms charged its actual expansions and kept its boundary flag. A persistent Python process ran the compact directional solver with dominance and the waiting list, checked its cost against independent C++ Dijkstra, then checked endpoints, moves and recent-via spacing. The probe accepted a changed, cycle-free path only after those checks. This setup measures the consequences of changing copper; the file exchange, CPU control and oracle are verification work.

| Complete video, same newly exported DSN | Scalar | GPU paths accepted |
|---|---:|---:|
| KiCad connected / possible | 1,347 / 1,458 | 1,337 / 1,458 |
| New KiCad DRC errors | 0 | 0 |
| Expansions | 715,034,267 | 943,577,116 |
| Fine and coarse search calls reported | 37,011 | 50,677 |
| Track length (mm) | 27,336.7 | 26,769.7 |
| Vias | 707 | 712 |

The GPU proposed the same path in 146 live windows and supplied 14 different paths that were used immediately. All 160 passed the cost and spacing checks. The changed early paths ultimately left ten more connections unrouted, even though each local cost was at least as good. This acceptance rule misses both the routed floor and the identical-session gate on video. [Every decision and GPU path](live-video-decisions.jsonl) · [Exact input and session hashes, complete-route metrics and KiCad checks](live-video-quality.json)

Apply `integrate.py <isolated-source>` here and build the resulting router. Run `python live_candidates.py <directional-oracle> <new-work-directory> <router> --input <absolute-video-dsn> --output video.ses --report video.json --threads 1 --large-pages` with the same project rules as the scalar run. The driver enables the probe and logs each successful window's candidate. Without the driver the probe defaults to normal CPU routing.

## Radeon timing on the first 30 saved windows

Five interleaved rounds after one warm-up on StudyPC timed all 30 windows as a group. Times include upload, dispatch, synchronization and recovery for each window. The input parsing, one-time solver setup and independent path audits were outside the timed interval. The CPU column times the resident C++ replay. The GPU used the Python/wgpu host and the Vulkan driver on the RX 9070 XT.

| Replay mode | Median ms | Range ms |
|---|---:|---:|
| CPU ordered replay | 1.29 | 1.22–1.40 |
| Wide frontier | 226.76 | 209.71–240.60 |
| Four-unit priority band | 283.73 | 254.94–320.83 |
| Band, path-only readback | 310.46 | 287.63–374.80 |
| Band, path-only, dominance pruning | 279.34 | 259.57–370.15 |
| Band, path-only, deferred queue | 280.32 | 261.54–324.51 |

All five GPU modes recovered the same previously checked Metal paths. On this set the wide frontier had the shortest GPU time despite expanding more labels. The gap to CPU replay motivates batching independent windows in one device submission before repeating this candidate-generation screen. [Inputs, path hashes and every round](radeon-timing.json)

## Native HIP batches of independent windows

The C++ HIP probe gives one block to each captured window. A block runs all generations without returning to the host. Its frontier stores each changed cell once, with a mask of the incoming directions that improved. Before relaxation, the block freezes those distances and finds the best goal cost so far. Each lane handles one outgoing direction at one cell. The individual mode offers every candidate to the destination. The grouped mode first chooses the cheapest rounded cost among changed headings at the source, then offers that value once. Those candidates enter the same destination state with the same heading, so retaining their minimum preserves this directional graph's relaxation. A via excludes the prior via heading. Recent-via spacing remains a recovered-path check.

After convergence the device selects the lowest winning goal and walks equal-cost predecessors in cell and direction order. A second kernel packs only recovered cell IDs. The host reads five diagnostic words per window and the packed paths. Each run checks the exact cost bits and SHA-256 of every path against the independently audited compact results for the matching capture. The serial-grouped control submits one block at a time in the same stream. Both batched modes submit the entire set together. Inputs, scratch allocation and initial upload are outside the measured interval. Each trial includes initialization of device state, search, recovery, packing and readback. Captures from different production batches can be present together in this optimistic candidate-generation screen.

Build `batched.hip` with TheRock AMD Clang using `-x hip --offload-arch=gfx1201 -std=c++20 -O3 -ffp-contract=off` and the HIP runtime library. Run `python batched_screen.py batched.exe <first-pass-directory> apple-first-compact.json first.jsonl` and repeat with the congested directory and `apple-weighted-compact.json`. The first round warms all three modes. Five shuffled rounds follow.

### Batching and grouping on StudyPC

Each cell shows milliseconds per resident capture set, median [full range] of five shuffled trials after warm-up. The Radeon recovered the audited path and exact cost bits for all 190 captures in every mode. The PC was available for normal use.

| Video windows | Batched, individual offers | Batched, grouped offers | Serial submissions, grouped offers |
|---|---:|---:|---:|
| [30 first-pass](rx9070xt-batched-first_pass.jsonl.gz) | 18.782 [18.622–19.379] | 14.709 [14.504–15.510] | 273.374 [270.600–304.767] |
| [160 congested](rx9070xt-batched-congested.jsonl.gz) | 52.353 [51.309–58.868] | 39.114 [36.307–39.664] | 2,531.190 [2,499.350–2,594.980] |

### Pruning and parking deferred headings

Run the same harness with `--compare-hops` for the four-way screen below. Reverse multi-source breadth-first search counts the fewest legal directed moves to any goal while ignoring heading and recent-via history. Where all edges cost at least one, unreachable cells can be dropped. For best costs below 2²³, a label can also be dropped if its integer cost floor plus those remaining moves exceeds the best cost. A priority band defers headings more than four cost units above the current minimum.

| Video windows | Grouped | Band | Hop bound | Band and hop bound |
|---|---:|---:|---:|---:|
| [30 first-pass](rx9070xt-hops-first_pass.jsonl.gz) | 14.758 [14.593–16.999] | 162.881 [159.662–233.517] | 17.140 [17.012–20.237] | 25.727 [25.284–30.817] |
| [160 congested](rx9070xt-hops-congested.jsonl.gz) | 37.533 [36.183–37.922] | 306.068 [300.117–311.712] | 38.479 [37.837–39.251] | 93.199 [91.549–98.788] |

Run `--compare-parked` to compare rescanning deferred work with putting its heading mask on a waiting list until the active frontier drains. Each round includes the reverse search for modes that use it.

| Video windows | Grouped baseline | Rescan band and hops | Park band and hops |
|---|---:|---:|---:|
| [30 first-pass](rx9070xt-parked-first_pass.jsonl.gz) | 19.312 [17.604–23.008] | 35.101 [29.842–42.372] | 9.194 [8.257–11.034] |
| [160 congested](rx9070xt-parked-congested.jsonl.gz) | 38.217 [37.882–41.358] | 102.554 [95.214–113.427] | 25.299 [23.471–25.831] |

Parking cut congested cell visits from 38,049,077 to 4,258,149 and offers from 18,082,662 to 16,808,645. The parked median was 34% below grouped search on these 160 windows. All comparisons checked complete recovered paths and cost bits against the same captures. Six boundary fixtures also ran on the Radeon. These resident batches span different routing decisions. A production batch can be smaller, and accepting a different candidate can change later copper and final connectivity.

### How many captured windows could share a submission?

The first-pass capture contains one eligible window per net, giving 23 single-window groups, one pair and one group of five. The congested capture originally stored zero in its batch field. Re-running the CPU capture at `cf53e5e` with a separate batch log reproduced every byte of all 160 files. The canonical session hash was `4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7`, with 37,011 searches, 715,031,871 expansions and 1,347/1,458 connections, matching the original control.

Of the 160 congested requests, 79 ran outside a concurrent net batch. Among the 81 inside a concurrent batch, many were successive requests from the same net. Allowing different nets in a batch to wait for one another's next eligible request yields 158 singleton submissions and one pair (`w-27.bin` and `w-28.bin`). This counts opportunities among the captured requests only. Other work in each net still has to produce its next request. [Per-request batch, net and concurrency flag](../forward-batches/weighted-batches.tsv)

To reproduce the sidecar, apply `forward-batches/weighted_capture.py` and then `forward-batches/weighted_batch_log.py` to an isolated source tree. Use the original [video input and options](../video/README.md) and a fresh capture directory. The batch log columns are sample number, phase, run_batch counter, net ID and concurrency flag. Compare each payload digest with [the qualified weighted captures](apple-weighted-compact.json).

The native screen accepts `--compare-capture-batches` and, for the congested set, `--weighted-batches ../forward-batches/weighted-batches.tsv`. It compares one result readback per window, per captured group and per complete set, using the same parked solver and resident inputs. Requests inside one group run together. The host receives and checks all returned paths before starting the next group. Each row records the separate native submission times and their sum. The Python check between submissions is outside the timer.

On StudyPC the Radeon returned the following times in milliseconds. Each entry gives the median and full range of five measured rounds after one warm-up. The PC was available for normal use. Every round reproduced each captured cost bit, path hash, path length and host-model work count.

| Video windows | One submission per window | At captured group boundaries | All windows in one submission |
|---|---:|---:|---:|
| [30 first-pass](rx9070xt-boundaries-first_pass.jsonl.gz) | 137.770 [134.599–140.386] | 121.979 [117.093–126.888] | 7.330 [7.001–36.662] |
| [160 congested](rx9070xt-boundaries-congested.jsonl.gz) | 994.123 [937.842–998.843] | 991.028 [928.560–1,008.341] | 22.843 [22.194–41.771] |

Returning all congested paths together cut the median by a factor of 43.4 compared with captured groups. The production trace provides only one pair. On that trace the single-window and grouped ranges overlap. This puts the optimization opportunity inside each window, where the GPU can work on many cells while the router waits for a path.

### Parallel work inside a single window

The directed reverse search above computes a tight lower bound but synchronizes after each breadth-first generation. An alternative computes the minimum number of moves to any goal on an open grid. For a particular goal this is the maximum of the row and column differences, plus one if the goal is on another layer. Removing obstacles and direction constraints can only shorten the required trip. The same unit-edge and binary32 guards apply when pruning with either bound.

The HIP version builds per-layer goal counts using parallel row scans and column sums. Then one GPU thread per cell finds its nearest goal by querying squares in that summed-area table. The three kernels batch all windows in the current submission and can use many blocks for a single window. They reuse the idle queue buffer. The following host check counts the work in the subsequent parked directional search.

| Windows | Bound | Cell visits | Offers |
|---|---|---:|---:|
| First-pass | No bound | 3,791,089 | 16,184,602 |
| First-pass | Directed | 452,376 | 1,709,758 |
| First-pass | Geometric | 453,247 | 1,714,684 |
| Congested | No bound | 26,825,741 | 111,369,153 |
| Congested | Directed | 4,258,149 | 16,808,645 |
| Congested | Geometric | 4,269,471 | 16,852,475 |

Each mode returned the audited path hash and cost bits for all 190 captures in the single-lane C++ check. The geometric version made 0.27% more congested cell visits than the directed version. Checking every geometric distance against independent open-grid breadth-first search covered 5,362,424 real cells and all 256 goal layouts on a 2 × 2 × 2 grid. Compile `check_goal_distance.cpp` with C++20 and pass the captured files to repeat this check. [Per-window host checks](goal-bound-host-checks.jsonl.gz)

On StudyPC use `--compare-window-bounds` with the same inputs and batch log as the grouping screen. Before timing, the harness reads the GPU's complete geometric field once and verifies every cell against the C++ breadth-first reference. Timed submissions build their field again and read back the recovered paths and diagnostics. This includes the cost of all three new kernels. The Radeon checked all 5,362,424 cells against the breadth-first reference before timing. All timed windows matched the audited path, cost and work counters. Times below are milliseconds, with the same warm-up and five interleaved rounds at captured group boundaries. The journals retain each submission time.

| Video windows | Directed reverse search | Parallel geometric field | Priority band only |
|---|---:|---:|---:|
| [30 first-pass](rx9070xt-window-bounds-first_pass.jsonl.gz) | 123.642 [115.417–126.443] | 75.638 [73.164–77.898] | 494.284 [485.076–553.429] |
| [160 congested](rx9070xt-window-bounds-congested.jsonl.gz) | 960.598 [928.908–976.334] | 677.193 [666.333–715.379] | 3,722.841 [3,584.563–3,822.739] |

Parallel geometric preparation shortened the median candidate replay by 38.8% on first-pass windows and 29.5% on congested windows. The ranges separated on both. The matched native CPU comparison therefore uses geometric HIP on both suites. Whole-route uptake depends on the cost of constructing live inputs and validating or rejecting each candidate.

### A CPU control that returns the same directional paths

The resident C++ control solves the same captured directional graph as HIP and returns the complete canonical path. One mode runs Dijkstra. The other runs A* with the geometric goal-distance bound. Each informed search builds a layered goal-count table inside the timed interval and calculates the bound on first use at each cell. The CPU queue and scratch retain their storage between requests. The CPU and GPU can use different search orders, so the check compares every recovered cell and minimum cost bit.

On improving a label the CPU saves its predecessor. Equal-cost alternatives choose the lowest predecessor cell and heading. The winning goal is the lowest state at the best cost. Informed search processes every entry whose lower bound can still equal that cost before recovering the path. It falls back to cost-only ordering when edges can cost less than one, and caps the integer lower bound at 2²³ where the unit-increment guarantee ends.

| Captured windows | Dijkstra settled labels | Informed A* settled labels | Recovered path nodes, either mode |
|---|---:|---:|---:|
| 30 first-pass | 2,750,986 | 114,907 | 1,529 |
| 160 congested | 18,025,188 | 1,292,357 | 11,500 |

Both CPU modes matched all 190 previously audited path hashes and minimum cost bits at the captured submission boundaries. The informed control settled 92.8% fewer labels on the congested set. Nine recovery fixtures cover equal costs, competing arrivals with different headings, an unreachable goal, no goals, subunit edges and the binary32 boundary. GPU frontier cell visits and CPU settled directional labels measure different operations. [Per-window costs, paths and counters](resident-cpu-checks.jsonl.gz)

Build `oracle.cpp` as above. Its existing one-shot interface still prints raw minimum cost bits. Run `python check_recovery.py --cpu oracle.exe` to check the resident interface. To run the matched StudyPC screen, add `--compare-cpu oracle.exe --gpu-bound <directed|geometric|band-only>` to the native harness and pass the congestion sidecar for the weighted set. The screen interleaves both single-worker CPU modes with the parked HIP mode that had the lowest median for that suite in the prior bound screen. Each native process retains its inputs. Timing includes bounds, search and recovered paths, with HIP submissions also paying for packing and readback. The harness validates every result before allowing another dependent submission. Python IPC and verification are outside both timers.

### Using seeds to bound search before expanding the frontier

A seed is a possible starting cell with its own initial cost. HIP lanes can walk from separate seeds at the same time. Each walk follows an allowed outgoing edge to a cell strictly closer in the hop field, accumulates the rounded directional cost, and forbids consecutive vias. A walk ending at a goal supplies an achievable upper bound in the captured graph. A walk that gets stuck supplies infinity. The frontier still searches from every seed and recovers the audited candidate, including ties. Recent-via spacing in the router requires its own validation.

| Capture and field | Windows with a bound | Bound equals optimum | Seed edges examined | Subsequent frontier offers |
|---|---:|---:|---:|---:|
| First-pass, directed | 30/30 | 21 | 3,918,922 | 659,245 |
| First-pass, geometric | 21/30 | 20 | 3,915,615 | 786,485 |
| Congested, directed | 160/160 | 138 | 52,726,038 | 7,397,309 |
| Congested, geometric | 151/160 | 138 | 52,697,273 | 7,530,786 |

The single-lane C++ check matched all 190 complete paths and cost bits with both fields. The directed walks cut congested frontier offers by 56.0% and visits from 4,258,149 to 1,986,388. The 65,549 seed walks also took 5,386,620 steps. A range of seeds is assigned to each workgroup, so the longest walk and the extra edge reads can limit the benefit. Use `--compare-seed-bounds` on the native harness to measure both fields with and without this work at the captured boundaries. [Per-window seed, path and work checks](seed-walk-host-checks.jsonl.gz)

A separate host experiment ranked waiting labels by `g + max(captured_estimate, hop_lower_bound)` when finding the minimum and when choosing the next band. Across 190 captures, two fields and band widths of four and one, all 760 cost and path checks matched. On the congested directed field, narrowing the band from four to one cut offers from 16,585,410 to 10,339,678, but raised frontier generations from 15,532 to 26,402. Those extra synchronization points motivated timing the achievable seed bound first. [Per-window band checks](band-order-host-checks.jsonl.gz)

### What did the GPU save at the real submission boundaries?

StudyPC replayed the 25 first-pass and 159 congested groups in order. Each cell below gives milliseconds for the entire capture set, median [range] of five shuffled rounds after a warm-up. Each journal retains every submission time. Every window in every round matched the reference cost bits, complete recovered path, length and independent work counters.

| Matched directional solvers | CPU Dijkstra | CPU A* | Radeon geometric |
|---|---:|---:|---:|
| [First-pass](rx9070xt-directional-control-first_pass.jsonl.gz) | 501.720 [492.409–509.053] | 27.825 [27.610–28.907] | 131.832 [130.601–149.473] |
| [Congested](rx9070xt-directional-control-congested.jsonl.gz) | 3,126.058 [3,093.925–3,163.619] | 301.590 [297.137–313.538] | 905.413 [881.763–929.588] |

| Seed walks | Directed | Geometric | Directed with walks | Geometric with walks |
|---|---:|---:|---:|---:|
| [First-pass](rx9070xt-seed-bounds-first_pass.jsonl.gz) | 130.644 [128.883–131.619] | 84.677 [83.241–84.967] | 94.369 [90.118–98.221] | 57.907 [52.476–60.379] |
| [Congested](rx9070xt-seed-bounds-congested.jsonl.gz) | 953.177 [933.187–981.612] | 696.649 [687.401–709.150] | 668.004 [654.394–684.046] | 408.323 [395.826–437.735] |

Seed walks reduced geometric HIP time by 41.4% on the congested windows. A subsequent host check limited walks to one seed per cell-index remainder modulo 1, 8 or 32. Within each remainder it chose minimum seed cost plus geometric hops, breaking ties by cell index. Eight slots cut congested seed edges examined from 52,697,273 to 909,493 while preserving 134 optimal initial bounds versus 138 with every seed. Frontier offers rose from 7,530,786 to 7,601,098. All 570 sampled paths and costs matched. [Sampled walks](sampled-seed-host-checks.jsonl.gz)

### Can we guess future requests and keep their results on the GPU?

We tested two different keys. A complete frozen search request keeps the net, ordered source cells and costs, window shape, movement masks, heuristic values, directional prices and via rules. The recorder's batch number and recorded answer are excluded. We guessed up to four layouts before revealing the next captured group, combining them with the most recently observed full graph of compatible shape. A cached result would be usable only after comparison with the actual payload and validation of production search semantics.

| Captures | Unique whole-request guesses issued across groups | Exact hits | Actual full requests previously seen | Prior exact goal field available |
|---|---:|---:|---:|---:|
| First-pass | 94 | 0/30 | 0/30 | 2/30 |
| Congested | 615 | 0/160 | 0/160 | 26/160 |

The guess count deduplicates equivalent payloads within each submission. Across a complete current scalar video route, production recorded zero repeated event-stamped search keys in 37,011 searches. Its content key recorded 12 repeated failures and one success, accounting for 22,014 of 715,034,267 expansions. These repetition counts describe reuse after demand. Predicting a request ahead of its first occurrence can still pay. [Whole-request replay](predicted-requests.jsonl.gz) · [Goal layout identity by group](goal-field-reuse.jsonl.gz)

A cheaper result to guess is the distance to a nearby goal on the open grid. Before each group we tried the latest observed layout, a bounded change in size and position, the union of two same-sized recent goal sets, and recent distinct layouts, up to four choices. Each capture set started with empty history. On arrival we checked dimensions and every actual goal. If every actual goal is within radius r of a guessed goal, the triangle inequality makes max(0, predicted distance minus r) a lower bound at every cell. We accepted radii zero to two and otherwise calculated the true field. Each group was scored before any of its members updated the predictor.

| Captures | Exact layouts guessed | Usable fields including exact | Usable for previously unseen layouts | Predicted cells built with a 32-field LRU | Additional fallback cells |
|---|---:|---:|---:|---:|---:|
| First-pass | 2/30 | 7/30 | 5 | 1,289,080 | 634,208 |
| Congested | 4/160 | 71/160 | 56 | 10,625,272 | 2,309,184 |

Computing only actual fields needs 850,556 and 4,511,868 cells respectively. All 5,362,424 effective distances were checked against independently constructed exact fields. Native directional A* recovered all 190 reference costs and paths. The weaker bounds increased congested settled labels from 1,292,357 to 1,976,280. This measures coverage and extra work. [Predictions, misses and field checks](predicted-fields.jsonl.gz) · [Complete recovered-path checks](predicted-field-paths.jsonl.gz)

Run `predict_requests.py first-pass-dir congested-dir out.jsonl.gz` to repeat the full-key test. Run `predict_fields.py first-pass-dir congested-dir fields.jsonl.gz --dump-fields field-dir` and pass `--check-fields field-dir` followed by the capture files to the C++ oracle to verify the fallback and accepted distances.

### Paying for exact fields in advance

As an optimistic test, native HIP prepared the exact goal fields of every future window in a single batch before the first request. The search still returned each path at the captured group boundary. Each measured round paid for preparation again. Inputs were resident in both arms. The GPU independently verified every field cell before timing.

| Video windows | Geometry on demand, ms | Upfront preparation alone, ms | Upfront plus all searches, ms |
|---|---:|---:|---:|
| [First-pass](rx9070xt-prepared-fields-first_pass.jsonl.gz) | 77.757 [76.631–98.137] | 0.234 [0.185–0.309] | 77.959 [76.593–108.419] |
| [Congested](rx9070xt-prepared-fields-congested.jsonl.gz) | 741.893 [680.093–760.716] | 0.786 [0.776–0.812] | 762.655 [754.649–779.551] |

Both end-to-end replay ranges overlap. Whole-path run-ahead should prioritize the router's known next nets and passes, where existing CPU speculation already validates and replays work. The `trace_predictions.py` diagnostic instruments an isolated copy of that producer to distinguish results already ready at demand, active searches and discarded predictions. The CPU retains authority over deterministic ordering, budgets and the final copper. Run the HIP field comparison with `--compare-preparation`.

Three StudyPC traces of complete two-worker video routes then checked the existing second-chance producer. Each run issued 247 predictions, requested 190 of those units, and accepted the same 79,468,512 expansions. Only 22, 20 and 22 units were already complete when the routing thread asked for them. Those already-complete units contributed 1,248,371, 137,352 and 1,248,371 accepted expansions. The remaining accepted work required a result that was still queued or active at demand. These archived runs omitted `--profile-residual`, so the diagnostic did not record the active flag. Their status 0 groups both unfinished states together. All three routes matched the scalar copper, 37,011 searches, 715,034,267 total expansions and 1,347/1,458 connections. A GPU producer can use these real next-net descriptors on a versioned snapshot. Its practical target is to finish substantial units before the deadline and replay them in order. A signature lookup by itself measures neither property. [Per-prediction readiness, lead in microseconds, accepted calls and work](speculative-demand.jsonl.gz)

The observation columns in the raw file are unit kind, net, pass, argument, lead in microseconds, status at demand, accepted calls and accepted expansions. Status −1 means never requested and 2 completed. With `--profile-residual`, status 0 means queued and 1 active. Apply `trace_predictions.py` to an isolated copy of the branch source and use `--threads 2 --speculate 2 --large-pages` on the current video export.


### Measuring a wider CPU lookahead

`study_demand.py` reuses the original pinned diagnostic on StudyPC with two routing threads in both arms. It interleaves three video routes at speculation widths two and eight. With `--profile-residual`, the journal can distinguish queued units from active ones and records replica preparation, snapshot sync, cancellation costs and memory. A useful widening must move substantial accepted work to completed before demand. Counts of ready units alone give the same credit to a tiny route and a long search. The first launcher stopped before routing because the pinned diagnostic source omits the Python tools. The resumed launcher uses the matching session reader in the saved input source tree. Both original error logs were retained on StudyPC. These instrumented runs diagnose parallel scheduling and use the exact saved session and work as a gate.


### Which predictions had enough lead to be worth accelerating?

The five requested units with the most accepted expansions in the three existing one-replica video traces accounted for 30,960,878 of 79,468,512 accepted expansions (39.0%). All five were unfinished at demand in every round. The table gives the elapsed time from issue to demand, across three StudyPC runs. Accepted expansions count work the consumer eventually reused. A prediction could have been waiting in the queue for some of its lead time.

| Net index | Second-chance pass | Accepted expansions | Lead ms, median [range] |
|---:|---:|---:|---:|
| 322 | 3 | 6,733,398 | 715.719 [705.159–720.144] |
| 324 | 2 | 6,173,316 | 1.089 [1.073–1.091] |
| 328 | 3 | 6,157,822 | 143.851 [140.936–157.771] |
| 346 | 3 | 6,066,863 | 333.479 [330.894–340.562] |
| 326 | 2 | 5,829,479 | 1.087 [1.054–1.108] |

Nets 324 and 326 each needed more than five million accepted expansions with about one millisecond of lead. Net 322 had over 700 ms and also missed demand. For the wider producer, compare how much earlier those units are issued, whether an available replica starts them, and whether the routing thread can use their results immediately. Ranking them by completed work is retrospective and would require a separate predictor to implement online. The raw summary retains all lead bands, ready-work counts and the five unit identities for each round. [Lead analysis](speculative-lead.jsonl) · [Reproduce from the demand traces](demand_lead.py)

### How much accepted work was ready on StudyPC?

Three interleaved rounds of the full video route used two routing threads in both arms. Widening the second-chance lookahead from one to seven CPU replicas increased the median share of accepted work already complete at demand from 0.17% to 33.25%. Both widths reproduced the saved scalar session, 715,034,267 logical expansions, 37,011 searches and 1,347/1,458 connections in every trial. The PC was available for ordinary use. Values below are median [minimum–maximum]. Replica preparation, sync and active cancellation times sum over workers whose work can overlap. [All six sessions, reports, checks, per-request observations and reduction](studypc-width-diagnostics.zip)

| Measure | One replica (width 2) | Seven replicas (width 8) |
|---|---:|---:|
| Predictions issued | 247 [247–247] | 571 [571–571] |
| Requested | 190 [190–190] | 190 [190–190] |
| Ready at demand | 21 [20–23] | 139 [133–142] |
| Accepted expansions, ready | 137,547 [137,352–1,249,190] | 26,427,163 [25,777,859–27,763,304] |
| Active at demand | 161 [159–163] | 49 [47–52] |
| Accepted expansions, active | 77,331,391 [76,219,748–77,666,789] | 52,203,158 [51,692,636–52,541,329] |
| Queued at demand | 8 [7–8] | 2 [1–5] |
| Accepted expansions, queued | 1,999,574 [1,664,371–1,999,574] | 838,191 [12,572–1,149,324] |
| Total accepted expansions | 79,468,512 [79,468,512–79,468,512] | 79,468,512 [79,468,512–79,468,512] |
| Wasted expansions | 688,503 [687,752–696,161] | 80,509,580 [77,382,164–80,569,008] |
| Process peak private memory (GiB) | 3.108 [3.107–3.108] | 10.662 [10.397–10.690] |
| Replica preparation, summed (s) | 0.524 [0.484–0.836] | 21.337 [7.084–34.899] |
| Replica snapshot sync, summed (s) | 0.145 [0.140–0.146] | 1.183 [1.128–1.319] |
| Cancelled while queued | 24 [24–25] | 47 [47–70] |
| Cancelled while active | 29 [28–29] | 109 [105–110] |
| Discarded after completion | 4 [4–4] | 224 [206–225] |
| Active cancellation to completion, summed (s) | 0.138 [0.137–0.144] | 3.203 [2.925–4.450] |
| Profiled whole route (s) | 124.810 [123.979–126.493] | 119.027 [116.423–133.690] |

At width eight, 224 completed predictions were discarded in the median trial. Wasted expansions reached the same order as the 79.47 million accepted expansions, and the profiled elapsed ranges overlap. Of the five largest requests, only net 326 pass 2 became ready in every wider run. Its issue-to-demand lead rose from 1.037–1.078 ms to 1.904–2.306 s. Net 322 pass 3 stayed active even with 1.490–1.799 s of lead. A useful next comparison would keep the worker count fixed and vary how far ahead the queue accepts work, measuring the effect on ready expansions, discards and whole-route time. Residual tracing was on for both widths. A production speed claim would require an uninstrumented comparison.
