# Preparing live A* track costs on the GPU

The first implementation samples the lowest 256 distinct open nodes, prepares eight prospective neighbours per node and lets the CPU continue the same search. It accepts a full cost only when the source node, cost bits, incoming direction and search window still match, within 512 eligible pops. Each legal CPU relaxation can use a GPU result only after the original bounds, corridor, occupancy, clearance and dominance checks. The CPU owns the heap, bends, via spacing, budget, stopping decision and parent writes. This probe targets the default-class single-cell track loop on one worker.

The second implementation sends each distinct destination cell's history and occupancy once. Its result is the multiplier for the cell. The CPU combines this with the live step length, bend and source cost. The multiplier stays valid for that search window even after a source acquires a different parent or the 512-pop horizon passes. Both kernels use the strict addition from the forward-search experiment to preserve the CPU's binary32 rounding. The CPU reference checks every consumed GPU value in verification mode.

## Complete video route on Apple Silicon

The experiment sampled every 32,768 eligible pops. All five routes agreed on the ordered fingerprint of 642,481,426 fine expansions across 22,410 calls, the complete 715,031,871 expansions, 37,011 searches and the canonical KiCad-checked session. The two synchronous controls also matched their packet-use counters. These are correctness and work counts. [Evidence](apple-video.json)

| Preparation | Costs used after CPU legality checks | Uses that queued a node |
|---|---:|---:|
| CPU, complete source label | 8,080,363 | 5,896,668 |
| Synchronous GPU, complete source label | 8,080,363 | 5,896,668 |
| Asynchronous GPU, complete source label | 1,228 | 1,081 |
| Asynchronous GPU, reusable cell price | 2,679,677 | 1,636,093 |

Each accelerator run issued 19,558 packets. Of the 18,315 cell-price packets observed ready during the issuing window, only 72 were observed ready within 512 eligible pops. Of the 2,679,677 prices consumed, 2,676,117 were consumed later than that. Hit counts vary with hardware and completion timing. The trace and session are invariant. This comparison used the initial short-horizon probe and its follow-up with destination deduplication and extended polling. A packet can be discarded when the search ends.

To reproduce, run `python neighbour-packets/integrate.py <isolated-cf53e5e-source>`, then compile `glslc -O -DKR_FORWARD_STRICT -I<isolated-source> neighbour-packets/costs.comp -o costs.spv` and build the source with Vulkan. Set `HR_PACKET_SHADER` to that shader, `HR_PACKET_MODE` to `cpu`, `sync`, `async` or `cells-async`, and `HR_PACKET_VERIFY=1` and `HR_PACKET_TRACE=1` to check costs and the ordered trace. Omit the mode for the scalar control. Use the original video DSN and rules. The [focused test](check.cpp) exercises changed labels, duplicate keys, deduplicated prices and window expiry.

The [StudyPC driver](routes.py) runs two trace comparisons and three interleaved whole-process CPU/GPU pairs per board. It checks the executable, shader, rules and DSN on resumption, compares the saved sessions and work, and excludes verification from timing. The full-suite experiment uses `all --interval 4096 --resume` to offer packets eight times as often as the Apple correctness run.
