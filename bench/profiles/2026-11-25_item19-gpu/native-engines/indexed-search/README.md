# Exact parallel search on 190 captured video windows

One 32-lane GPU group owns each four-layer window and runs its search to completion. Within a window, the lanes keep one outstanding priority per node in 32 indexed heaps. A wave reduction selects the smallest (binary32 priority, node index) pair. Lanes then relax track neighbours concurrently, finish those updates before checking the path for recent vias, and relax eligible via destinations. Parent pointers stay on the device through path recovery. Each lane owns every write to its heap. The shared search code runs in both native Metal and HIP.

Assigning a site to lane `(x + 5*y + 8*layer) modulo 32` puts the eight track neighbours at distinct offsets ±1, ±4, ±5 and ±6. The other three layers at that coordinate have offsets 8, 16 and 24. Thus all track destinations can be updated together, and the via destinations can be updated together after the path-dependent check. Using the low five bits of the linear node index instead would collide in 290 first-pass and 6,632 congested groups of successful offers. An initial layer multiplier of 11 collided in 698 and 2,928 groups. The selected layout had zero such collisions in all 155,844 groups of successful neighbour offers. Initial seed insertion is outside these counts.

| Captured video workload | Windows | Accepted pops | Stale pops in original radix queue | In-place priority decreases | Highest simultaneous entries in any one lane |
|---|---:|---:|---:|---:|---:|
| First negotiation pass | 30 | 14,431 | 10,931 | 15,051 | 170 |
| Congested later passes | 160 | 152,626 | 115,478 | 168,533 | 196 |

The host model, M4 Pro, M5 Max and RX 9070 XT recovered every captured path, window-edge result and accepted expansion count. Every accepted 64-bit key from the three GPUs matched the live-order oracle at the same position. The check rebuilt the original heap from its captured operations and checked each recorded pop against an independent minimum heap. The indexed search itself consumes only the frozen graph and seeds. The expected path and priorities are used afterwards for verification. All captures used four layers and a fixed heuristic. Reopening under pathmax, rekeying a changing heuristic, expansion budgets and fallback in the live router still need qualification before this algorithm could replace its queue. [Per-window checks, complete accepted-key streams, binary pins, timing journals and both lane layouts](verified-window-results.zip)

## StudyPC timings

Each measured trial ran the complete batch on prepared captured inputs after one warm-up in the same process. Seven shuffled rounds ran serially on the Ryzen 9 9950X3D2 and RX 9070 XT, with the PC available for ordinary use. Values are milliseconds, median [minimum–maximum]. The one-worker CPU replay uses the production radix heap and recovers and checks the paths. On the Radeon, each group recovers its paths, and a second kernel packs all returned paths into one transfer. The timed GPU modes return counts, expansion fingerprints and recovered paths. Full per-pop traces were transferred during a separate audit.

| Captures presented together | CPU radix search | Radeon with resident inputs | Radeon including input upload |
|---|---:|---:|---:|
| 30 first-pass | 0.852 [0.820–1.053] | 16.496 [16.290–24.649] | 19.224 [17.985–25.974] |
| 160 congested | 12.387 [10.459–13.801] | 60.649 [58.744–95.604] | 65.310 [62.006–67.191] |

The Radeon resident search took 19.4× the CPU time at the first-pass medians and 4.9× on the congested batch. Both device timings include kernel launch, search, packing and readback. The second also uploads the window metadata and cell fields. Neither includes constructing the snapshots, allocating scratch, launching a router process or queueing until multiple windows become available. Only 1,529 and 11,497 path nodes respectively came back in the packed transfer. The persistent device search remains expensive even with every captured window available up front. Real scheduling supplied 25 groups for the 30 first-pass requests and 159 for the 160 congested requests. A useful next isolation is the repeated retrieval of per-lane heap minima during search, which still reads global storage while other lanes are updating neighbours. Whole-route speed comparisons are under [static via permissions](../via-owners/README.md).

## Reproduction

Build the host oracle from `../../forward-batches/cpu.cpp` with `-DHR_INDEXED_QUEUE -std=c++20 -O3 -ffp-contract=off -I<repo>/src`. Run `../queue-replay/check_indexed.py SUITE HOST_ORACLE CAPTURE_DIRECTORY QUEUE_TRACE NEW_JSON`; it hashes the inputs and checks every accepted pop and path. Add `--device-trace FILE` to compare a GPU audit pop by pop.

For Metal, compile `search.metal` with `xcrun -sdk macosx metal -fno-fast-math -ffp-contract=off -c` and link the AIR with `xcrun -sdk macosx metallib`. Compile `check_metal.mm` as C++20 with ARC, Metal and Foundation. Run the checker with the metallib, output trace path and that suite’s input files in filename order. The Mac mini supplied correctness evidence only.

For the StudyPC test, [study.ps1](study.ps1) and [screen.py](screen.py) build the C++20 host and TheRock HIP programs and run the two pinned suites. Its source zip contains this directory under `native-engines/indexed-search`, the existing forward replay and window reader under `forward-batches`, the CPU `astar_heap.hpp`, the earlier `pc-refill-replay.json` manifest and the checked Metal records as `checked-mini-first_pass.json` and `checked-mini-congested.json`. The screen refuses changed inputs, binaries and audit streams on resume.

## Keeping the minimum priority in each lane

The private-root experiment stores the first key of each lane's indexed heap in a lane-local variable. The rest of the heap and every node's heap position still use the original layout. Each lane updates its own minimum during insertion, priority decrease and removal. The wave can then select the next expansion from lane-local minima. Build either native kernel with `-DHR_INDEXED_PRIVATE_ROOT` to enable it. The scope of the C++ variable gives the compiler the opportunity to keep it in a register.

The original CPU queue traces show how often a lane had a root to read when selecting an accepted pop. Nearly all lanes were occupied. The new M4 Pro kernel returned every accepted 64-bit priority in its original order, every recovered path, expansion count and edge flag on the 190 windows. [Source-level read counts](root_traffic.py) · [Complete GPU key streams, per-window counts and build pins](m4-private-root.zip)

| Video windows | Accepted pops | Nonempty lane roots examined by the original selection | Mean nonempty lanes out of 32 |
|---|---:|---:|---:|
| First pass (30) | 14,431 | 460,952 | 31.94 |
| Congested (160) | 152,626 | 4,882,237 | 31.99 |

These counts describe source-level accesses. Caching, coalescing and compiler register allocation determine the actual device traffic. The [StudyPC comparison](after-planar.ps1) uses the November 26 nightly toolchain to build both arms and verifies all paths and accepted keys before timing. Seven [interleaved rounds](root_screen.py) per suite compare resident inputs, path packing and readback. This isolates the heap change on frozen searches.

An independent [host test](check_lane_heap.cpp) applied 24,000 seeded operations to each heap variant, checking each slot and the minimum against an ordered set. With the private root enabled, the original device-memory slot retained its poison value throughout. Both variants passed on the M4 Pro with AddressSanitizer and UndefinedBehaviorSanitizer.

## Selecting the next node with one wave reduction

Normally 32 lanes first select the lowest priority and then select the smallest node index among ties. With `HR_INDEXED_PACKED_MIN`, each lane encodes its full node index and the distance in ordered priority bits from a shared base into a 32-bit unsigned value. The larger the window, the more bits the index needs and the narrower the priority range. After each accepted node, the base moves to put the previous priority about a quarter of the way into the next range. The stored heap keys retain the original binary32 priority and full index.

Inside the range, the encoding preserves the exact order of both fields. Below the range it saturates to zero and above the range it saturates to the largest unsigned integer. Empty lanes also supply the largest integer. If the minimum encoded value is either endpoint, all lanes perform the original two reductions on the full keys. An in-range winner therefore requires just one reduction. A fallback costs three. This handles a decreasing priority, large jumps, and an exact key that happens to encode as an endpoint. [Encoding](priority_band.hpp) · [Kernel](search_core.hpp)

| M4 Pro frozen video windows | Accepted pops | One reduction | Full-key fallback | One-reduction share |
|---|---:|---:|---:|---:|
| First pass (30) | 14,431 | 14,354 | 77 | 99.47% |
| Congested (160) | 152,626 | 152,345 | 281 | 99.82% |

Every accepted 64-bit key, recovered path, edge flag and expansion count matched the independent baseline in all 190 windows. The Metal audit counted actual fast-path selections. A second computation from the accepted key stream and each window's dimensions reproduced the counts in every window. For accepted pops, the two suites together needed 167,773 wave reductions versus 334,114 originally. This excludes the final empty-frontier check on an exhausted search. A host test also checked full-key ordering and recovery on 172,032 sets of 32 keys under AddressSanitizer and UndefinedBehaviorSanitizer. [Device key streams, per-window counts and pins](m4-packed-minimum.zip) · [Boundary and randomized test](check_band.cpp)

The paired StudyPC screen compares the private-root kernel with and without this encoding. It reuses the preceding study's pinned private-root executable as its control, checks both ROCm DLL identities and repeats the full-key audits before timing. The new projection and occasional fallback add instructions whose cost requires measurement. [Serial driver](after-planar.ps1) · [Trial order and checks](root_screen.py)

### Coverage on the complete video route

A private M4 Pro build then measured the projected keys of the **original CPU fine search** while native Metal pricing was enabled. It reset the base for each window and after each successful heuristic rekey, updated it only after accepted pops, and used the compact node number within the clipped window. This numbering preserves the router's layer, row and column tie order. Each represented winner was reconstructed and checked against its original priority and local node. The CPU kept its existing queue and early stopping.

Across 22,397 windows, 638,645,765 of 642,483,206 accepted fine-search pops fit the projection (99.40%). The remaining 3,837,441 reached the upper sentinel. The measurement also recorded 538,927,414 filtered pops, 991 rekeys and 22,578,966 entries drained during rekeys. Those operations are outside the accepted-pop percentage. Window-local node IDs required between 14 and 24 bits. Fine expansions reconciled with the complete phase report. The route matched independent scalar copper, 1,347/1,458 connections, 715,034,267 total expansions and every non-time phase and work field. The complete route measures eligibility in the CPU's ordered stream. The GPU has executed the packed selection on the 190 frozen windows. [Observer](live_band.py) · [Counters and validation](live_band_report.py) · [Every window, complete route and build pins](m4-live-band-video.zip)

### Indexed heaps in the live fine search

A private M4 Pro build substituted the 32 indexed heaps for the CPU radix heap inside the router's fine search. The CPU executed the heap operations in both builds, and Metal supplied native prices. Both builds hashed the complete 64-bit priority and node index after the stale-entry filter and before each expansion. The independent comparison checked the ordered window identities, bounds, counts and per-window SHA-256 digests, including empty windows. On video the router's 37,011 reported searches include 14,601 coarse corridor searches. The trace covers the other 22,410, including 13 with no accepted expansions. [Build transformation](live_queue.py) · [Observer](live_queue_trace.hpp) · [Trace comparison](live_queue_check.py)

| Complete board | Fine-search windows | Accepted keys in identical order | Router connections |
|---|---:|---:|---:|
| ecc83-pp | 35 | 51,968 | 20/20 |
| StickHub | 4,682 | 6,613,875 | 224/226 |
| video | 22,410 | 642,483,206 | 1,347/1,458 |

All six sessions matched the independent scalar copper, saved inputs and rules, and all non-time report and phase fields. The video trace covers the real heuristic changes, stopping decisions and path recovery on this input. This qualifies the queue semantics in three complete host searches with Metal pricing. The device's search implementation has been checked on the 190 frozen windows; whole-video GPU search performance remains open. [Six sessions, per-window digests, device logs, reports and pins](m4-live-indexed-three-boards.zip)

Fresh KiCad 10.0.8 imports of the three indexed-queue sessions reproduced the scalar scores of 20, 224 and 1,347 routed connections on ecc83-pp, StickHub and video respectively, with zero new violations on each. The stripped boards, project rules, copper statistics and off-board results matched their independent references. [KiCad comparisons](m4-live-indexed-checks-kicad.json)

The live host queue also matched the original accepted expansion order on the remaining 26 boards. Across all 29 it reproduced 2,672,978,761 accepted priority and node pairs across 158,631 fine-search windows, including 936 empty windows. All 58 sessions and all non-time report fields matched the independent scalar references. [Every board and both route archives](live-queue-all-boards.md)

## Initializing GPU search state on first use

The original kernel initializes a 24-byte search record for every cell before it starts, even when early stopping leaves most of the window unexplored. The private-root, packed-minimum kernel can instead clear a per-lane bitmap and initialize each record on its first seed or relaxation. Each of the 32 lanes owns the records it updates and its bitmap words, so the operation requires no atomics. The kernel still scans the complete input seed field and reserves the same node array. It reserves extra bitmap space beside each lane's heap. Enable this variant with `HR_INDEXED_LAZY_STATE` in both the native checker and device build. [Implementation](search_core.hpp)

| Captured video windows | Original records initialized | Records initialized on demand | Fewer records | Bitmap bytes cleared across the batch |
|---|---:|---:|---:|---:|
| 30 first-pass windows | 850,556 | 56,063 | 93.41% | 124,672 |
| 160 congested windows | 4,511,868 | 382,934 | 91.51% | 667,136 |

The M4 Pro audit filled every state record with a known byte pattern and the bitmap storage with ones before dispatch. After dispatch, the set of modified records matched the distinct nodes ever offered to the independent CPU queue, bit for bit in every window. Every accepted 64-bit priority key matched in order, as did the recovered paths, edge flags and expansion counts. A host sanitizer test additionally checked row boundaries around widths of 32 and 64, layer transitions, repeated offers and reuse of dirty state across searches. [All device membership masks, traces, per-window counts and pins](m4-lazy-state.zip) · [Independent membership checker](lazy_state_check.py) · [Host boundary test](check_lane_heap.cpp)

The additional bitmap reads, writes and address calculations carry a cost on each relaxation. The [StudyPC screen](after-planar.ps1) compares the unchanged packed-minimum executable against the on-demand candidate with the same inputs and runtime DLLs. Both arms recover and check paths. The comparison measures resident frozen windows. Whole-route timing needs a separate integrated run.

## Can equal-priority batches fill a GPU wave?

Bucketed bidirectional A* expands work from both ends of a search. The authors report an 8.56× geometric mean speedup on their grid workloads against their optimized single-threaded CPU A*. Their result motivates measuring equal-priority work already in HyperRoute's frontier. The reported factor applies to their hardware, graphs and stopping rule. [Khansaa et al., ICS 2026](https://ielhajj.github.io/publications/paper/paper-astar-ics26.pdf)

We replayed the recorded CPU offers and pops for all 190 windows. At the start of a group we counted every distinct pending node with the same binary32 priority as the winner. We then followed the verified accepted key stream until the next accepted node was outside that group. Any new offer to a member removed its eligibility, even if its numeric priority remained unchanged, because the offer can change a parent or path cost. A new group starts at the first ineligible pop. The analysis checks all accepted keys against the independent device stream. [Replay](priority_groups.py) · [Per-window histograms, queue and device hashes](priority-group-counts.zip)

| Original video searches | Groups | Mean tied nodes already queued | Mean consecutive eligible pops | Eligible nodes per 32-lane step | Windows with any consecutive group of at least 32 |
|---|---:|---:|---:|---:|---:|
| First pass | 4,494 | 6.58 | 3.21 | 3.11 | 10 / 30 |
| Congested | 60,414 | 7.17 | 2.53 | 2.47 | 37 / 160 |

At group entry, an online scheduler could observe the number of tied nodes. On 166 first-pass entries it would have seen at least 32; on 119 of those, all of the next 32 accepted nodes still belonged to the group. For the 1,582 such congested entries, only 724 lasted a full wave, and 667 lasted just one pop.

The wide groups are concentrated. In the congested captures, 49,146 of 60,414 groups ended after one pop. Yet 56,349 of the 152,626 accepted pops occurred in groups of at least 32. The step column divides total accepted pops by the sum of each group's length rounded up to waves of 32. It assumes compatible writes and equally costly nodes. Matching priority and membership alone cannot authorize a concurrent relaxation. For a bidirectional candidate, the longest concentrated cases include `w-112.bin`, `w-104.bin` and `w-84.bin`. A reverse state must account for incoming direction and recent vias; the first meeting of two fronts does not establish the forward router's chosen path. An earlier independent complete-video observation found 1.73 eligible nodes per 32-lane step with the ordered, no-new-offer rule. [Whole-video width study](../../search-width/README.md)

Two other literature proposals have direct StudyPC comparisons. Conservative static-edge certificates answered 647,704 of 1,868,071 exact video queries while preserving copper. In that three-board Vulkan screen the complete-video ranges overlapped. A later whole-route diagnostic on a different build clocked 3.821 seconds inclusive over 31,841,761 calls to `edge_blocker`, including cache hits and geometry work called by that function. The fully instrumented run took 407.166 seconds; this measurement does not isolate release-build miss cost. Native HIP coarse-square batching also preserved results, but only a median 107 of 21,108 requests found a precomputed answer ready on demand. The six instrumented searches took longer. For the current router the new evidence supports trying wide-frontier windows selectively on the independent candidate path track, while preserving ordered CPU search for identical output. [Edge clearance experiment](../../edge-cache/README.md) · [Function profile](../whole-profile/README.md) · [Shared coarse work](../live-squares/README.md)

## Passing the seeds directly to the search wave

The on-demand state kernel still scans the input cell array to find initial nodes. The new variant accepts a list of actual seeds for each lane. The host groups the source records by their owning lane, keeps the last cost for duplicate nodes, and orders nodes by their index within each lane. This is the insertion order the previous dense scan produced. Each seed retains its binary32 starting path cost. Its initial queue key still uses the captured heuristic and node index. The dense graph now uses 16 bytes per cell, with eight bytes per seed and 33 additional 32-bit offsets per window. The remaining movement data is still dense. [Host layout](batch.hpp) · [Device initialization](search_core.hpp)

| Captured batch | Cells previously scanned for seeds | Actual seed records read | Original graph and descriptors | Compact graph, descriptors and seeds |
|---|---:|---:|---:|---:|
| 30 first-pass windows | 850,556 | 7,944 | 17,024,800 B | 13,690,088 B |
| 160 congested windows | 4,511,868 | 65,549 | 90,310,320 B | 72,808,360 B |

On M4 Pro Metal, the strict seed-list kernel reproduced the independent ordered CPU/device traces for all 167,057 accepted keys. Every recovered path, window-edge flag, expansion count and dirty-state membership bitmap matched. A host sanitizer test covered weighted and unweighted seeds, repeated nodes, a last write that removes a seed, empty lists, multiple layers, nonzero list offsets and widths crossing lane boundaries. The first Metal build omitted the explicit contraction flag and failed the congested check at w-18.bin. The rebuild with the project's required `-ffp-contract=off` passed both full suites. [Strict and initial build evidence, complete traces and per-window seed counts](m4-seed-list.zip) · [Seed-layout test](check_seeds.cpp)

For the seed-list build, define `HR_INDEXED_SEED_LIST`, `HR_INDEXED_LAZY_STATE`, `HR_INDEXED_PACKED_MIN` and `HR_INDEXED_PRIVATE_ROOT` on both sides of the GPU interface. The queued Radeon comparison uses the prior lazy-state executable as control and reopens its full audits against the original input and runtime hashes. Each arm has seven fresh processes per batch. Each process checks a resident and an upload-inclusive search in alternating order by round. A separate process duration includes startup, capture loading, host packing, initial transfer, both searches and verification. These measurements concern frozen searches. A complete live router also has to produce the current movement graph and preserve the original stopping and budget decisions. [StudyPC driver](after-planar.ps1) · [Process and timing checks](root_screen.py)

### Does seed grouping preserve the live router's frontier order?

A separate M4 Pro whole-route audit took the actual finite-priority source offers in each fine window, grouped them by their prospective GPU lane, and sorted them by window-local node index. It checked each starting path cost bit for bit, mapped the entries back to board coordinates, and inserted their original binary32 priorities into the CPU radix queue. The rest of the search used the existing CPU control and Metal pricing. The reference was the previously captured ordered digest from the original CPU queue in each window.

| Board | Fine windows | Seed offers across windows | Largest seed list in one window | Largest group for one lane | Accepted full keys in identical order |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 35 | 8,068 | 563 | 24 | 51,968 |
| StickHub | 4,682 | 614,834 | 2,497 | 80 | 6,613,875 |
| video | 22,410 | 8,230,737 | 42,491 | 1,351 | 642,483,206 |

Within each individual window on these boards all offered nodes were distinct. Thirteen video windows returned before seed initialization. Every accepted key digest, final canonical session and non-time phase/work field matched the reference. KiCad 10.0.8 imported the three candidate sessions on their saved stripped boards with project rules and reproduced every scalar import metric. This checks live source preparation and host ordering on full boards. The GPU kernel itself has routed the 190 frozen windows. [Source transformation](live_seeds.py) · [Sessions, ordered digests and seed counts](m4-live-seed-lists.zip) · [KiCad comparisons](m4-live-seed-kicad.json)

The grouped seed layout now matches the live scalar route and every ordered fine-search key on all 29 boards. Across 158,631 windows, the 28,996,876 seed offers contained no repeated node within a window. Counting one seed per lane per step gives 84.76% lane fill across the suite and 90.7% on video. These are workload counts from the M4 Pro host audit. All 29 fresh KiCad imports matched their respective scalar imports. [Per-board counts, routes and KiCad results](live-seed-all-boards.md)

### What work remains when a lane receives its seed list?

The device inserts the list into its indexed minimum heap one key at a time. We counted the parent comparisons and upward moves for the same per-lane lists and 64-bit keys on the original frozen inputs. The host check verified the minimum-heap invariant and recovered the complete sorted key set for each lane. [Counter source](seed_heap_work.cpp) · [Every window and input hash](seed-heap-work.csv)

| Capture | Seeds | Nonempty lane lists already in heap order | Parent comparisons | Seeds moving above their initial slot | Parent moves |
|---|---:|---:|---:|---:|---:|
| First pass | 7,944 | 265 / 834 | 11,013 | 3,471 | 5,248 |
| Congested | 65,549 | 670 / 4,991 | 92,462 | 25,916 | 38,476 |

Only 935 of 5,825 nonempty lane lists could be copied in capture order directly into a valid minimum heap. Building the heap on the host could remove those 43,724 parent moves from the GPU, at the cost of preparing the same keys and heap order before transfer. The queued Radeon comparison measures the current seed lists both resident and upload-inclusive. Those measurements will help decide whether changing where the heap is built is worthwhile.

## Predicting which lane owns the next exact minimum

An M4 Pro Metal variant follows the last three winning-lane strides. When all three agree, it predicts one lane and broadcasts that lane’s current full 64-bit root. Every lane votes on whether its own current root is smaller. A finite proposal wins only when all 32 lanes allow it. A rejected proposal falls back to the packed minimum in the same iteration. This includes newly offered nodes, priority decreases and node-index tie breaks. The accepted expansion still performs its original relaxations. Define `HR_INDEXED_PREDICT_LANE` with `HR_INDEXED_PACKED_MIN` for this variant. [Kernel](search_core.hpp)

| Frozen video batch | Accepted pops | Proposals at accepted pops | Certified by vote | Share of proposals certified | Share of all accepted pops |
|---|---:|---:|---:|---:|---:|
| First pass | 14,431 | 10,185 | 9,705 | 95.3% | 67.3% |
| Congested | 152,626 | 49,801 | 46,587 | 93.5% | 30.5% |

The CPU replay reconstructed all 32 roots at each accepted pop. It checked every winner against the original ordered device stream and measured the same-lane predictor and stride thresholds from one through four. We selected three equal strides from these captures, so the percentages describe these same inputs. The native Metal kernel matched the replay’s certified count on every window and recovered every original path, edge flag, expansion count and full key. A successful guess replaces a reduction with two 32-bit broadcasts and a vote. A miss pays for both paths. Measuring that trade-off on the Radeon requires a paired device run. [Independent replay](winner_lane.py) · [All per-window counts, complete Metal traces, source and binary pins](m4-winner-lane.zip)

The paired Radeon lane-prediction comparison is queued behind the seed-list study. Both arms compile the same source with the private root and packed minimum. Only the candidate enables the prediction and vote. Four full trace audits precede seven interleaved resident trials for each arm and capture batch. [StudyPC driver](after-planar.ps1)

## Radeon timings for lane-local roots and packed selection

StudyPC ran two paired screens on the RX 9070 XT with inputs already resident. Each fresh process ran the search twice. Both invocations recovered and checked every path. The measured interval includes kernel dispatch, search, path packing and return transfer. The table gives the median and full range of seven interleaved rounds in milliseconds. The PC remained available for ordinary use.

| Change | Captures | Control warm-up | Candidate warm-up | Control after warm-up | Candidate after warm-up |
|---|---|---:|---:|---:|---:|
| Lane-local heap root | 30 first-pass | 17.598 [16.731–24.784] | 17.477 [17.208–23.912] | 15.859 [15.402–16.098] | 16.467 [16.136–16.613] |
| Lane-local heap root | 160 congested | 57.275 [54.830–59.478] | 58.961 [54.739–61.727] | 49.799 [47.741–72.775] | 51.476 [49.257–52.179] |
| Packed selection over lane-local roots | 30 first-pass | 23.424 [17.363–23.860] | 23.396 [17.450–59.608] | 16.232 [16.106–16.611] | 16.743 [16.201–18.585] |
| Packed selection over lane-local roots | 160 congested | 60.206 [54.188–70.759] | 60.195 [56.553–61.360] | 51.046 [49.023–53.745] | 52.488 [51.189–54.141] |

The lane-local heap root took longer on the first-pass captures in every post-warm-up trial than any control trial. Its congested range overlapped the control, including a 72.775 ms control run. The packed selector reused the preceding candidate executable as its control. Both of its post-warm-up ranges overlapped their controls. Although packed selection reduced the number of reductions in the Metal audit, these Radeon screens show no resolved improvement on the two frozen workloads. All eight audit streams matched the independent full keys, and both variants retained the original paths and expansion counts. [Lane-local trials and audits](studypc-private-root.zip) · [Packed-selection trials and audits](studypc-packed-min.zip)

## How many fine expansions can the existing net batches overlap?

The M4 Pro traced the actual net batches in one complete video route. Keeping the original batch boundaries and the window order within each net, 642,483,206 serial fine expansions reduce to 605,198,614 steps when every net in each batch can advance independently. Lockstep windows require 617,669,627 steps. These correspond to 1.062× and 1.040× in an equal-cost expansion model with unlimited workers. Only 538 of the 2,619 batches contained multiple nets, and the three late phases ran entirely outside those batches. The calculation excludes coarse search, host work, validation, transfers and dispatch. It measures concurrency exposed by the existing schedule. Larger improvements require reducing the cost of each search, changing which work can safely overlap, or both. [Per-phase counts and complete ordered trace](video-batches.md)

## On-demand node initialization on Radeon

The candidate initializes each node when a lane first offers it. StudyPC used the pinned packed-minimum kernel as its control. Four audits matched the 190 original paths, edge flags, counts and full ordered key streams. The RX 9070 XT ran seven shuffled rounds per arm and capture batch with resident inputs. Each cell gives median milliseconds [minimum–maximum]. [All 28 rows, four audits and pins](studypc-lazy-state.zip)

| Capture batch | Control warm-up | On-demand warm-up | Control after warm-up | On-demand after warm-up |
|---|---:|---:|---:|---:|
| 30 first-pass windows | 23.537 [17.713–23.956] | 25.103 [19.017–25.763] | 16.722 [16.329–17.766] | 18.085 [17.791–47.340] |
| 160 congested windows | 61.039 [59.346–64.003] | 64.072 [58.606–79.056] | 54.631 [49.004–67.418] | 55.331 [54.196–62.322] |

Every first-pass candidate run after warm-up took longer than the slowest control. The congested ranges overlapped. Avoiding the initial dense state writes also adds a membership check during relaxation.

## Synchronization after marking a node expanded

The 32-lane device search usually fences device memory immediately after setting the winning node's expanded flag. The following track relaxations read its cost, incoming direction and distance since a via. They write other nodes and do not read the source's expanded flag. One variant omits this fence and retains the barriers before via processing and before selecting the next expansion. Each wave owns its window's state. [Kernel](search_core.hpp)

On the M4 Pro, the variant kept all 167,057 ordered full keys, recovered paths, edge flags and expansion counts on the 190 frozen windows. There was one fewer explicit barrier on each of 14,401 first-pass and 152,466 congested nonterminal expansions. The terminal pops return before this instruction. The paired Radeon screen reuses the packed control, its proven traces and the same runtime. It measures whether omitting the barrier saves elapsed time. [Complete Metal output and build settings](m4-expanded-fence.zip) · [StudyPC driver](after-bitmap.ps1)

## Radeon sparse seed lists, including preparation and transfer

The RX 9070 XT ran seven shuffled rounds per arm and capture batch. Within each fresh process, the two passes alternated order by round. The resident interval begins with the inputs already on the device. The upload interval also transfers descriptors, graph cells and the candidate's seed list. Both intervals include search, packing and returning paths. Process time covers startup, reading the captures, host preparation, allocation, both passes, validation and exit. All values are median milliseconds [minimum–maximum]. [All 28 processes, both passes, paths and full trace audits](studypc-seed-list.zip)

| Capture batch | Interval | Dense seed scan | Sparse seed lists |
|---|---|---:|---:|
| 30 first-pass | Resident | 19.102 [17.979–27.213] | 18.588 [16.401–25.087] |
| 30 first-pass | Upload included | 19.753 [19.465–27.174] | 19.283 [18.225–55.029] |
| 30 first-pass | Entire process | 1914.148 [1731.718–2050.503] | 492.585 [459.595–536.638] |
| 160 congested | Resident | 60.794 [56.592–83.677] | 58.187 [50.984–67.401] |
| 160 congested | Upload included | 70.157 [59.870–91.444] | 67.811 [55.720–75.347] |
| 160 congested | Entire process | 2008.345 [1832.707–2039.288] | 956.789 [928.466–1052.591] |

The two new candidate audit streams matched the archived control and CPU-verified full keys for all 190 windows. All measured passes recovered the original paths, counts and edge flags. The resident and upload-inclusive ranges overlapped on both workloads. The process ranges separated on both, with most of the difference outside the two measured passes. The process clock combines input handling, device initialization, host-side checks and teardown, so this screen cannot assign that difference to a single stage. A live route does not launch a fresh replay process per batch.

## Radeon winning-lane prediction

StudyPC compared the packed minimum with the same source built to predict a lane after three equal strides. Each prediction still needs a vote against all current roots before the search can expand that node. Both arms recovered all paths and edge flags, and their four audit streams reproduced every accepted key in the original order. The table gives median milliseconds [full range] for seven interleaved rounds. [All 28 resident trials and four full audits](studypc-winner-lane.zip)

| Capture batch | Control warm-up | Prediction warm-up | Control after warm-up | Prediction after warm-up |
|---|---:|---:|---:|---:|
| 30 first-pass windows | 17.662 [17.392–46.836] | 23.645 [17.293–47.598] | 16.716 [16.074–35.758] | 16.483 [16.056–58.195] |
| 160 congested windows | 57.265 [56.721–59.983] | 60.223 [54.819–99.266] | 52.202 [49.717–101.592] | 51.001 [49.553–55.236] |

All four timing comparisons overlapped. The high fraction of successful predictions on the M4 first-pass audit did not resolve a Radeon speed advantage.

### Deferring the expanded-flag fence on the RX 9070 XT

The candidate and pinned control matched all 167,057 ordered keys and all 190 captured paths. The candidate removes the dedicated expanded-flag barrier from 166,867 nonterminal pops. Each arm ran seven interleaved rounds. Values are milliseconds per captured batch, median [full range]. The machine was available for normal use.

| Video windows | Interval | Packed control | Deferred fence |
|---|---|---:|---:|
| 30 first-pass | Warm | 23.550 [17.701–23.885] | 23.116 [16.838–25.102] |
| 30 first-pass | Resident | 16.639 [16.527–16.860] | 15.859 [15.804–24.429] |
| 160 congested | Warm | 59.133 [55.148–61.893] | 57.752 [55.642–59.762] |
| 160 congested | Resident | 49.967 [48.745–53.014] | 48.439 [47.915–50.176] |

Both resident ranges overlap. This measures the frozen search kernels. [All 28 trials, ordered traces and settings](studypc-expanded-fence.zip)
