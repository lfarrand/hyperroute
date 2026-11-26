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
