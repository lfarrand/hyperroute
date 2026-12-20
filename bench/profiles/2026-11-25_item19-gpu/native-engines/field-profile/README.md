# Where the 3× video target requires time savings

Against the paired StudyPC scalar scan median of 125.992 s, the target is 41.997 s. These calculations reopen the three field-enabled video routes from each arm of the [verified timing screen](../via-owners/README.md). For each trial, subtract the sum of its 15 negotiation times from its own process time. Summarize those paired differences across trials. The difference includes setup, all later phases and process overhead. Each cell gives median seconds [full range]. [Twelve underlying video trials and derived values](video-phase-budget.json)

| Field-enabled video route | CPU | Radeon HIP |
|---|---:|---:|
| Negotiation, all passes | 76.320 [76.170–79.687] | 77.033 [76.569–78.548] |
| Everything outside negotiation | 41.269 [41.097–42.483] | 41.349 [41.013–41.394] |
| Endgame | 9.096 [8.819–9.378] | 9.367 [9.328–9.398] |
| Second chance | 21.406 [21.303–23.488] | 21.460 [21.109–21.568] |
| Cleanup | 9.150 [8.922–9.365] | 9.317 [9.257–9.426] |

If negotiation alone ran twice as fast and every other cost stayed fixed, the projected whole-route HIP median would be 79.633 s [79.530–80.668]. Holding those other costs fixed would leave 0.603–0.984 s for negotiation to reach the target. The second-chance, endgame and cleanup phases all perform routing work. A reduction in the cost of an exact search operation used across phases can benefit all of them.

The later phases also have a different mix of work. They account for 60,086,975 of the route's 72,551,061 reported `coarse_expansions` (82.82%). Second chance alone accounts for 30,866,539. This counter includes corridor search and heuristic passes, including fine heuristic preparation. Each of the 12 trials recorded the same counts. The phase-labelled sample can distinguish the functions responsible and test whether these counts translate to substantial CPU time.

| Phase | All expansions | Corridor and heuristic expansions | Share within phase |
|---|---:|---:|---:|
| Negotiation | 510,705,762 | 12,464,086 | 2.44% |
| Endgame | 58,963,135 | 14,093,552 | 23.90% |
| Second chance | 93,837,078 | 30,866,539 | 32.89% |
| Cleanup | 51,528,292 | 15,126,884 | 29.36% |

## Sampling the field-enabled router by phase

The StudyPC diagnostic uses the optimized owner-field search, one routing worker, large pages, and the pinned Radeon pricing DLL. The router emits one Windows performance-counter timestamp at each phase transition. The existing [Windows thread sampler](../whole-profile/sample.cpp) records the same clock while the child's routing thread is suspended, before resuming it. The sampler keeps instruction addresses from observations with advancing thread cycles. It retains a process-startup group before the first marker and a finalization group after the last router phase. External instructions remain in the denominator. The sample measures active-thread instruction locations and does not distinguish cache misses from branch mispredictions.

The [driver](study.ps1) waits for the cached-via timing screen, then takes the host timing lock. Place its scripts and a copy of the existing sampler source in a sibling directory of the StudyPC experiment. It makes a private source copy, adds the markers and Release debug symbols, and builds a separate diagnostic binary. [Collection and verification](study.py) reopen the scalar DSN, rules, canonical session, non-time work, device evidence and binary pins. [Attribution](resolve.py) checks the ordered marker sequence against the actual phase report, assigns each observation by timestamp and resolves the binary's relative instruction addresses with its PDB. A raw capture can be reanalysed without another video run. The diagnostic's wall time includes sampling overhead.

## Field-enabled video on StudyPC

The RX 9070 XT route reproduced the scalar session, all 715,034,267 expansions and every non-time work counter. Of 7,818 active-thread observations, 5,102 occurred during negotiation. The table groups each instruction once by its resolved function, retaining external and unclassified locations in Other. The fine search body counts direct samples in `search_window`. Its lambdas are counted in Other. Heuristic setup and build includes direct samples in `activate_coarse_heuristic` and `CoarseHeuristic::build`. Compiler inlining can assign several operations to a call-site line. [Chronological raw samples, all resolved sites, phase markers, binary pins and verified route](studypc-video-profile.zip)

| Phase | Active samples | Fine search body | Radix queue | Via check | Heuristic setup and build | Other |
|---|---:|---:|---:|---:|---:|---:|
| Negotiation | 5102 | 2505 | 1108 | 422 | 0 | 1067 |
| Endgame | 617 | 181 | 87 | 32 | 152 | 165 |
| Second chance | 1408 | 399 | 185 | 157 | 392 | 275 |
| Cleanup | 609 | 168 | 93 | 41 | 198 | 109 |

The three later phases account for 742 of 2,634 samples in heuristic setup and build (28.2%). Of those later-phase observations, 196 landed on the coarse square cost callback at `heuristic.hpp:201`. This callback computes a minimum over a clipped square and already returns early at unit cost. The next batching question is how many squares are actually demanded per build and how many cells this early return avoids. Those counts bound useful GPU work before paying for a dispatch or moving dynamic occupancy and history fields.

[Square demand instrumentation](square_demand.py) records one row per coarse heuristic build in a private owner-field source tree. Run it with the source directory, build the router, then use the current suite verifier with `--boards video`. Each `hr_square_demand` row contains the hard-routing flag, single-cell track without necking flag, all layer-squares in the clipped window, all layer-cells there, requested squares, cells in requested squares, squares that reached the cell loop, their total area, cells visited and cell loops that returned early at unit cost. The full-window counts include layers the search may skip. Subtracting visited cells from the scanned area measures the work avoided by early return. The diagnostic changes counters only and supplies no timing estimate.

## Demand for batched track-square evaluation on real video

The M5 Max ran the complete field-enabled video route with the demand counters. The canonical session, searches, expansions and every non-time work counter matched the scalar reference. The 1,182 coarse heuristic builds requested 37,993,467 of 303,544,000 possible layer-squares in their clipped windows (12.52%). Demand per build ranged from 23 to 829,826 squares, with a median of 6,311.5. Requests occur over the lifetime of a build as its ordered search discovers new squares. [All 1,182 rows, route, binary pins, device log and summaries](m5-square-demand.zip)

| Work accumulated over all builds | Count |
|---|---:|
| Cells in the full clipped windows, across layers | 4,830,845,752 |
| Cells in requested squares | 605,747,510 |
| Squares that reached the cell loop | 33,147,822 |
| Cells in those squares | 529,577,661 |
| Cells the loop visited | 180,500,756 |
| Cell loops that returned at unit cost | 24,857,549 |

The unit-cost early return skipped 349,076,905 cells (65.92% of the area that reached the loop). An eager kernel visiting every layer-cell across these windows would process 26.76 times the observed cell visits. This is a work-count ratio; device throughput, transfers and overlap still require timing. Single-cell tracks without necking accounted for 37,949,734 requests (99.88%). Their independent square cost reductions are the first GPU replay target. Capturing the actual request order will show how much useful work a small group of nearby squares can supply without assuming the whole future request list is known.

## How much changes when the same goals and window return?

Singh and Khare's incremental shortest paths and Meerkat's dynamic GPU graph results suggest measuring how far an edit affects cached distances. We instrumented the dense owner-field router on the M4 Pro and observed each fresh, early-stopped backward coarse build in a complete one-worker video route. The ordinary CPU still selected nodes, charged the budget and produced the copper. The capture records 32,881,070 settlement events in 1,182 builds. Its session and every non-time report field matched the independent scalar reference. [Singh and Khare](https://www.iajit.org/portal/PDF/March%202019,%20No.%202/10002.pdf) · [Meerkat](https://arxiv.org/pdf/2305.17813) · [Route, binary pins and every build comparison](m4-distance-comparison.zip)

We paired each build with the most recent earlier build having the same net, exact fine-window bounds and set of in-window goal nodes. A second comparison also required the same in-window source set, disabled layers, mode and congestion multiplier, and the router's own-net, corridor and forbidden-region identifiers. These last three are the router's context identifiers. Neither key identifies all occupancy or history values. The grid event stamp was recorded independently. Each row below counts repeated observations across build pairs.

| Builds with an earlier match | Pairs | Different grid stamp | Corners in both builds | Distance increased | Distance decreased | Bit-identical distance | Only in prior / only in current |
|---|---:|---:|---:|---:|---:|---:|---:|
| Net, window and goals | 334 | 326 | 5,603,658 | 2,473,815 | 428,956 | 2,700,887 | 1,444,456 / 1,301,617 |
| Additional matching routing context | 104 | 104 | 2,221,164 | 1,550,455 | 108,635 | 562,074 | 976,964 / 582,008 |

The 104 more closely matched builds accounted for 2,833,752 settlement events (8.62% of the total). Across their common corners, 74.69% of last-observed distances changed. Across individual pairs, the median changed share was 62.36%. Eight repeated the complete ordered corner/distance sequence and return flags, accounting for 142,785 settlement events. Where costs decreased, reusing a previous value as a lower bound requires a separate proof. The observed decreases and the changes in the explored region make a small edit count a poor basis for choosing GPU repair on this board.

A corner can reopen after it was settled. The comparison retains the last observed settlement for that corner in each build and records a digest over **all** ordered events, including reopens. The original CPU early stop determines which corners are visible. A corner appearing in only one field says nothing by itself about the distance it would have after a complete solve. This diagnostic measures fresh field observations across real routing changes; it neither attributes a change to one deleted edge nor measures a GPU repair time. A GPU repair candidate would still need to reproduce the stopping key, expansion budget, and all lookup values used by the fine search. [Instrumentation](distance_repair.py) · [Trace comparison](compare_distances.py) · [Lossless raw trace](m4-coarse-distances.bin.xz)

Reproduce the comparison by decompressing the trace with `xz -dc m4-coarse-distances.bin.xz > distances.bin`, then run `python3 compare_distances.py distances.bin comparison.json` with NumPy installed. The archive includes the SHA-256 of the original trace.
