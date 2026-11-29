# Where the backward via mask saves work on video

The mask skipped 186,344,178 of 444,320,246 scalar cell visits (41.94%) across 1,182 backward builds. In second chance it skipped 31.24%. Even granting it the entire block-grid time in each window with any skipped visits would save at most 34.50–35.80% of second chance on the six StudyPC diagnostic runs. Negotiation made zero backward builds. On these clocks the mask alone cannot halve either phase. [Per-build counts](via_mask_attribution_builds.csv) · [StudyPC clock partitions](via_mask_attribution_clocks.csv)

## Which builds contributed

A visit is one cell examined during a destination-layer via-square scan. Within a build the mask remembers the first layer-independent rejection at a physical cell. A later layer skips that cell. The counters below weight every original visit equally. The last column gives the fewest builds needed to account for half the skipped visits in that row. [Phase and geometry strata](via_mask_attribution_strata.csv)

| Phase | Builds | Builds skipping zero | Original visits | Skipped visits | Skipped | Builds for half |
|---|---:|---:|---:|---:|---:|---:|
| Negotiation | 0 | 0 | 0 | 0 | — | — |
| Endgame | 289 | 57 | 99,542,740 | 50,804,437 | 51.04% | 19 |
| Second chance | 456 | 84 | 198,993,109 | 62,166,375 | 31.24% | 17 |
| Cleanup | 437 | 41 | 145,784,397 | 73,373,366 | 50.33% | 22 |
| All | 1,182 | 182 | 444,320,246 | 186,344,178 | 41.94% | 54 |

The median build skipped 29,247 visits. The largest was endgame build 166, a full-board hard-routing search for net 111, which skipped 3,525,755. The 119 largest builds contributed 136,413,090 skips (73.20%). The mask for a full-board build occupied 510,304 bytes.

Rejection density is the number of distinct cells first rejected in that build divided by the inclusive rectangular window area on one physical layer. The denominator includes cells outside a corridor inside that rectangle. Each row in the following table sums original demand and skipped visits before taking the ratio.

| Rejection density | Builds | Builds skipping zero | Original visits | Skipped visits | Skipped |
|---|---:|---:|---:|---:|---:|
| Below 1% | 208 | 122 | 15,742,217 | 2,575,171 | 16.36% |
| 1% to below 10% | 290 | 49 | 42,198,633 | 14,519,437 | 34.41% |
| 10% and above | 684 | 11 | 386,379,396 | 169,249,570 | 43.80% |

Second chance is the only phase with soft routing. Its hard full-board builds skipped 53.45% of visits, and its soft full-board builds skipped 22.05%. The soft full-board builds accounted for 127,123,617 of the phase's 198,993,109 original visits. Geometry and routing mode therefore help explain the phase total. The same build can contribute to both a density and a geometry stratum. These descriptive splits do not isolate a causal effect of changing geometry or density. [All within-phase splits, including disk sizes](via_mask_attribution_strata.csv)

| Bounds in second chance | Hard builds | Hard visits skipped | Soft builds | Soft visits skipped |
|---|---:|---:|---:|---:|
| Corridor enabled | 68 | 44.64% | 101 | 25.87% |
| Clipped rectangle, corridor off | 134 | 52.02% | 30 | 18.52% |
| Full board, corridor off | 13 | 53.45% | 110 | 22.05% |

In second chance the four first-rejection counters recorded 434,936 cells outside the corridor, 2,724,870 prohibited or already owned, 17,730,444 failing the via check and 11,901,003 occupied. The capture has no reason field on later skipped visits. An independent scalar trace counted visits to aligned squares fully excluded by static via ownership. For each build with V original visits, S skips and E visits in excluded squares, the overlap lies between max(0, S + E − V) and min(S, E). Summing those per-build bounds gives 779–45,386,728 of the 62,166,375 second-chance skips. At least 16,779,647 skips therefore came from squares **outside** that whole-square ownership certificate. [Scalar witness definition and capture](../unit-masks/via_square_demand.py) · [Per-build overlap bounds](via_mask_attribution_builds.csv)

## Bounds from the six original StudyPC trials

All trials used one worker and large pages on the Ryzen 9 9950X3D2 while the host was available for normal use. The HIP arm used the RX 9070 XT. The analysis matches the aligned mask run to the ordered scalar windows, then matches the 1,182 nonempty block activations by window, net, rectangle, settlement count and activation outcome. The differential and aligned builds agree on every via counter and the independent scalar capture agrees on requests, scans and original visits. All six native clock streams match the original ordered window identities and fine work. [Mask audit and aligned route](m5-backward-via-lanes.zip) · [Scalar geometry](../field-profile/m4-distance-comparison.zip) · [Activation sequence](m4-activation-stages.zip) · [StudyPC trials](studypc-window-clocks.zip)

Each phase is partitioned into time outside windows, window time outside backward activation, fine-grid backward time and block-grid backward time. The ceiling grants the mask all block-grid time in each window whose build skipped at least one visit. It holds all other intervals fixed, including block-grid time in zero-saving windows. The grant includes settlement, track pricing and other work inside the eligible block calls, and assumes free mask construction. No per-visit clock exists. Actual net savings could be negative after mask overhead. The phases sum within each trial, and the whole-process floor subtracts all four phases' grants from that same trial. [Computation](via_mask_attribution.py) · [Disjoint intervals in each trial](via_mask_attribution_clocks.csv)

| Engine, round | Negotiation (s) | Second chance (s) | Sum (s) | Whole (s) | Second-chance ceiling (s) | Second-chance floor (s) | Above half (s) | Whole floor (s) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HIP 1 | 78.829 | 21.038 | 99.866 | 120.513 | 7.474 | 13.563 | 3.044 | 107.066 |
| CPU 1 | 78.328 | 21.585 | 99.913 | 119.915 | 7.576 | 14.009 | 3.217 | 106.379 |
| CPU 2 | 79.244 | 21.434 | 100.678 | 120.712 | 7.674 | 13.760 | 3.043 | 107.111 |
| HIP 2 | 75.558 | 20.308 | 95.866 | 114.984 | 7.188 | 13.120 | 2.966 | 102.153 |
| HIP 3 | 74.422 | 19.989 | 94.411 | 113.189 | 7.110 | 12.878 | 2.884 | 100.510 |
| CPU 3 | 73.593 | 21.562 | 95.155 | 114.747 | 7.438 | 14.124 | 3.343 | 101.411 |

| Eligible block time as a share of phase | CPU median [range] | HIP median [range] |
|---|---:|---:|
| Negotiation | 0% [0–0] | 0% [0–0] |
| Endgame | 25.68% [25.61–25.85] | 25.50% [25.48–25.72] |
| Second chance | 35.10% [34.50–35.80] | 35.53% [35.40–35.57] |
| Cleanup | 37.64% [37.51–37.97] | 37.42% [37.21–37.49] |

Every trial's hypothetical whole-process floor exceeds the 41.997 s target. These bounds apply to the instrumented video executions. The 29-board interleaved release trial measures the actual change in elapsed time. To reproduce this offline analysis from this directory, run `python3 via_mask_attribution.py` and `python3 -m unittest test_via_mask_attribution`.
