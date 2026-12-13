# Moving a continuing video search to a different frontier

In a complete M4 Pro video route, the diagnostic stopped inside every negotiation or second-chance window that reached its 8,193rd accepted pop. It held that current key, drained and rebuilt the radix heap with every pending key (including duplicates), and saved the search's current-generation records and all other cells with persistent flags. It cleared the node records in the clipped rectangle, restored the sparse state and continued. All 22,410 windows reproduced the original ordered-key digests, window bounds and accepted counts. The complete route reproduced the independent scalar session and all non-time work fields. Metal supplied the original pricing. The CPU performed the packing and restoration. [Raw logs, full route, original input and build pins and per-window values](m4-frontier-handoff.zip) · [Diagnostic](frontier_handoff.py) · [Independent replay checks](handoff_budget.py)

| Handoff after 8,192 fine expansions | Negotiation | Second chance |
|---|---:|---:|
| Continuing windows | 6,330 | 358 |
| Fine expansions remaining | 428,844,982 | 58,534,188 |
| Current-generation node records | 120,500,612 | 6,141,296 |
| Additional cells with only persistent flags | 3,316,273 | 622,717 |
| Pending queue entries, excluding current pop | 88,162,774 | 3,219,780 |
| Dense node table and keys, bytes summed across handoffs | 56,070,763,264 | 36,062,744,272 |
| Sparse node records, flags and keys, bytes summed across handoffs | 3,131,946,437 | 151,700,609 |
| Sparse bytes per window, median [minimum–maximum] | 460,098.5 [197,041–1,060,288] | 400,226.5 [169,725–858,301] |

The sparse payload counts one 4-byte logical ID and one 16-byte record per seen cell, one 4-byte ID and one byte per flags-only cell, and eight bytes for each pending key and the current pop. The dense comparison uses the same keys and one 16-byte node record for every layer-cell inside the window. Via-site caches, goals, occupancy and history fields, heuristic state, preparing the graph and the return path are additional costs for a device implementation. These byte counts describe a one-way representation. Time for transfers and execution on StudyPC remains to be measured.

## Deciding before a window starts

A worker already knows the net and clipped bounds at entry. For each negotiation window, we checked the last completed negotiation window with the same net and bounds. If it had exceeded 8,192 pops, the rule predicted a long search and selected the new window from its first pop. We used separate histories for negotiation and second chance, updating them only after a window ended. All other windows could still switch after 8,192. This prediction controls placement only. Each search recomputes prices and routes against its own board state.

| Entry prediction on the original video sequence | Negotiation | Second chance |
|---|---:|---:|
| Windows selected at entry | 5,444 | 148 |
| Selected windows that actually exceeded 8,192 pops | 5,033 | 144 |
| Short windows also selected | 411 | 4 |
| Actual fine expansions in those short windows | 1,871,432 | 4,613 |
| Long windows still needing a mid-search handoff | 1,297 | 214 |
| Mid-search payload avoided if selected windows start on the device | 2,488,858,255 bytes | 77,160,627 bytes |

Starting early avoids 79.5% of the negotiation node-and-queue handoff bytes in this trace. The 411 short starts still pay for setup. The StudyPC window-clock reader also reports the exclusive window seconds covered by this entry rule with fallback at the 8,193rd pop. For an entry start it counts all window time except nested coarse activation. For a later start it counts only the suffix with its nested coarse activation removed. This is an elapsed-time budget for the design. [StudyPC reader](window_budget.py)

For each StudyPC diagnostic trial, the reader also prices the half-time target for negotiation, second chance and their within-trial sum. Let *P* be the phase time and *E* the eligible fine-search time, excluding nested coarse work. If eligible computation ran three times as fast, all preparation, transfer, synchronization and return would have to fit into **2E/3 − P/2** seconds to halve the phase. A negative value is the shortfall with free setup. The reader also divides that signed budget by the number of placements, including predictions that started a short window. The six complete video clock trials put the negotiation HIP budget at 490 µs per placement on the median run. Second chance requires savings in the backward heuristic to cover its shortfall. [Measured budgets and stage breakdown](studypc-window-clocks.md)

We also tried screening continuing windows by their pending queue size at the handoff. Using only even-numbered nets, we chose the largest power-of-two minimum that retained at least 90% of their remaining expansions. On the held-out odd nets the 4,096-key negotiation minimum kept 97.3% of the remaining pops, but still required 98.0% of the sparse payload. The 1,024-key second-chance minimum kept 79.7% of the pops and required 93.3% of the payload. These fractions describe this board and split. The prior-window rule gives a better reason to test starting negotiation searches directly on the device.

## When to start a fresh device search

Four deterministic placement rules were applied to the original 22,410 video windows. Each clock came from one of the six complete StudyPC diagnostic routes. Each mid-search payload came from the independently restored M4 checkpoint for the same ordinal, net, bounds and accepted-pop count. All four rules start a fresh search with current prices. The first waits for pop 8,193. The second also starts at entry when the last search in the same phase family with identical net and bounds exceeded 8,192 pops. The third falls back to the last search on that net in the same phase family when the bounds have never been seen. The fourth starts at entry for every window, including empty ones. All thresholds use previously completed work or a count observed in the present search.

The table gives the signed seconds left for **all** integration costs if eligible forward work runs three times as fast. In second chance it also assumes the independent block-grid backward stage runs twice as fast throughout the phase. Nested coarse time is excluded from eligible forward time. Each cell is the median [full range] of three budgets computed on actual trials. A negative value misses half time even with zero overhead.

| Phase | Rule | Starts at entry / mid-search | Sparse mid-search bytes | CPU allowance (s) | HIP allowance (s) |
|---|---|---:|---:|---:|---:|
| Negotiation | Checkpoint only | 0 / 6,330 | 3,131,946,437 | -1.126 [-1.143–-0.944] | -1.147 [-1.328–-1.100] |
| Negotiation | Prior matching bounds | 5,444 / 1,297 | 643,088,182 | 3.521 [3.383–3.559] | 3.306 [3.277–3.360] |
| Negotiation | Prior bounds, then prior net | 6,104 / 1,026 | 504,722,123 | 3.837 [3.677–3.883] | 3.613 [3.576–3.686] |
| Negotiation | Every entry | 19,225 / 0 | 0 | 6.700 [6.349–6.805] | 6.480 [6.387–6.744] |
| Second chance | Checkpoint only | 0 / 358 | 151,700,609 | 0.370 [0.323–0.415] | 0.314 [0.312–0.321] |
| Second chance | Prior matching bounds | 148 / 214 | 74,539,982 | 0.588 [0.544–0.630] | 0.519 [0.516–0.534] |
| Second chance | Prior bounds, then prior net | 275 / 158 | 47,917,228 | 0.682 [0.640–0.723] | 0.612 [0.606–0.630] |
| Second chance | Every entry | 1,150 / 0 | 0 | 0.941 [0.897–0.977] | 0.863 [0.854–0.892] |

For negotiation, the prior-net fallback removed 271 mid-search handoffs and 138,366,059 bytes compared with matching bounds alone. It added 389 short starts. The total HIP budget rose from 3.306 to 3.613 s, or 507 µs per placement including the remaining copies. Starting all 19,225 searches at entry eliminates those checkpoint copies, but leaves only 337 µs per placement. For second chance the fallback reduced checkpoint volume by 26,622,754 bytes and added 71 short starts. Even starting every window at entry still falls 2.734 s [2.705–2.848] short with only the hypothetical forward improvement.

These are design limits. Entry starts still need initial state, and both placements need pricing and legality data, queue setup, kernel dispatch, synchronization and path return. The byte column includes only the one-way sparse node and queue checkpoint. Measure fixed setup per start and the full cost of packing and transferring a checkpoint before choosing the production rule. [Reader](placement_cost.py) · [All six runs, both phase times and their sum, every policy and even/odd net counts](studypc-placement-cost.json)
