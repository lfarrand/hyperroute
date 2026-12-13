# Consecutive fine expansions on Metal in a complete video route

On the M4 Pro, 36 dispatches supplied 319 live negotiation expansions and 854 second-chance expansions. In 702 of those expansions the accepted priority and node ID were absent from the input queue. The kernel had to generate that key, insert it and select it later. Both the independent capture route and the route that used the device updates reproduced all 22,410 original ordered search digests and mode records, the scalar session and every non-time routing field. Two fresh KiCad 10.0.8 imports reproduced 1,347 of 1,458 connections and zero new violations. [Raw inputs, independent answers, live route, source and image pins, imports and per-slice results](m4-patch-frontier.zip)

## What each side did

We used the earlier six expansion-weighted windows and twelve chronological holdouts. Each window supplied two slices, starting at accepted pop 8,193 and three quarters of the way through the window. The second position comes from the previous trace and serves as a diagnostic sampling point. For each slice the current queue minimum located a tile-aligned 72×72 patch across four layers. The initial queue contained the current key and up to 255 more keys from a copy of the actual heap. The first excluded key certified a lower bound on the unseen queue. The spatial patch and queue used only information already available at the handoff. [Capture transformation](patch_frontier.py) · [Original window selection](node_access.py)

The device received the live labels, static cell flags, history, occupancy, corridor and forbid maps, raw via owners and memo records, block occupancy, disk spans, active heuristic estimates and search constants. Preparing the estimates consulted the original heuristic while preserving the host's square-cache entries. A single Metal thread selected minima and performed fresh planar and via relaxations, updated parents and labels, followed resident parents for via spacing, performed the original via memo and occupancy checks, and applied pathmax. It stopped at 128 accepted expansions, an unavailable input, a geometry callback, an external queue bound, a goal or an empty queue. Each invocation had private scratch state. Only completed expansions were returned, including their ordered pushes and heuristic-cache touches. [Metal implementation](patch_frontier.metal) · [Device dispatch](patch_live.mm)

The running router committed each returned expansion in order. It used the device's queue keys, labels, via-check count and memo writes, and reproduced the original heuristic cache touches. Its host heap mirrored pushes and checked each popped minimum against the already returned device key. The CPU executed the rest of each search and recovered the final paths. A separate capture stored all 128 reference pops and their generated keys and labels for every slice. The standalone device checker dispatched with the initial state before opening the reference answers. An independent reader rebuilt the heap with Python, checked pathmax from the float costs, joined via cache misses to the earlier callback trace, and reconciled each result with the live commits. [Live integration](patch_live.py) · [Standalone checker](patch_frontier_check.mm) · [Independent reader](patch_frontier_evidence.py)

| M4 video, 18 dispatches in each phase | Negotiation | Second chance |
|---|---:|---:|
| Accepted device expansions | 319 | 854 |
| Accepted per dispatch, median [full range] | 5 [0–128] | 15.5 [1–128] |
| Dispatches with at least two accepted nodes | 12 | 14 |
| Accepted expansions on the twelve holdout slices in each phase | 275 | 482 |
| Accepted keys absent from the initial queue | 98 | 604 |
| Improving offers pushed | 712 | 2,169 |
| Via offers among those pushes | 245 | 632 |
| Via-site requests / fresh decisions | 175 / 84 | 617 / 127 |
| Priorities raised by pathmax | 0 | 446 |
| Changes from valid to invalid in the recent-via cache | 0 | 2 |
| Bytes supplied as search input | 15,770,304 | 15,770,304 |

## What stopped the search

Five dispatches reached 128 expansions. Three stopped at a geometry callback. Of the other 28, the reconstructed next queue minimum lay outside the patch in 25 cases (13 negotiation, 12 second chance). In the remaining three, the minimum was inside and a required input was outside. The external queue bound never stopped a sampled dispatch. An outside minimum can require a label read even if the original router later discards it as stale.

Those 25 exits motivated the sparse layout below. In the fixed-patch diagnostic the host copied the heap, supplied 876,128 input bytes per dispatch, prepared estimates for the patch, synchronised, and maintained a host mirror. Multiplying the slice counts by a device rate would omit those costs. The 36 slices cover 1,173 of video's 642,483,206 accepted fine expansions. A StudyPC speed candidate still needs to charge setup, transfers, queue ownership, fallback and the backward search across complete routes. [StudyPC mode and integration budgets](frontier-mode-budget.md)

## Original correctness runs

These single-worker M4 runs used the video DSN and project rules from the independent scalar set. The router's reported seconds are retained for provenance. The correctness harness did not record process wall time or interleave timing arms. The standalone replay supplied each slice's saved state and had no whole-route timing.

| M4 diagnostic | Negotiation (s) | Second chance (s) | Within-run sum (s) | Whole router report (s) |
|---|---:|---:|---:|---:|
| Independent CPU expansion and capture with Metal pricing | 83.253 | 18.976 | 102.230 | 119.903 |
| Live device prefixes with host continuation | 81.455 | 18.812 | 100.266 | 117.536 |

## Sparse tiles selected from the pending queue

A second complete M4 video route used the same 36 handoffs, queue bound, cell budget and 128-expansion limit. The host selected up to 40 distinct 8×8 tiles in pending-key order and filled the remaining slots in Manhattan rings around those tiles. The 81 tile IDs added 324 bytes to each 876,128-byte input. Every site and label word common to the fixed and sparse layouts matched. Each expansion committed by the router matched the independent CPU capture, including the generated priorities, labels and via-cache writes. All 22,410 ordered window digests and modes, the canonical session and every non-time report field matched. A fresh KiCad 10.0.8 import reproduced 1,347 routed connections and zero new violations. [Tile selection](patch_tiles.py) · [Inputs, device outputs, source and image pins, complete route and fresh import](m4-priority-patch-tiles.zip)

| Across the same 18 dispatches per phase | Negotiation | Second chance |
|---|---:|---:|
| Expansions committed, fixed → sparse | 319 → 773 | 854 → 1,426 |
| Expansions on chronological holdouts, fixed → sparse | 275 → 608 | 482 → 1,023 |
| Sparse expansions per dispatch, median [range] | 19 [0–128] | 124 [0–128] |
| Accepted keys absent from the input queue | 218 | 799 |
| Improving offers / via offers among them | 1,882 / 406 | 3,613 / 1,035 |
| Via-site requests / fresh decisions | 499 / 206 | 1,109 / 79 |
| Pathmax clamps / via-cache invalidations | 0 / 0 | 515 / 4 |

Of 36 paired slices, 24 ran further on device, seven tied and five shortened. At the first sampling point the negotiation slices in windows 10,066 and 17,545 fell from 34 and 35 committed expansions to zero. In second chance the first slices of windows 20,027 and 20,752 fell from 128 to 42 and 120 respectively. The later slice of window 20,032 fell from one to zero.

Every next queue minimum was resident at the spatial exits. Thirteen dispatches stopped on missing input at a local minimum, seven at a geometry callback, three during a parent walk and one at the external queue bound. Twelve reached 128 expansions. The router reported 82.147 s negotiation, 18.822 s second chance, 100.968 s for their within-run sum and 118.322 s for the whole route. This single M4 correctness run supplies no interleaved process timing. The cost of host preparation, transfers, synchronisation and queue mirroring still needs to fit the StudyPC phase budgets.

### First missing read at a resident minimum

The archived inputs and the independent CPU answers identify the first missing read at all 16 exits involving an unavailable cell or parent. A separate untimed Metal replay on M5 Max recorded the actual failing lookup. All 16 coordinates, lookup types, stop codes and complete committed outputs agreed with the reconstruction. [Per-slice addresses and byte estimates](m4-priority-tile-misses.json) · [Reader](patch_tile_misses.py) · [Native cross-check](test_patch_tile_misses.py)

| First unavailable input | Negotiation | Second chance |
|---|---:|---:|
| Occupancy inside the via clearance disk | 5 | 0 |
| Block occupancy before scanning the disk | 2 | 1 |
| Adjacent planar cell | 2 | 3 |
| Label on the parent chain | 0 | 3 |

Both negotiation slices that lost their entire device prefix stopped on the via disk. This suggests supplying a separate read-only occupancy layer around the writable search tiles. For each of the 36 original tile layouts we counted the distinct additional 8×8 tiles required to cover the five-cell via radius anywhere in the writable tiles. A tile ID, a block occupancy word and 64 aggregate occupancy words would cost 264 bytes per extra tile for these search modes. The added payload per dispatch would be 29,436 bytes [13,992–83,160] in negotiation and 24,684 bytes [13,728–87,384] in second chance (medians and full ranges). These are input sizes. Building the extra tiles, looking them up and transferring them still need timing. The first-miss counts identify eight immediate via stalls. How far the search would proceed after those reads requires another integrated candidate.

## Supplying the missing via occupancy in the live search

A third complete M4 video route kept exactly the same writable tiles and pending keys. For every writable cell it supplied the blocks and occupancy words within reach of its via clearance disk. The extra tiles were read-only. The device accessed them only when the usual writable-tile lookup missed during a via check. The added payload matched the prediction byte for byte on all 36 dispatches, totalling 723,360 bytes in negotiation and 707,256 bytes in second chance. Every original writable input and 54,784 additional cell slots shared with the fixed capture matched. [Source transformation](patch_occupancy_halo.py) · [Input verifier](patch_halo_evidence.py)

| Same 18 dispatches in each phase | Negotiation | Second chance |
|---|---:|---:|
| Committed expansions, sparse → sparse plus occupancy | 773 → 1,166 | 1,426 → 1,446 |
| Chronological holdouts | 608 → 937 | 1,023 → 1,023 |
| Expansions per dispatch with added occupancy, median [range] | 58.5 [0–128] | 124 [0–128] |
| Accepted keys generated after handoff and absent at entry | 234 | 819 |
| Via requests / fresh decisions | 875 / 535 | 1,129 / 95 |
| Pathmax clamps / via-cache invalidations | 0 / 0 | 534 / 4 |

All eight slices previously stopped by via occupancy advanced. The two negotiation slices that had made zero progress reached 40 and 128 expansions. The other 28 slices retained their original committed lengths. Second chance gained 20 expansions in one calibration slice. Its twelve holdout slices gained none, and nine of its 18 dispatches already reached the 128-pop observation limit. The remaining second-chance exits were four missing inputs at resident minima, three parent walks and two geometry callbacks. Negotiation stopped on seven geometry callbacks, five missing inputs and one external queue bound, and reached the limit five times. Those counts give reasons to handle geometry and parent reads separately in the next design. They cannot estimate the length of a search beyond the observation limit.

All 22,410 ordered digests and modes, the independent scalar copper and every non-time report field matched. Every committed row matched the original independent 128-pop CPU answer at its slice. A fresh KiCad 10.0.8 import reproduced the scalar result of 1,347 routed connections and zero new DRC violations. The single correctness route reported 80.958 s negotiation, 18.754 s second chance, 99.712 s summed within that route and 117.075 s whole router time. The corresponding process wall time was unmeasured. [Raw inputs and outputs for all slices, source, images, logs, complete session, report and import](m4-patch-occupancy-halo.zip)

## How far the capped dispatches continued

Five negotiation dispatches and nine second-chance dispatches had exhausted the 128-pop observation limit. A new complete M4 Pro video route raised the limit to 1,024 for those 14 slices alone. The other 22 slices ran on the host. At each selected handoff, every input byte matched the earlier occupancy-extended capture, including the original 256-key queue limit. All 14 advanced beyond 128, and all stopped before 1,024. This selection measures the previously unknown tail of the capped cases. It favours the dispatches that already ran furthest. [Transformation](patch_long_prefix.py) · [Per-slice results, raw outputs, source, images, complete sessions and fresh imports](m4-long-patch-prefix.zip)

| M4 video, capped slices only | Negotiation | Second chance |
|---|---:|---:|
| Dispatches, including chronological holdouts | 5 (4 holdouts) | 9 (7 holdouts) |
| Committed expansions, old limit → extended limit | 640 → 1,766 | 1,152 → 2,415 |
| Extended expansions per dispatch, median [full range] | 305 [151–724] | 259 [138–375] |
| Expansions on those chronological holdouts | 512 → 1,042 | 896 → 1,825 |
| Accepted keys absent from the input queue | 1,086 | 1,436 |
| Via requests / fresh decisions | 1,514 / 1,215 | 1,799 / 54 |
| Pathmax clamps / via-cache invalidations | 0 / 0 | 765 / 5 |

In negotiation, three stopped at the first excluded queue key, one needed data outside the writable tiles for a resident minimum, and one reached a geometry callback. In second chance, two stopped at the queue bound, three needed parent-chain data, one reached a geometry callback, two needed data for a resident minimum and one needed a minimum outside the writable tiles. Enlarging the input queue alone could address only five of these 14 exits.

A separate full route ran the original CPU expansion loop and recorded the next 896 reference expansions for each selected slice. Joining those answers to the original 128 gave 1,024 independent rows per slice. Every committed key, improving offer, updated label and via-cache result matched. The reader also checked each live commit, pathmax, the original callback trace, all 22,410 ordered digests and mode records, canonical copper and all non-time work. Both fresh KiCad 10.0.8 imports reproduced 1,347 of 1,458 routed connections and zero new violations. The original capture contains the inputs, which the new archive references by SHA-256. [Independent reader](long_prefix_evidence.py) · [Original inputs](m4-patch-occupancy-halo.zip)

| M4 correctness route | Negotiation (s) | Second chance (s) | Within-run sum (s) | Whole router report (s) |
|---|---:|---:|---:|---:|
| Live extended dispatches | 81.395 | 18.732 | 100.127 | 117.515 |
| Independent CPU continuation capture with Metal pricing | 78.002 | 18.565 | 96.567 | 113.811 |

These diagnostics used one routing worker. Process wall time was unmeasured.

### What the host would have to move

The live host still mirrored every heap operation. We replayed the actual ordered operations through the last committed expansion, including stale pops. We then removed a prefix of the original sorted queue and inserted just the generated keys still pending. Both methods left the identical multiset of pending keys on every slice, including duplicate keys. Unseen host entries stay in place. This establishes queue content only. A live handback must also preserve the radix heap's last-popped key, the original heuristic touches, labels, phase counters and fallback.

| Heap operations across the selected dispatches | Negotiation | Second chance |
|---|---:|---:|
| Mirrored pops / pushes | 1,895 / 6,290 | 2,817 / 5,999 |
| Original entries to retire / generated entries to insert at exit | 806 / 5,201 | 1,189 / 4,371 |
| Generated push/pop pairs that cancel inside the dispatch | 1,089 | 1,628 |

The larger cost is supplying the patch again at each handoff. The five negotiation dispatches received 4,485,484 bytes and the nine second-chance dispatches received 8,083,164. To price a fresh upload, we divided each original StudyPC trial's integration allowance under prior-net placement by its eligible pop count. We assigned that uniform per-pop allowance to the expansions actually committed in these 14 slices. The model assumes a 3× eligible fine search and a 2× block-grid backward stage. It spends the entire remaining allowance on input transfer.

| StudyPC HIP design budget, median [three-trial full range] | Negotiation | Second chance |
|---|---:|---:|
| Integration allowance per eligible pop (ns) | 7.61 [7.53–7.76] | 10.13 [10.04–10.44] |
| Required fresh-input bandwidth for these slices (decimal GB/s) | 333.8 [327.2–337.3] | 330.4 [320.7–333.3] |

These are conditional bandwidth requirements. The clocks measure whole windows on StudyPC and the byte counts come from the actual M4 handoffs. Packing, dispatch, returns and synchronisation would all consume some of the same allowance. The next candidate should retain board fields and the frontier across dispatches and account for the bytes that really change. The archive includes the calculation for each of the six original CPU/HIP trials with negotiation, second chance, their within-run sum and whole process time. [Original StudyPC clocks and placement policies](frontier-handoff.md#when-to-start-a-fresh-device-search)

## Compact uploads and reuse within the same window

In a full M4 route, the host grouped each field of an 8×8 tile into 64 words. It sent a constant, palette and packed indices, or literal values, whichever used fewer payload words. The second handoff in a window could refer to the same tile, layer and field in the first snapshot after checking every word for equality. All modes used a 12-byte descriptor. Metal decoded the packet, copied the dense reconstruction into private device scratch and ran the original search in the same command buffer. The immutable first snapshot remained available until the second dispatch. The diagnostic compared every reconstructed word on the device's shared memory against its original host input. [Host encoder](patch_plane_packet.hpp) · [Metal decoder](patch_plane_decode.metal) · [Live integration](patch_plane_transfer.py)

| M4 video, 18 dispatches per phase | Negotiation | Second chance |
|---|---:|---:|
| Dense input bytes | 16,499,496 | 16,483,392 |
| Encoded bytes with no previous snapshot | 5,990,460 | 5,194,452 |
| Actual packet bytes, including descriptors | 5,960,444 | 5,171,504 |
| Bytes saved by referring to the previous snapshot | 30,016 | 22,948 |
| Packet / dense bytes on twelve chronological holdout slices | 4,010,876 / 10,963,848 | 3,416,840 / 10,935,072 |
| Bytes for search labels, including their descriptors | 3,805,084 | 3,952,200 |
| Bytes for heuristic estimates, including their descriptors | 1,400,928 | 521,936 |

Encoding reduced input by 63.9% and 68.6%. Reusing nonconstant fields from the preceding snapshot saved another 0.50% and 0.44% of the encoded input. Each pair was deliberately sampled at pop 8,193 and three quarters through its window. Adjacent dispatches could have different spatial overlap. Search labels account for 64% and 76% of the actual transfer. They include the cost, parent, generation and packed flags of every staged node.

Across the *same 14 longer prefixes* as the preceding study, the full packets occupied 1,668,464 bytes in negotiation and 2,428,100 in second chance. The StudyPC HIP bandwidth requirement under the same uniform per-pop integration allowance fell from 333.8 to **124.2 GB/s [121.7–125.5]** and from 330.4 to **99.3 GB/s [96.3–100.1]**. Those figures assume 3× eligible fine search and 2× block-grid backward search. They allow all remaining integration time for the input alone. The host still prepared and scanned the dense state. The GPU still wrote the entire snapshot, then copied 32,982,888 bytes locally across both phases before searching. The host also mirrored queue changes and read the audit results. This run measured actual packet lengths on shared-memory Metal. Discrete-device transfer and complete-route speed remain to be measured on StudyPC.

All 36 reconstructed inputs and full device outputs matched the respective saved originals byte for byte. The router committed all 2,292 negotiation and 2,709 second-chance expansions with exactly the earlier keys, pushes, via counts and heuristic probes. All 22,410 ordered digests and modes, the independent scalar session and every non-time report field matched. A fresh KiCad 10.0.8 import reproduced 1,347 routed connections and zero new DRC violations. The correctness route reported 80.831 s negotiation, 18.802 s second chance, 99.633 s within-run sum and 116.928 s whole router time. Process wall time was unmeasured. [36 packets, source, image, full route, fresh import and six per-trial StudyPC budgets](m4-plane-transfer.zip) · [Independent reconstruction](plane_packet_evidence.py)

## Which search labels need to cross at handoff?

On M4 Pro, a complete video route sent the cost, parent, generation, direction and via distance of a staged node only when its generation matched the current search. For an older label, the host supplied constants for those search-local fields, cleared the expanded bit and preserved the net flags and padding. Six obsolete slots still carried net flags in second chance. The device checked the generation of every resident queue entry it removed and every resident parent it followed. It decoded each standalone packet directly into mutable private search memory. This removed the dense host snapshot copy, the retained first snapshot and a device-to-device copy totalling 32,982,888 bytes over 36 dispatches. The host still gathered and encoded all tiles and the GPU still wrote the dense search memory. [Source transformation](patch_current_labels.py)

| M4 video, 18 dispatches per phase | Negotiation | Second chance |
|---|---:|---:|
| Staged node slots carrying current labels / total slots | 201,933 / 373,248 (54.1%) | 184,559 / 373,248 (49.4%) |
| Label bytes including descriptors, previous → current packet | 3,805,084 → 2,594,320 | 3,952,200 → 2,449,840 |
| All input bytes, previous → current packet | 5,960,444 → 4,774,916 (−19.9%) | 5,171,504 → 3,673,268 (−29.0%) |
| All input bytes on 12 chronological holdout slices per phase | 4,010,876 → 3,221,840 | 3,416,840 → 2,345,444 |
| Exact committed expansions, of which on holdouts | 2,292 (1,467) | 2,709 (1,952) |

The independent reader derived the expected input from each original capture, decoded every packet and checked all output hashes against the earlier live answers. All 22,410 ordered window digests and modes, the canonical session and every non-time logical report field matched. A fresh KiCad 10.0.8 import on the original stripped project reproduced 1,347 of 1,458 routed connections and zero new violations. The single correctness route reported 81.142 s negotiation, 18.923 s second chance, 100.064 s summed within the route and 117.339 s whole router time. Process wall time was unmeasured. [Source, image, all packets and device answers, raw session, phases and fresh import](m4-current-labels.zip) · [Independent reader](current_label_evidence.py)

For the same five long negotiation prefixes and nine long second-chance prefixes, the input alone would now require **86.0 GB/s [84.3–86.9]** and **65.9 GB/s [64.0–66.5]** respectively under the three StudyPC HIP budgets. Each budget assumes 3× eligible forward search and 2× block-grid backward search and assigns the whole remaining allowance to transfer. The archive retains all six original CPU/HIP trial times and the calculation per trial. Even giving label transport zero cost leaves **44.7 GB/s [43.8–45.1]** and **18.2 GB/s [17.7–18.4]** for the other fields on those slices. For that lower bound, subtract every label byte including its descriptor before applying the same budget. Longer ownership or retaining the board and heuristic inputs is necessary to reduce this cost further than label coding alone can achieve. Time for gathering, encoding, dispatch, return and host queue updates still has to fit the phase allowance on StudyPC.

### The ceiling on StudyPC's actual Radeon link

Windows reported both the current and maximum link for the RX 9070 XT as PCIe 5.0 ×16. With 32 GT/s per lane and 128b/130b encoding, the one-way ceiling is 63.02 GB/s before packet overhead. All three HIP trials put both phase requirements above this ceiling under the same uniform per-pop allocation. This answers a narrower question than a full-route benchmark: could a separate fresh upload for each of these longer prefixes fit the modelled allowance, even on a perfect link? [Device query, returned properties, original phase/whole trial times and per-trial calculations](studypc-current-label-link.json)

| Across the selected prefixes, median [three-trial range] | Negotiation, five prefixes | Second chance, nine prefixes |
|---|---:|---:|
| Actual input bytes | 1,156,132 | 1,611,948 |
| Further bytes that must be avoided at the link ceiling | 309,379 [292,277–318,210] | 70,425 [23,798–83,648] |
| Further reduction in input | 26.8% [25.3–27.5%] | 4.4% [1.5–5.2%] |
| Actual committed pops | 1,766 | 2,415 |
| Required committed pops if input size stays fixed | 2,412 [2,364–2,437] | 2,526 [2,452–2,548] |

For each original trial, multiply the allowance in ns/pop by its selected pop count and 63.02 bytes/ns to get the byte ceiling. Alternatively, divide the actual bytes by the trial's bytes allowed per pop and round up. Both calculations spend all the available time on input. Protocol traffic, host preparation, kernel launches, return traffic and queue reconciliation make the limits tighter. Starting with state already on the device or overlapping transfers with independent work changes the accounting and needs a complete-route measurement.

### Extending the five searches that reached the excluded queue key

A new complete M4 video route supplied up to 1,024 ordered keys on the five handoffs previously stopped by the 256-key boundary. Four were chronological holdouts. The extractor reads the below-pivot heap and ascending radix buckets until it has the required prefix and the first excluded key. It leaves the host heap intact. Tile placement still uses only the original 256 keys. Every other staged word matched the previous input. The extra keys cost 32,160 encoded bytes across these five handoffs. The other dispatches ran on the host in this route. [Source](patch_queue_prefix.py) · [Independent comparison with original CPU continuations](queue_prefix_evidence.py)

| Window / handoff | Phase | Holdout | Committed expansions, 256 → 1,024 keys | Original heap entries examined / available | New stopping point |
|---|---|---|---:|---:|---|
| 8,321 / first | Negotiation | Yes | 151 → 155 | 1,283 / 12,875 | Geometry callback |
| 11,422 / first | Negotiation | Yes | 350 → 350 | 2,304 / 19,831 | Minimum outside writable tiles |
| 14,532 / first | Negotiation | Yes | 236 → 789 | 15,553 / 15,553 | Dependency outside writable tiles |
| 20,100 / later | Second chance | Yes | 199 → 499 | 1,069 / 60,132 | Minimum outside writable tiles |
| 20,411 / first | Second chance | No | 359 → 748 | 1,463 / 21,826 | Minimum outside writable tiles |

The extractor examined 21,672 of 130,217 heap entries. Each dispatch received the original 256 keys followed by the exact old exclusion key and the newly supplied suffix. In one negotiation window the extractor had to scan the entire heap. All 2,541 committed expansions matched the independent 1,024-row CPU continuations, including every improving offer, label and via-cache result. The 22,410 full-route ordered digests and modes and every non-time logical report field matched. A fresh KiCad 10.0.8 import matched scalar with 1,347 routed connections and zero new violations. The correctness route reported 80.761 s negotiation, 18.749 s second chance, 99.510 s summed within the route and 116.893 s whole router time. Process wall time was unmeasured. [Inputs and device results, raw session, source, binary and fresh import](m4-queue-prefix.zip)

Replacing just these five measurements in the fourteen-prefix calculation gives 2,323 negotiation expansions for 1,175,428 bytes and 3,104 second-chance expansions for 1,624,812 bytes. Nine cases use their preceding measurements. The conditional HIP input requirements become **66.5 GB/s [65.2–67.2]** and **51.7 GB/s [50.2–52.1]**. At the theoretical PCIe ceiling the negotiation transfers alone exceed the sampled allowance by 0.978 µs [0.621–1.162] in total. Second chance has 5.657 µs [5.388–6.609] left **across all nine dispatches** for everything beyond that ideal transfer. These comparisons assume the same 3× fine search, 2× block-grid backward search and per-pop integration budget. Enlarging the queue again would leave all five new stopping conditions in place. The measured exits favour bringing the missing board inputs to the device and retaining them over more expansions.

### Measuring those handoffs on discrete Radeon hardware

The HIP diagnostic uses the same five queue-bound inputs and ordered search as the M4 test. It keeps growable packet, decoded input, heap and answer buffers on the RX 9070 XT. At each handoff it uploads the encoded input, decodes and expands on the GPU, retrieves the two-word result header and copies back the committed label and heuristic-probe rows. The host applies those rows to the router. The diagnostic records host gathering, packing, allocation, upload, return, synchronization and elapsed handoff time. The decode and search event times are nested inside the host interval. The outer interval includes writing the audit captures. [Source preparation](radeon_prefix.py) · [Device execution](radeon_prefix_run.hip) · [Host integration](radeon_prefix_host.cpp)

The translated kernel decoded all five saved packets and reproduced their device answer bytes in a C++20 arithmetic test. The Windows build and both live StudyPC measurements are recorded below. A second diagnostic uses the same executable and HIP pricing, and brackets the original CPU expansion loop at the exact first and last expansion of each sampled device prefix. [Translation test](test_radeon_prefix.py)

### How many writable tiles can 1,024 exact expansions require?

The independent CPU continuations give a lower bound on writable storage. Each accepted node sets its expanded flag, and each improving offer writes a destination label. We counted distinct nodes and their 8×8 tiles for prefixes of 128, 256, 512 and 1,024 expansions. The original packet supplies 81 XY tiles with all four layers. The counts omit legality reads, rejected offers, parent walks and via-site cache writes. They describe what the original CPU work actually wrote. A router cannot use the future writes as a placement rule. [Per-prefix results for all 14 samples](m4-prefix-writes.json) · [Reader](prefix_writes.py)

| At 1,024 expansions, median [range across samples] | Negotiation, 5 prefixes | Second chance, 9 prefixes |
|---|---:|---:|
| Distinct writable node labels | 3,246 [1,941–4,189] | 2,308 [1,226–3,023] |
| Distinct XY tiles | 53 [48–61] | 43 [24–168] |
| Required XY tiles missing from the original 81 | 13 [0–27] | 5 [2–111] |
| Distinct (layer, tile) pairs carrying a label write | 162 [104–196] | 104 [43–403] |

One held-out second-chance case exceeds the 81-tile limit even with perfect placement. The later handoff in window 19,950 needed 20 tiles through 256 accepted pops, 101 through 512, and 168 through 1,024. Its first write outside the actual input occurred at pop 331. The previously measured device search had stopped at a missing parent after 325 pops. Supplying that parent could extend the run by at most five further expansions before writes need another tile. This window gives a concrete test for growing or replacing writable tiles during a dispatch. In the other 13 cases, label writes alone fit within 81 perfectly chosen tiles. Their actual input and read requirements still depend on the causal placement and routing state.

### Returning the live radix heap after a device prefix

A complete M4 route applied the five GPU prefixes without pushing every improving offer to the host radix heap. The device tagged queue entries by origin and marked which generated offers remained pending at the last completed expansion. A partially attempted expansion could neither retire an original key nor cancel a surviving offer at handback. The device also returned the pop sequence, including stale entries. The host used it to preserve the original heuristic calls and expansion order. At exit the host removed the retired original prefix, advanced its radix pivot where necessary, and inserted the surviving generated offers. This preserved duplicate keys. [Source transformation](patch_heap_handback.py)

| Five M4 dispatches | Negotiation (3) | Second chance (2) |
|---|---:|---:|
| Exact committed expansions | 1,294 | 1,247 |
| Host heap pops, previous → handback | 1,716 → 987 | 1,769 → 903 |
| Host heap pushes, previous → handback | 3,778 → 3,049 | 2,007 → 1,141 |
| Explicit pivot advances, included in both operation counts | 1 | 1 |
| Additional logical return bytes for keys, masks and counts | 18,928 | 19,156 |

The independent reader replayed the saved CPU offers against the **entire initial host heap** at each handoff. All five final key multisets and radix pivots matched exactly. The largest initial heap held 60,132 entries. All 2,541 committed expansions and 22,410 complete-route ordered window digests, every non-time logical field and the canonical session matched. Fresh KiCad 10.0.8 reproduced 1,347 routed connections and zero new violations. The route reported 80.887 s negotiation, 18.589 s second chance, 99.476 s within-run sum and 116.795 s whole router time. Process wall time was unmeasured. [Five full entry and exit heaps, raw session, source, binary and fresh import](m4-heap-handback.zip) · [Independent heap and pivot reader](heap_handback_evidence.py)

The handback removed 1,595 host push/pop pairs in total. The prototype allocated another 196,616 bytes of device storage per handoff for origins, removal ordinals, pop keys, masks and counters. The host also copied and sorted the full heaps at entry and exit for the independent audit. Of the additional 38,084 logical result bytes, 20,328 held accepted keys already present in the expansion rows. Returning only the intervening stale keys could reduce that duplication. The measured operations and byte counts establish exact handback on the five samples. A StudyPC speed comparison would also have to charge native queue tagging, return transport and the remaining host label and heuristic work.

### Tile directory cost on the saved frontiers

The one-thread HIP search locates a cell by binary search over 81 writable tiles. A via occupancy query can also search a second sorted directory. A C++ execution of the HIP source on the five saved 1,024-key handoffs counted 498,800 binary-search iterations for 2,541 committed expansions. A direct index needs only 162–493 cells to span the writable and occupancy-only tiles in these five cases. Each signed 16-bit entry identifies a writable tile, an occupancy-only tile or an absent tile. The variant builds the index from the two original directories at entry, reserving 1,040 bytes including its bounds. It uses the original searches when the rectangle exceeds 512 cells.

| Saved input | Committed expansions | Direct lookups | Binary-search iterations avoided | Size of rectangle in tiles |
|---|---:|---:|---:|---:|
| Negotiation 8,321, early, holdout | 155 | 6,196 | 39,909 | 192 |
| Negotiation 11,422, early, holdout | 350 | 3,921 | 25,245 | 261 |
| Negotiation 14,532, early, holdout | 789 | 49,030 | 316,635 | 493 |
| Second chance 20,100, late, holdout | 499 | 9,802 | 62,574 | 162 |
| Second chance 20,411, early | 748 | 8,517 | 54,437 | 210 |

Across the earlier 36 saved handoffs, nine of 18 negotiation rectangles and ten of 18 second-chance rectangles fit. This removed 249,335 of 317,197 binary-search iterations in negotiation and 148,184 of 169,714 in second chance. On all 41 inputs the original and modified kernels produced identical dense state, heap storage, stop reason, committed labels and heuristic probe records, including writes from the partially attempted final pop. Committed answers also matched the archived device bytes. These are operation counts from fixed captures. Native measurements must charge for the two tile scans and index initialisation and determine how much of the measured live search interval the change saves. [All counts and holdout identities](prefix-directory-counts.json) · [Lookup](prefix_tile_directory.hpp) · [Independent comparison](prefix_directory_counts.py)

### First paired StudyPC measurements of live frontier handoffs

Two complete single-worker video routes used the same executable, nightly HIP pricing module, RX 9070 XT, DSN and project rules. One committed five device-selected prefixes. The other bracketed the same expansion intervals in the original CPU loop. Both reproduced all 22,410 scalar ordered-window digests and mode records, all 715,034,267 expansions, the canonical session and every non-time report field. Separate fresh KiCad 10.0.8 imports each gave 1,347 of 1,458 connections and zero new violations. The tables retain each diagnostic once. [Raw routes, captures, clocks, pins, imports and summaries](studypc-live-queue-prefix.zip) · [Measurement reader](radeon_prefix_evidence.py)

| Complete route | Negotiation (s) | Second chance (s) | Within-route sum (s) | Router report (s) | Process (s) |
|---|---:|---:|---:|---:|---:|
| Five live HIP handoffs | 85.504 | 22.922 | 108.426 | 130.659 | 130.943 |
| Original CPU intervals, HIP pricing | 87.689 | 22.971 | 110.660 | 133.005 | 133.273 |

| Window and handoff | Exact pops | CPU expansion (µs) | Gather (µs) | Pack (µs) | Device setup (µs) | Upload (µs) | Launch through header (µs) | Return (µs) | Host call (µs) | Integrated (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 8,321, early (holdout) | 155 | 18.9 | 481.3 | 534.5 | 52.6 | 393.4 | 15,865.7 | 265.3 | 33,620.7 | 35,759.6 |
| 11,422, early (holdout) | 350 | 22.5 | 507.4 | 548.7 | 47.8 | 853.8 | 20,645.9 | 378.0 | 22,506.7 | 24,823.8 |
| 14,532, early (holdout) | 789 | 129.6 | 602.2 | 577.3 | 34.8 | 502.6 | 105,082.2 | 435.8 | 106,664.2 | 110,294.0 |
| 20,100, late (holdout) | 499 | 67.7 | 1,184.6 | 721.3 | 0.4 | 362.2 | 29,784.8 | 390.8 | 31,301.6 | 35,195.8 |
| 20,411, early | 748 | 72.7 | 1,105.4 | 730.2 | 0.4 | 451.5 | 23,016.2 | 519.0 | 24,756.7 | 29,010.8 |

The first three windows were in negotiation and the last two in second chance. The host call includes packing, loading the sibling DLL on first use, device work, retrieval and copying rows into the router's host-side data structures. The enclosing integrated interval also includes gathering the input, writing the audit files, host heap updates, heuristic calls and per-pop logging. These columns overlap. Even with gathering, packing, upload and host handback free, decoding, launching, searching and retrieving the header together took 15.866–105.082 ms. The corresponding complete CPU expansion intervals took 0.019–0.130 ms. The whole-process ordering of these two single observations cannot establish a route speed gain.

| Window | Raw HIP decode event (µs) | Raw HIP search event (µs) | Consistency with host interval |
|---|---:|---:|---|
| 8,321 | 15,035.600 | -56.600 | negative event duration |
| 11,422 | 1.000 | 20,774.420 | events exceed enclosing host interval |
| 14,532 | 104,809.120 | 406.570 | events exceed enclosing host interval |
| 20,100 | 29,518.120 | 992.080 | events exceed enclosing host interval |
| 20,411 | 47.640 | 23,000.389 | events exceed enclosing host interval |

The first search event was negative. Each other event pair sums to more than the measured launch-through-header interval, which waited for both kernels to finish. The archived event fields cannot attribute time to search versus decode. A separately synchronized kernel boundary is needed to measure that split. The phase budgets under 3× forward and 2× block-grid speed allow only about 1–8 µs of integration for each sampled prefix at the median per-pop allowance. The measured host gathering alone exceeded every such allowance.

### Synchronized Radeon measurements with a direct tile index

A third complete video route used the same router executable, HIP pricing module, runtime, DSN and rules. Its sibling HIP library built the small tile directory inside the search kernel. A host monotonic clock measured decode through stream synchronization, search through a second synchronization, and the remaining header copy. Those three intervals reconcile with the enclosing launch-to-header clock at all five handoffs. Each search interval includes dispatch, directory construction and waiting for completion. [Radeon source, timings, raw route, pins and KiCad import](studypc-live-tile-directory.zip)

| Window | Exact pops | Original CPU (µs) | Decode and sync (µs) | Direct search and sync (µs) | Header (µs) | Full handoff (µs) |
|---|---:|---:|---:|---:|---:|---:|
| 8,321 (holdout) | 155 | 18.9 | 585.9 | 7,149.6 | 117.5 | 28,771.1 |
| 11,422 (holdout) | 350 | 22.5 | 380.1 | 11,267.8 | 118.9 | 15,717.2 |
| 14,532 (holdout) | 789 | 129.6 | 162.5 | 42,396.7 | 155.4 | 47,791.3 |
| 20,100 (holdout) | 499 | 67.7 | 226.7 | 18,210.0 | 124.7 | 23,757.7 |
| 20,411 | 748 | 72.7 | 169.6 | 17,927.3 | 138.7 | 23,978.2 |

| Window | Gather (µs) | Pack (µs) | Device setup (µs) | Upload (µs) | Launch through header (µs) | Return (µs) | Host call (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|
| 8,321 | 474.6 | 554.2 | 51.4 | 386.6 | 7,853.0 | 236.7 | 26,681.1 |
| 11,422 | 491.0 | 597.2 | 53.3 | 558.8 | 11,766.8 | 259.1 | 13,275.5 |
| 14,532 | 531.1 | 568.9 | 34.2 | 484.6 | 42,714.6 | 349.5 | 44,207.2 |
| 20,100 | 1,116.6 | 621.4 | 0.3 | 497.3 | 18,561.4 | 259.9 | 19,981.1 |
| 20,411 | 926.2 | 932.0 | 0.4 | 535.8 | 18,235.6 | 375.7 | 20,139.2 |

The direct route took 83.418 s in negotiation and 22.660 s in second chance, 106.078 s summed within the run, 127.100 s reported by the router and 127.315 s for the process. All 2,541 returned expansions, labels, cache and probe counts matched. All 22,410 window digests and modes, scalar copper and every non-time report field matched. A separate fresh KiCad 10.0.8 import reproduced the scalar 1,347 routed connections and zero new violations. Each of the three complete diagnostic configurations ran once. Their whole times do not establish a release speedup.

Even after direct lookup, the search-and-wait interval alone cost 247–501 times the corresponding CPU expansion interval on these five samples. Gathering alone cost 475–1,117 µs per handoff. Eliminating the remaining upload or decode cost would leave both problems. A candidate needs longer-lived state and lower cost per ordered expansion on held-out windows before it warrants a 29-board speed qualification. The second-chance budget also depends on accelerating the backward block-grid search.

### How many consecutive expansions could start together?

The five full host heaps and the independent 1,024-pop CPU continuations give a bound on batching exact pops. A batch can start a pop only if its accepted priority key has already been offered. We granted all initial heap keys, kept every key available indefinitely, and allowed duplicates to use their shallowest preceding producer. This ignores stale labels, heap ordering within a batch, via and heuristic cache dependencies, and all communication. It favours parallel execution. The longest such chain bounds the sequential stages for a scheduler that can reorder independent expansions while using their observed preceding offers. If batches commit consecutive slices of the original stream, a new batch is also necessary whenever the next key first appears in the current batch. Greedily taking the longest available prefix minimises the batch count under those relaxed rules. [Reproducible reader](prefix_key_dependencies.py) · [All counts and individual batch sizes](prefix-key-dependencies.json)

| Window | Device prefix pops | Minimum key stages | Minimum consecutive batches | Minimum key stages over 1,024 CPU pops | Minimum consecutive batches over 1,024 CPU pops |
|---|---:|---:|---:|---:|---:|
| 8,321 | 155 | 1 | 1 | 4 | 4 |
| 11,422 | 350 | 22 | 273 | 159 | 872 |
| 14,532 | 789 | 47 | 82 | 47 | 152 |
| 20,100 | 499 | 17 | 136 | 23 | 268 |
| 20,411 | 748 | 12 | 106 | 24 | 164 |

Held-out negotiation window 11,422 needs at least 872 consecutive batches for 1,024 pops, at most 1.17 pops per batch on average. Window 8,321 needs only four batches under the same optimistic rule. Both second-chance continuations need at least 164 batches. A fixed large batch of consecutive exact pops cannot cover all five cases. Window 11,422 is a useful test for parallel work *within* one expansion and for a low-cost CPU fallback. Window 8,321 is a candidate for testing whether the original label and cache dependencies allow independent work across already available keys.

### Committing independent proposals from the live heap

The previous key bound left two questions open. A key available at batch entry can cease to be the minimum, and an earlier expansion can change a label or via cache that a later proposal read. We tested both against 36 saved halo handoffs and the five longer queue prefixes. Each proposal priced one of the smallest pending keys against the same batch-entry state. It kept private node and site writes, heuristic probes and queue offers. At commit the current heap minimum had to match the proposed key. A failed check discarded the remaining proposals and started a batch from the updated heap. Candidate selection and commit used only available state. [Proposal and commit implementation](prefix_transactions.cpp) · [Source preparation and evidence reader](prefix_transactions.py)

Comparing whole label records caused many unnecessary retries. For a pending improving offer, the validator can recheck the two original binary32 lower bounds and the offered cost against the current destination. It also checks that reopening would produce the same direction, via distance, flags and cache invalidation. It requires exact records for additional parent reads and exact site-cache state. A separate comparison reran changed proposals on the current state and compared their complete observable effects. That comparison charges a serial re-expansion and serves as a diagnostic. [Results for every width, policy and sample](prefix-transactions.csv)

| Window | Exact expansions | Batches with complete-record checks | Batches with improving-offer checks | Batches with serial effect checks | Earlier key preempted the proposed key, improving-offer policy |
|---|---:|---:|---:|---:|---:|
| Negotiation 8,321, holdout | 155 | 156 | 14 | 14 | 3 |
| Negotiation 11,422, holdout | 350 | 337 | 288 | 288 | 272 |
| Negotiation 14,532, holdout | 789 | 537 | 416 | 370 | 77 |
| Second chance 20,100, holdout | 499 | 208 | 173 | 173 | 131 |
| Second chance 20,411 | 748 | 170 | 138 | 137 | 105 |

These are 32-key batches. Counts include batches that only retired stale keys or reached a stopping condition. In 8,321, validating the actual offer removed most label conflicts, and one batch committed 32 expansions. In 11,422, even the serial effect comparison still needed 288 batches. An adaptive policy started at two proposals, doubled the width after using them all and otherwise rounded the number retired up to a power of two, bounded between two and 32. Over the three longer negotiation prefixes it cut 22,976 proposals to 3,364 and increased the batch count from 718 to 805. Over the two second-chance prefixes it cut 9,952 proposals to 3,024 and increased batches from 311 to 430. Across the earlier 18 handoffs per phase the same change took negotiation from 18,674 proposals in 584 batches to 2,606 in 655, and second chance from 14,784 proposals in 462 batches to 2,874 in 586.

All 861 policy and capture combinations produced the original resident heap storage and active size, via-cache validity, dense labels and site state, ordered offers, probes and exit reason. The committed results matched the saved device answers. The five longer results also reproduced the complete independent host radix heaps and pivots on replay. These are C++ operation counts from stored inputs.

For a conditional latency target, give each longer prefix one third of its matched StudyPC CPU expansion time plus its share of each original HIP trial's integration allowance. Divide by the observed number of 32-key batches. The resulting **total** per-batch budgets, including all setup, execution and transfers, were 534 [533–536], 35.3 [35.2–35.5], 118 [118–119], 160 [159–161] and 231 [230–232] ns in window order. These figures use the original 3× eligible forward and 2× backward assumptions with uniform per-pop integration allowances. The prior Radeon header copy alone took 117.5–155.4 µs per handoff. A design that sends each batch back to the host would exceed every target. [All 15 calculations and the original within-trial phase and process times](prefix-transaction-budgets.csv)

### A 32-lane Radeon wave prices pending keys together

One new complete StudyPC video route used the same single-worker executable, HIP runtime, input and project rules as the earlier direct-index route. The RX 9070 XT priced up to 32 pending keys concurrently. One lane checked the queue minimum, mutable labels and via cache before committing each proposal. The device kept the heap, tile state, 1,464-byte owner and 80,512-byte proposal buffer across launches within each prefix. Each search launch handled up to 32 batches and returned 40 bytes of progress. The external 32-thread harness and its enclosing command both finished before this route started. [Raw session, reports, process observations, compiled module, clocks, outputs and fresh KiCad import](studypc-live-wave-offers.zip) · [HIP source generator](prefix_wave.py) · [Archive and counter regression](test_prefix_transactions.py)

| Window and phase | Exact expansions | Batches | Proposals | Keys retired (stale) | Preemptions | Label / site conflicts | Search launches | Progress bytes |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 8,321, negotiation, holdout | 155 | 14 | 448 | 364 (208) | 3 | 2 / 0 | 1 | 40 |
| 11,422, negotiation, holdout | 350 | 288 | 9,216 | 737 (386) | 272 | 3 / 0 | 9 | 360 |
| 14,532, negotiation, holdout | 789 | 416 | 13,312 | 1,003 (213) | 77 | 331 / 3 | 13 | 520 |
| 20,100, second chance, holdout | 499 | 173 | 5,536 | 832 (332) | 131 | 33 / 0 | 6 | 240 |
| 20,411, second chance | 748 | 138 | 4,416 | 940 (191) | 105 | 26 / 0 | 5 | 200 |

All five schedules reproduced the independent width-32 proposal and commit counts, with zero global cache-validity conflicts. All 2,541 committed expansions, offers, labels, heuristic probes and exit records matched the original captures. The complete route matched 22,410 ordered fine-window digests and modes, every non-time logical report and phase field, 715,034,267 expansions and the canonical scalar session. A fresh same-export KiCad 10.0.8 import reproduced 1,347 of 1,458 connections, 707 vias and zero new violations.

| Window | Matched CPU expansion (µs) | Prior single-lane search and sync (µs) | Wave decode and sync (µs) | Wave search and sync (µs) | Wave header (µs) | Wave search and sync per batch (µs) |
|---|---:|---:|---:|---:|---:|---:|
| 8,321 | 18.9 | 7,149.6 | 1,432.5 | 16,213.1 | 137.1 | 1,158.1 |
| 11,422 | 22.5 | 11,267.8 | 294.1 | 126,298.3 | 140.3 | 438.5 |
| 14,532 | 129.6 | 42,396.7 | 369.6 | 173,485.7 | 99.4 | 417.0 |
| 20,100 | 67.7 | 18,210.0 | 187.7 | 72,545.9 | 128.5 | 419.3 |
| 20,411 | 72.7 | 17,927.3 | 190.1 | 58,152.9 | 120.0 | 421.4 |

Synchronized host clocks cover device initialization for this search, launch, execution, progress polling and waits. At window 11,422 the HIP events exceeded their enclosing host interval. The archive retains them. The table uses the monotonic host intervals for every row.

| Window | Gather (µs) | Pack (µs) | Device setup (µs) | Upload (µs) | Launch through header (µs) | Return (µs) | Host call (µs) | Complete handoff (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 8,321 | 667.7 | 594.8 | 77.8 | 1,805.7 | 17,782.7 | 400.2 | 45,439.3 | 48,070.0 |
| 11,422 | 434.5 | 556.1 | 50.3 | 1,014.0 | 126,732.7 | 325.2 | 128,727.4 | 131,247.2 |
| 14,532 | 501.1 | 566.1 | 38.0 | 524.2 | 173,954.7 | 329.2 | 175,474.7 | 179,071.8 |
| 20,100 | 980.5 | 610.9 | 0.3 | 654.5 | 72,862.1 | 272.2 | 74,468.2 | 77,984.0 |
| 20,411 | 844.3 | 626.6 | 0.4 | 558.7 | 58,463.0 | 323.0 | 60,046.3 | 63,963.5 |

| Complete video diagnostic | Trials | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|---:|
| CPU expansion with HIP pricing | 1 | 87.689 | 22.971 | 110.660 | 133.005 | 133.273 |
| Single Radeon lane, direct tile index | 1 | 83.418 | 22.660 | 106.078 | 127.100 | 127.315 |
| 32 Radeon lanes, ordered proposals | 1 | 91.869 | 23.878 | 115.747 | 138.284 | 138.522 |

There is one actual trial per configuration. Each time is also its single-observation median, minimum and maximum. Only five prefixes use the new kernel. These routes cannot establish a release speedup or attribute the whole-process difference to those prefixes. [Prior direct-index route](studypc-live-tile-directory.zip) · [Original paired routes](studypc-live-queue-prefix.zip)

The synchronized wave search took 2.27–11.21 times the previous single-lane interval on the same work. In window 8,321 even the favourable 14-batch schedule fit in one search launch and took 16.213 ms. Removing progress polls between launches cannot close that gap. The embedded gfx1201 kernel metadata reports 98 vector registers and 136 private bytes per work-item for the wave search, compared with 17 registers and zero private bytes for the single-lane search. Both report zero register spills. These are compiler resource counts. The present timings do not isolate which resource caused the cost. The wave implementation gives no basis for a 29-board release qualification. For forward search, reducing the cost of one exact expansion and its ordered queue update matters even in windows with ample ready work.

### How many backward corner settlements can start together?

Second chance also needs a faster backward field. We reopened the complete video stream of settled block-grid corners and binary32 distances. At batch entry, grant every seed corner and all offers that any previously settled neighbour could have made at any nonnegative cost. Planar producers must touch the destination on the same track-enabled layer. Via producers may use any other layer at the same vertex. Give the scheduler free knowledge of the observed order, retain all old offers, ignore obstructions and let all members of a batch settle together. A corner in that batch can supply its neighbours only in the next batch. Greedily taking the longest legal prefix minimises the batch count under these assumptions because earlier offers stay available. This bounds schedulers preserving the observed settlement order. It grants costs that the real square and via callbacks might never return. [Bound implementation](corner_batch_bound.cpp) · [Trace and StudyPC clock checks](corner_batch_bound.py)

| Video phase | Recorded builds | Settlements | Minimum batches of up to 32 | Full 32-corner batches in greedy partition | Singletons in that partition | Minimum batches at unlimited width |
|---|---:|---:|---:|---:|---:|---:|
| Negotiation | 0 | 0 | 0 | 0 | 0 | 0 |
| Endgame | 289 | 7,449,842 | 400,111 | 218,490 | 158,086 | 199,507 |
| Second chance | 456 | 14,884,196 | 564,535 | 450,447 | 85,260 | 160,589 |
| Cleanup | 437 | 10,547,032 | 536,954 | 309,691 | 193,654 | 261,058 |

At width 32, second chance averaged 26.37 corners per optimistic batch. Three additional block-stage calls contributed zero settlements. The six independent complete StudyPC clock traces reconcile by window with the activation trace. Giving the entire half-time target for the second-chance block stage to these 564,535 batches allows **6.373 [6.303–6.626] µs per batch** on the three HIP runs. That includes field setup, exact pricing and heap order, all launches, synchronization and the field data needed by the forward search. Extra batches reduce the allowance. A resident implementation could amortise launch cost across batches. Measuring exact square pricing and queue updates inside such a batch would test whether it can fit this budget. [All 1,182 builds](corner-batch-bound.csv) · [All six original trial times and budgets](corner-batch-clocks.csv) · [Original raw corner stream](../field-profile/m4-coarse-distances.bin.xz)

### Backward batches with measured planar prices

Six of the original builds also have complete captures of the requested track-square prices. For each observed settlement we enumerated its incident squares on track-enabled layers. We used each square's observed binary32 cost, the actual clipped width and height, and the original multiplication and addition order. A planar offer can make another corner ready only when it produces the **exact observed destination distance bits**. Seeds use the four corners of the clipped goal square. Via offers still get every nonnegative price on any other layer at the same vertex. The model retains earlier offers even after a real heap would discard them. The table gives lower bounds for batches preserving the settlement order. [Price-aware reader](corner_priced_batches.py) · [Original six square captures](../coarse-square-replay/video-squares.zip) · [Every selected build](corner-priced-batches.csv)

| Phase and video window | Settlements | Geometry-only minimum batches of 32 | With measured planar prices | Singleton batches with prices | HIP µs per batch to halve this build, median [range] |
|---|---:|---:|---:|---:|---:|
| Endgame 19,570 | 94 | 16 | 19 | 6 | 1.718 [1.432–1.950] |
| Second chance 20,287 | 131 | 30 | 30 | 0 | 1.248 [1.210–1.285] |
| Second chance 20,301 | 7,656 | 285 | 340 | 49 | 4.455 [4.437–4.507] |
| Second chance 20,331 | 529 | 86 | 106 | 55 | 2.086 [2.016–2.093] |
| Cleanup 22,038 | 6,625 | 249 | 314 | 77 | 3.895 [3.511–4.239] |
| Cleanup 22,246 | 1,908 | 69 | 75 | 3 | 3.699 [3.563–3.705] |

All 21,108 square prices were present, and each observed corner had an earlier eligible producer or a goal seed. Each timing joins to a single block-stage call in that same window on each of the six full StudyPC clocks. The budget gives the implementation half of the measured block interval for its entire replacement, divided by its minimum batch count. It includes setup, device search and return. The three selected second-chance builds require at least 476 batches after pricing, up from 401. In the 529-settlement case, 55 of 106 batches contain one corner even with optimistic vias. A device implementation aiming to halve that build has 2.086 µs per batch on the median HIP clock. Testing a large build alone would miss both the shorter budgets and the frequent singleton work. The phase-wide 6.373 µs estimate above still uses relaxed costs across all 456 second-chance builds. [All six clocks for each selected build, including whole and within-trial phase times](corner-priced-clocks.csv)

### Parallel updates inside one backward corner

On a new complete M4 Pro video route, one Metal threadgroup priced the eligible planar and via offers of a single settled corner. Each lane received the original square price, distance, step length, destination label and heuristic. It reproduced the original binary32 distance and heap key. Lanes proposing the same destination checked earlier offers in their original order, so an intermediate improving write was preserved. The router consumed the returned acceptance bits, wrote the returned distances and pushed the returned keys. The CPU still chose the next corner, provided square prices and owned the heap. [Metal kernel](corner_lanes.mm) · [Live integration](corner_lane_study.py) · [Raw sessions, device inputs and outputs, first-use prices, pins and fresh KiCad import](m4-corner-lanes.zip)

We selected 32 consecutive settlements in each of the six previously priced builds, plus three later second-chance builds. The two largest later builds used settlements 8,193–8,224. The other seven used 33–64. Across 288 corners Metal priced 4,821 offers and the router consumed 960 improving writes. All 32,881,070 ordered corner IDs and distance bits across 1,182 builds matched the independent original stream, including after the new device calls. All 22,410 ordered fine windows and modes, every non-time report field, 715,034,267 expansions and the canonical scalar session matched. A fresh same-export KiCad 10.0.8 import reproduced 1,347 of 1,458 connections, 707 vias and zero new violations.

| Phase / window | Full build settlements | Device offers / improving writes over 32 corners | Minimum batches of up to 32 using actual winning writes | Singleton batches | HIP µs per batch for 2× build speed, median [range] |
|---|---:|---:|---:|---:|---:|
| Endgame 19,570 | 94 | 303 / 72 | 19 | 6 | 1.718 [1.432–1.950] |
| Second chance 20,287 | 131 | 756 / 180 | 30 | 0 | 1.248 [1.210–1.285] |
| Second chance 20,301 | 7,656 | 768 / 172 | 591 | 160 | 2.563 [2.553–2.593] |
| Second chance 20,331 | 529 | 666 / 181 | 106 | 55 | 2.086 [2.016–2.093] |
| Second chance 20,413 | 609,590 | 729 / 105 | 28,215 | 6,763 | 5.463 [5.328–5.566] |
| Second chance 20,818 | 409,882 | 456 / 47 | 29,713 | 14,226 | 2.351 [2.307–2.432] |
| Second chance 21,046 | 1,872 | 471 / 105 | 232 | 100 | 1.420 [1.377–1.436] |
| Cleanup 22,038 | 6,625 | 321 / 59 | 403 | 152 | 3.035 [2.736–3.303] |
| Cleanup 22,246 | 1,908 | 351 / 39 | 114 | 12 | 2.434 [2.344–2.438] |

An independent replay used the original scalar backward field and heap. It checked 2,309,756 first-use track and via costs by settlement, layer and position, all 1,038,287 settlements in the nine builds, all sampled GPU keys and ordered writes, and each build’s original success and exhaustion flags. The six overlapping track-price journals also matched the earlier independent captures in full. The batch bound requires the actual producer of each observed winning label to have settled before batch entry. It ignores stale queue pops, all data movement and conflicts within a batch. In window 20,301, the minimum rose from 340 with optimistic vias to 591 with actual winning writes. Windows 20,413 and 20,818 had 609,590 and 409,882 settlements respectively, yet the smaller one needed more consecutive batches. [Replay and dependency checks](corner_lane_replay.cpp) · [Original ordered distances](../field-profile/m4-coarse-distances.bin.xz)

| Phase | Settled corners | Corners requiring at least one fresh price | Fresh track and via prices |
|---|---:|---:|---:|
| Negotiation | 0 | 0 | 0 |
| Endgame | 7,449,842 | 7,127,242 (95.67%) | 16,679,150 |
| Second chance | 14,884,196 | 14,217,647 (95.52%) | 33,918,211 |
| Cleanup | 10,547,032 | 10,139,662 (96.14%) | 23,797,168 |

A price is fresh on its first request for that kind, layer and square within a build. With the original cache and no speculative pricing, returning to the host whenever a corner needs one or more fresh prices would require **14,217,647 handoffs** in video second chance. Giving the complete half-time target for the block stage to just these handoffs leaves **253.0 [250.3–263.1] ns each** on the three original StudyPC HIP trials. This allowance must cover everything in the replacement, including the other corners. It is a conditional budget for a partition of work, not a measured transfer latency.

Fresh via prices also gate some track-square requests. At a newly priced via square, a finite via price can require an unseen track-square price on each other layer except a marked source destination. Checking before the via result arrives could issue extra callbacks. The replay below retains the original cache and counts those extra requests individually, including duplicates across corners. It also counts how many of those requests refer to a square later priced by the original build.

| Window | Corners needing a second pricing stage | Newly required destination-track prices after a fresh via result | Extra track requests if issued before a blocked via result | Of those, requests for squares eventually priced |
|---|---:|---:|---:|---:|
| 19,570 | 0 | 0 | 366 | 0 |
| 20,287 | 94 | 369 | 150 | 0 |
| 20,301 | 1,351 | 4,548 | 3,618 | 2,929 |
| 20,331 | 348 | 1,359 | 338 | 0 |
| 20,413 | 117,886 | 378,231 | 335,027 | 244,389 |
| 20,818 | 24,942 | 76,029 | 641,740 | 414,829 |
| 21,046 | 38 | 117 | 5,237 | 973 |
| 22,038 | 263 | 754 | 15,724 | 5,645 |
| 22,246 | 48 | 153 | 3,153 | 2,290 |

For window 20,818, issuing every potential destination-track query at once would add 641,740 requests at blocked via squares under the original cache history. In 20,287 all 150 extra requests were for squares the router never priced. A resident implementation can first price the demanded via and independent track squares, then use the finite-via mask to activate destination lanes locally. Carrying the fine-cell legality, owner, history and occupancy inputs across corners is necessary for this design to avoid a host callback at the measured demand rate. Host-supplied square costs and synchronous per-corner device commands remain limitations of this M4 correctness diagnostic.

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|
| M4 Pro correctness, one trial | 77.542 | 18.642 | 96.185 | 113.466 | 113.691 |

Each M4 time is also its single-observation median, minimum and maximum. StudyPC ran an independently owned 32-thread suite during this investigation. The budget calculation reuses the six original complete StudyPC clocks, with each phase sum taken in its own trial. The raw clock reports, sessions and per-engine medians and ranges are linked below. This experiment supplies no new StudyPC release timing. [All six StudyPC trials and full ranges](studypc-window-clocks.md) · [Budget reader](corner_lane_evidence.py) · [Archive checks](test_corner_lanes.py)

### Keeping fine-cell inputs on Metal for backward track prices

On one complete M4 Pro video route, Metal computed 1,115 first-use track-square prices from raw fine cells in nine backward builds. The router consumed every returned price. A 192 KiB private buffer held 64 single-layer pages of 16×16 fine cells. Each cell carried its static owner and blockage flags, occupancy, history, and active and terminal bits. A page stayed valid for a build. On a miss the host gathered the current page and sent either the whole page or the changed word indices and values, whichever was smaller. The CPU retained the heap and via pricing and checked each returned binary32 price independently. Negotiation made no block-grid calls. [Live integration](corner_resident_study.py) · [Metal kernels](corner_resident_page.mm) · [Host cache](corner_resident_page.hpp)

The sample covers the first 64 track requests and up to 64 later requests in each selected build. Three second-chance builds were chronological holdouts. Among 426 page gathers, only two found the same tile still present from an earlier build. A replacement could save bytes even for an unrelated tile because its packet changed only the words that differed from the old slot. There were 689 same-build hits, 120 full uploads, 298 sparse patches and eight gathers requiring zero writes. The patches used **879,432 bytes**, 32.8% below the 1,308,672 bytes needed to upload all 426 gathered pages in full. Including 49,056 bytes of command arguments and 4,460 bytes of returned prices gives 932,948 logical bytes on this shared-memory Mac.

| Phase / window | Build | Requests | Hits / gathers | Full / sparse / unchanged | Page payload (bytes) | Submit through readback (ms) |
|---|---:|---:|---:|---:|---:|---:|
| Endgame 19,570 | 161 | 91 | 75 / 16 | 12 / 4 / 0 | 46,120 | 8.465 |
| Second chance 20,287 | 530 | 128 | 88 / 40 | 40 / 0 / 0 | 122,880 | 13.806 |
| Second chance 20,301 | 540 | 128 | 56 / 72 | 28 / 43 / 1 | 166,672 | 17.316 |
| Second chance 20,331 | 560 | 128 | 99 / 29 | 7 / 22 / 0 | 61,888 | 17.255 |
| Second chance 20,413 (holdout) | 614 | 128 | 73 / 55 | 16 / 38 / 1 | 125,264 | 20.092 |
| Second chance 20,818 (holdout) | 679 | 128 | 60 / 68 | 1 / 63 / 4 | 103,600 | 25.420 |
| Second chance 21,046 (holdout) | 745 | 128 | 81 / 47 | 6 / 39 / 2 | 79,672 | 20.590 |
| Cleanup 22,038 | 1121 | 128 | 68 / 60 | 6 / 54 / 0 | 104,992 | 20.344 |
| Cleanup 22,246 | 1164 | 128 | 89 / 39 | 4 / 35 / 0 | 68,344 | 19.539 |

The 1,115 calls took 215.872 ms in total. Initial setup took 51.099 ms, page selection 0.251 ms, gathering 0.623 ms, encoding 0.705 ms, and the synchronous command path through readback 162.827 ms. The local call intervals exclude the scalar shadow and journal writes. The whole process time below includes both. Each request still waited for its own answer, even on a cache hit. The next backward implementation should select and price multiple demanded squares per command, with the via predicate and heap on the device so later requests can depend on earlier prices.

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro correctness, one trial | 78.027020 | 18.605300 | 96.632320 | 113.925 | 114.155266 |

The one observation gives the median and both endpoints of the range for each column. All 32,881,070 ordered corner/distance events across 1,182 builds, all 22,410 fine-window digests and modes, every non-time report field, 715,034,267 expansions and the canonical scalar session matched. The independent reader reconstructed all 64 slots from the packets, checked each consumed price, and compared the original fine-cell operands for 731 requests in the six overlapping builds. The fresh same-export KiCad 10.0.8 import matched 1,347 of 1,458 connections, 707 vias and zero new violations. [Raw session, per-request packets and clocks, build, pins and KiCad result](m4-corner-resident-pages.zip) · [Independent reader](corner_page_evidence.py)

#### Page size on complete backward builds

A separate replay followed all 2,309,756 original first-use track and via requests in the nine builds. It started each build cold and tested 30 policies per build. Each policy combines a tile width, a layer grouping and a capacity. It counts whole padded tiles and assumes both price kinds can share the same core cells. Via halos, queue storage, and the cost of moving and processing the data are outside the model. [Per-build counts for every policy](corner-tile-cache.csv) · [Cache replay](corner_tile_cache.cpp)

| Second-chance holdout | Single-layer tile (coarse squares) | Tile loads | Reloads | Corners with a miss | Fine layer-cells loaded |
|---|---:|---:|---:|---:|---:|
| 20,413 | 4×4 | 62,463 | 16,105 | 29,595 | 15,990,528 |
| 20,413 | 8×8 | 260,300 | 248,438 | 153,970 | 266,547,200 |
| 20,818 | 4×4 | 36,517 | 4,703 | 27,850 | 9,348,352 |
| 20,818 | 8×8 | 146,584 | 137,938 | 121,554 | 150,102,016 |

At the same capacity of 262,144 fine layer-cells, doubling tile width increased cells loaded by 16.7× and 16.1× on these holdouts. For the 4×4 tiles, dividing half of each original StudyPC HIP build time by its corners with a miss gives **5.209 [5.080–5.306] µs** in 20,413 and **2.508 [2.461–2.595] µs** in 20,818 (median and full range, three clocks each). Those are budgets for the entire replacement, including the corners with hits. The 108 joins retain all six original trials, both finite capacities and each trial's negotiation, second chance, within-trial sum and whole time. A release-speed comparison still requires complete StudyPC routes. [Per-trial clock joins](corner-tile-clocks.csv) · [Join calculation](corner_tile_study.py) · [Original complete-route clocks and ranges](studypc-window-clocks.md)

### Pricing all sixteen track squares in one command

On a new complete M4 Pro video route, the CPU requested exactly the same 1,115 first-use track prices. On a page miss Metal ran sixteen threadgroups, each pricing one 4×4 fine-cell square, and returned all sixteen binary32 minima. The host kept those answers in the same 64-slot cache. A later request for the same tile and build consumed its saved answer immediately. Eviction or a change of build invalidated the answers, even when the replacement page had identical cell bytes. The CPU chose corners, evaluated vias and maintained the original first-use price cache. Speculating on adjacent track squares changed none of the original callback order. [Integration](corner_page_batch.py) · [Raw route, price pages, per-call clocks, build and fresh import](m4-corner-page-batch.zip)

| Phase / window | Sample requests | Commands | Saved answers used on a hit | Submit through readback (ms) | Whole-build track requests served from cache | Whole-build computed prices consumed |
|---|---:|---:|---:|---:|---:|---:|
| Endgame 19,570 | 91 | 16 | 75 | 1.971 | 86.89% | 47.66% |
| Second chance 20,287 | 128 | 40 | 88 | 5.444 | 89.11% | 57.42% |
| Second chance 20,301 | 128 | 72 | 56 | 11.372 | 80.50% | 32.05% |
| Second chance 20,331 | 128 | 29 | 99 | 5.102 | 88.63% | 54.97% |
| Second chance 20,413 (holdout) | 128 | 55 | 73 | 10.407 | 12.05% | 7.11% |
| Second chance 20,818 (holdout) | 128 | 68 | 60 | 13.245 | 25.30% | 8.37% |
| Second chance 21,046 (holdout) | 128 | 47 | 81 | 7.999 | 89.08% | 57.25% |
| Cleanup 22,038 | 128 | 60 | 68 | 10.695 | 57.10% | 14.57% |
| Cleanup 22,246 | 128 | 39 | 89 | 6.325 | 89.76% | 61.02% |

The live calls issued 426 commands and used 689 saved answers. All 6,816 returned prices matched independent scalar reductions of the saved raw cells, including squares never consumed. Every requested address, page patch, gathered page and consumed price matched the previous route. The page payload was again 879,432 bytes. Command arguments took 27,008 bytes and price readback took 27,264 bytes, for 933,704 logical bytes in total (previously 932,948). Batching removed 689 synchronizations while adding 756 logical bytes. The summed call intervals were 119.589 ms, including 45.284 ms of setup and 72.560 ms from command preparation through readback. The previous single-square diagnostic recorded 215.872, 51.099 and 162.827 ms respectively. These are component observations from one shared-memory M4 process per version. The local intervals exclude scalar shadows and journal writes. [Independent packet and price checks](corner_page_batch_evidence.py)

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro correctness, one trial | 78.053050 | 18.673200 | 96.726250 | 114.071 | 114.285551 |

Each timing is the sole observation and hence also its median and both range endpoints. All 32,881,070 ordered backward corner/distance events and all 22,410 fine-window digests and modes matched. The canonical scalar session, all non-time report fields and 715,034,267 expansions matched. A fresh import into the original same-export video project with KiCad 10.0.8 matched 1,347 of 1,458 connections, 707 vias and zero new violations. Negotiation did not call this stage. A separate 32-thread suite occupied StudyPC during the experiment.

The last two table columns come from replaying the complete original first-use journals for the nine builds. Each build starts with a cold 64-page track cache and runs its full request sequence without sampling. Window 20,413 required 613,418 commands to serve 697,482 track requests. Window 20,818 required 338,841 for 453,577. Short samples in those windows gave 73 and 60 hits out of 128 respectively, overstating reuse across the full build. [All nine complete-build counts](corner-page-batch-builds.csv)

In **every one of the nine builds**, every settled corner that requested any fresh price also requested a fresh via price. If the device owns the queue but asks the host for each new via-square price, even perfect track-price residency eliminates **zero** of those host-dependent corners. In windows 20,413 and 20,818 this leaves 584,525 and 399,582 such corners. Spending half the original StudyPC HIP build time on the *entire* replacement allows only **263.7 [257.2–268.7] ns** and **174.8 [171.5–180.8] ns** per such corner (median [full range], three trials). The next design needs the via-square predicate and its occupancy, owner and generation-cache updates on the device before batching track requests can extend uninterrupted queue ownership. Retain scalar callback order when a finite via activates destination-track requests. [Six original StudyPC trials per build with phase sums and whole times](corner-page-batch-clocks.csv) · [Complete-route medians and ranges](studypc-window-clocks.md)

### Pricing backward via squares and committing only the visited sites

Metal priced 575 slow-path via squares on a new complete M4 Pro video route. In each square, sixteen lanes read the raw track owner and blockage flags, destination occupancy and history, via owner, site generation and cached occupancy, and occupancy counts over the clipped via disk. The host gathered the disk and supplied the active-cell mask. Metal computed the binary32 prices and returned two masks: the sites visited in scalar order and the subset requiring cache writes. The first legal cell reaching the lower-bound price ended that prefix. The router checked each mask, price, cache entry and work increment against the original scalar evaluator, then used the device result and committed the returned writes. The original CPU shortcuts for blocked and clear squares stayed in use. Wide tracks, necks and soft-margin pricing used the original evaluator. [Metal kernel](corner_via_square.mm) · [Live integration and sample selection](corner_via_square.py)

Across nine builds, the device answered 177 finite and 398 blocked queries. It reproduced 5,939 site checks, committed **3,314 fresh site-cache writes** and discarded **369 proposed writes** beyond the original stopping point. Both large second-chance holdouts required discards. A device implementation that wrote all eligible lanes would have changed the cache seen by later searches.

| Video window | Slow squares sampled | Finite | Site checks | Fresh writes committed | Proposed writes discarded |
|---|---:|---:|---:|---:|---:|
| Endgame 19,570 | 63 | 0 | 254 | 254 | 0 |
| Second chance 20,287 | 64 | 33 | 675 | 170 | 0 |
| Second chance 20,301 | 64 | 59 | 769 | 478 | 88 |
| Second chance 20,331 | 64 | 32 | 686 | 200 | 0 |
| Second chance 20,413 (holdout) | 64 | 26 | 781 | 537 | 90 |
| Second chance 20,818 (holdout) | 64 | 9 | 687 | 525 | 90 |
| Second chance 21,046 (holdout) | 64 | 0 | 748 | 570 | 0 |
| Cleanup 22,038 | 64 | 7 | 699 | 536 | 71 |
| Cleanup 22,246 | 64 | 11 | 640 | 44 | 30 |

Each command took one slow-path square. Gathering took 1.236 ms in total. The device calls took 177.475 ms including 68.045 ms for first setup, buffer allocation/copy within the calls, queueing, execution, synchronization and readback. Scalar checking, applying returned writes and journaling are included in whole-process time below. Logical inputs totaled 3,665,868 bytes and replies 43,700 bytes. Of the 812,392 occupancy words gathered, only 201,941 (24.86%) belonged to sites that both committed a fresh write and passed the owner check. That count includes every disk word for those sites, even where the scalar block shortcut or first nonzero cell could avoid reading more. Reusing a resident occupancy map would avoid sending duplicate disk cells for adjacent queries. The word count alone does not establish its runtime benefit. [Raw sessions, cell operands, replies, clocks, source, image and KiCad](m4-corner-via-square.zip) · [Independent replay](corner_via_evidence.py)

The full-route census below counts a corner once per column when one or more requests at that corner reached the indicated step. A slow square scans fine cells after the original static and clean-block shortcuts. A fresh site has no valid entry for the current search generation.

| Phase | Builds | Settled corners | First-use via-square requests | Slow squares | Corners with a slow square | Corners reaching a site check | Corners writing a fresh site |
|---|---:|---:|---:|---:|---:|---:|---:|
| Negotiation | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| Endgame | 289 | 7,449,842 | 8,285,902 | 6,836,119 | 5,960,035 | 4,998,098 | 2,215,455 |
| Second chance | 456 | 14,884,196 | 16,337,120 | 14,507,959 | 12,820,267 | 12,126,592 | 4,063,412 |
| Cleanup | 437 | 10,547,032 | 11,778,040 | 9,933,957 | 8,693,496 | 7,248,463 | 3,292,637 |

In second chance the cheap shortcuts resolved 11.20% of via-square requests. Even with all those shortcuts on the device, 86.13% of settled corners would still need the host if it handled the fine-cell scan. Moving the scan and cache hits to the device but keeping fresh site decisions on the host brings that to 27.30%. Under the 2× block-stage target and optimistic coalescing to one handoff per affected corner, those partitions allow **280.6 [277.6–291.8] ns** and **885.4 [875.7–920.6] ns** respectively on the original three StudyPC HIP trials. The allowance must cover the entire replacement. The next integrated test should keep occupancy, cache generation and the backward queue on the device across consecutive corners, with the ordered write mask checked on holdouts. [Six original complete-route clocks, raw sessions and per-engine ranges](studypc-window-clocks.md)

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro correctness, one trial | 78.022560 | 18.747600 | 96.770160 | 114.187 | 114.390739 |

The single observation is the median and both range endpoints. All 32,881,070 ordered backward corner/distance events across 1,182 builds, all 22,410 ordered fine-window digests and modes, 715,034,267 expansions, every non-time report field and the canonical scalar session matched. Fresh same-export KiCad 10.0.8 verification found 1,347 of 1,458 connections, 707 vias and zero new violations. StudyPC was running another 32-thread suite. This correctness diagnostic has no StudyPC release timing.

### Reusing occupancy and via-site state between backward square requests

A new complete M4 Pro video route kept two shared Metal buffers across the 575 sampled via-square requests. The first held 16-bit occupancy in 8×8 tiles. The host populated a tile on first demand within a backward build, while the device read the original clipped disk spans directly from those tiles. The second buffer held the generation and cached occupancy per fine site. The device committed writes in scalar order. Before reusing a site, the host checked its current scalar generation and occupancy against its mirror so an intervening unsampled update could be supplied to the device. Each build started with empty validity records. The CPU still selected the next corner and prepared the square inputs. [Integration and Metal kernel changes](corner_via_resident.py) · [Map updates](corner_via_resident.hpp)

| Video window | Device commands | Occupancy tiles loaded / looked up | Memo sites seeded / reused | Logical input (bytes) | Command through readback (ms) |
|---|---:|---:|---:|---:|---:|
| Endgame 19,570 | 63 | 75 / 567 | 980 / 0 | 56,248 | 11.171 |
| Second chance 20,287 | 64 | 75 / 576 | 1,024 / 0 | 57,216 | 10.801 |
| Second chance 20,301 | 64 | 183 / 576 | 944 / 80 | 70,400 | 13.148 |
| Second chance 20,331 | 64 | 63 / 576 | 1,008 / 0 | 55,552 | 13.131 |
| Second chance 20,413 (holdout) | 64 | 201 / 576 | 912 / 112 | 72,448 | 12.563 |
| Second chance 20,818 (holdout) | 64 | 82 / 576 | 928 / 96 | 57,344 | 12.716 |
| Second chance 21,046 (holdout) | 64 | 178 / 576 | 992 / 32 | 70,144 | 14.082 |
| Cleanup 22,038 | 64 | 199 / 576 | 912 / 112 | 72,192 | 12.116 |
| Cleanup 22,246 | 64 | 115 / 576 | 844 / 152 | 60,896 | 10.590 |

An independent reader used the original square bounds and the new tile contents to reconstruct **all 812,392 occupancy operands** in the earlier route. It checked every seed, the before-state at every reused site, every binary32 answer, both ordered masks and all sixteen proposed memo values per command. The GPU committed the same 3,314 writes. The 584 reused site observations needed zero corrections in this sample. A separate unit check covers a changed host value and a change of generation. [Reader](resident_via_evidence.py) · [Regression checks](test_resident_via.py)

Logical input dropped **3,665,868 → 572,440 bytes (84.38%)** on the same requests. Occupancy accounted for 149,888 bytes (1,171 tiles), first-use memo seeds for 68,352 bytes and command arguments for 354,200 bytes. The host also read 43,700 reply bytes and 73,024 bytes of mapped site state to verify the writes and maintain its mirror. These are reads and writes made by the program on unified memory. The trial allocated 8,164,864 bytes for occupancy and 32,548,360 bytes for site state on the 3,445×1,181 grid.

Component clocks summed to 57.148 ms for preparation including 55.944 ms at first setup, 110.316 ms for the 575 synchronous device calls, and 0.359 ms for the scalar shadow and applying/checking the returned state. The earlier flat-disk calls spent 109.430 ms after subtracting their own first setup. Each figure comes from one diagnostic process. Reducing bytes still leaves one synchronization per slow square. The next test should use the maps from a device-owned backward queue for several consecutive corners and measure the cost of handing state back to the host.

To bound the storage needed by that test, a replay took the union of square locations and occupancy halos across **every** original first-use via request in each of the nine builds, including those the CPU shortcuts resolved. In the two largest holdouts, 20,413 touched at most 47,274 occupancy tiles and 2,933,672 fine memo cells, and 20,818 at most 37,709 tiles and 2,264,792 cells. A sparse implementation allocating a 128-byte occupancy tile and a 512-byte memo tile together, even for halo-only tiles, would need at most 30,510,512 and 24,388,912 bytes respectively with a four-byte directory entry for every grid tile. Those bounds exclude allocator overhead and the queue. The 40,713,224-byte dense buffers above were the ones actually used. The archive includes the counts for all nine complete builds. [Raw input packets, cache effects, complete session, pins, clocks and fresh import](m4-corner-via-resident.zip)

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro correctness, one trial | 78.310040 | 18.612400 | 96.922440 | 114.230 | 114.466385 |

The single observation also gives the median and both range endpoints. The canonical scalar session, every non-time logical report and phase field, 715,034,267 expansions, all 22,410 fine-window modes and ordered digests, and all 32,881,070 ordered backward corner/distance events across 1,182 builds matched. The fresh KiCad 10.0.8 import reproduced 1,347 of 1,458 connections, 707 vias and zero new violations. Negotiation made zero block-grid calls. This M4 experiment has no StudyPC timing. The Objective-C++ compiler accepted the diagnostic memo equality operator as a C++20 extension; a portable release build would need an explicit comparison or C++20 for that translation unit.

### How far the backward queue could run between via-data refills

A complete M4 video route recorded which fine-site cache entries and 8×8 occupancy tiles the original backward search actually read in nine entire builds. The CPU selected the queue minima and evaluated the via squares. The occupancy observations come from inside the original disk loops, after owner checks, clean-block skips, memo hits and hard-mode early exits. The 1,135,363 first-use via-square callbacks matched the original settlement index, corner ID, address and price bits in order. All 575 previously sampled device requests independently matched the called and written site masks. Their saved disk operands also constrain the occupancy reads: a zero disk can still sit in a nonempty block because of a cell outside the disk. [Capture](corner_refill_capture.py) · [Read ledgers, raw video session, source, pins and KiCad import](m4-corner-refill-capture.zip)

**The site cache can already be populated when the backward build starts.** At 27,218 distinct first touches across these builds, the scalar router used an entry valid in the current search generation. At 3,441,740 other first touches it computed and wrote a new entry. No touched site required a second fresh write within its build. Window 20,287 inherited 1,767 entries and wrote just 382 new ones. Starting with an empty device cache would change work on eight of the nine builds. A device that takes over at build entry must preserve prior writes in this generation, including those made by the fine search before an adaptive heuristic rebuild. The counts below cover inherited entries subsequently used; an entry snapshot may include others.

The replay asks what would happen if the queue, track prices or their inputs, block summaries, ownership flags and remaining search state were already resident. A missing memo or occupancy tile triggers a refill centered on the **current** settled corner. Radius four loads up to 9×9 memo tiles and 11×11 occupancy tiles around it, clipped to the board. Subsequent refills load only previously absent tiles, with no evictions during the build. A memo tile costs 512 bytes and an occupancy tile 128. Each interval includes the corner that resumes after the refill. The replay checks that every refill covers all subsequent reads at that corner. [Replay source](corner_refill.cpp) · [Independent join and checks](corner_refill_evidence.py)

| Phase / video window | Settlements | Inherited sites / new sites | Radius-four refills | Bytes loaded | Median settlements per interval | Settlements in intervals ≥256 | HIP µs per refill for all remaining work, median [range] |
|---|---:|---:|---:|---:|---:|---:|---:|
| Endgame 19,570 | 94 | 0 / 657 | 2 | 89,856 | 47 | 0% | 15.61 [12.89–17.81] |
| Second chance 20,287 | 131 | 1,767 / 382 | 3 | 119,936 | 25 | 0% | 11.85 [11.47–12.22] |
| Second chance 20,301 | 7,656 | 3,633 / 16,886 | 19 | 554,112 | 330 | 89.03% | 79.26 [78.94–80.18] |
| Second chance 20,331 | 529 | 4,150 / 3,378 | 5 | 159,232 | 46 | 55.39% | 43.72 [42.23–43.87] |
| Second chance 20,413 (holdout) | 609,590 | 5,031 / 1,998,348 | 1,919 | 30,320,640 | 223 | 80.92% | 80.08 [78.09–81.58] |
| Second chance 20,818 (holdout) | 409,882 | 1,823 / 1,369,538 | 1,373 | 24,048,128 | 198 | 80.40% | 50.59 [49.64–52.35] |
| Second chance 21,046 (holdout) | 1,872 | 4,517 / 6,837 | 15 | 485,888 | 112.5 | 33.92% | 21.45 [20.79–21.70] |
| Cleanup 22,038 | 6,625 | 3,741 / 42,031 | 46 | 949,760 | 71 | 59.59% | 26.26 [23.64–28.61] |
| Cleanup 22,246 | 1,908 | 2,556 / 3,683 | 8 | 232,064 | 92 | 75.84% | 34.22 [32.94–34.28] |

With demand-only loads and ideal coalescing of all misses at one corner, the large holdouts required 63,098 and 34,782 refills. Relative to that case, radius four added 3,385,344 and 5,929,984 bytes but removed 61,179 and 33,409 refills. Radius twelve lowered the counts further to 261 and 202 for totals of 31,432,576 and 26,510,720 bytes. The replay also includes an alternative in which the device already owns the **correct** memo state at entry. Under that assumption radius four needs only 5,694,208 and 4,578,816 bytes of occupancy inputs on the same two holdouts. Establishing the initial memo state and handing back later writes are separate costs. These figures give a concrete choice for the next device-owned queue test: compare radius four and twelve while charging any inherited-state preparation, synchronization, queue execution and handback. [Nine builds, both memo assumptions, all radius policies and interval ranges](corner-refill-runs.csv)

Each clock join starts from half the original elapsed block time in that exact StudyPC trial, subtracts a one-way input transfer at the recorded PCIe 5.0 ×16 ceiling of 63.015 GB/s, then divides by the number of refills. The remainder must pay for *all* other work. PCIe packet overhead, actual available bandwidth and GPU execution can reduce it. These intervals and costs are conditional on having the other search inputs available throughout. The new route captures accesses and does not time a device-owned backward queue. [All 432 joins, with each actual trial's phase sum and whole time](corner-refill-clocks.csv) · [Original StudyPC sessions and ranges](studypc-window-clocks.md)

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro correctness, one trial | 78.711650 | 18.832100 | 97.543750 | 114.779 | 115.006438 |

Each M4 value is the median and both range endpoints of the single observation. Negotiation made no block-grid calls. All 32,881,070 ordered backward corner/distance events across 1,182 builds, all 22,410 fine-window digests and modes, the complete non-time logical report, 715,034,267 expansions and the canonical scalar session matched. A fresh KiCad 10.0.8 import into the original same-export video project matched 1,347 of 1,458 connections, 707 vias and zero new violations.

### Selecting consecutive backward corners on Metal

On both large second-chance holdouts, a radius-12 patch selected **12 consecutive corners** before the next global minimum fell outside it. In window 20,413 that minimum lay 19 tiles from the first settlement. In window 20,818 it lay 43 tiles away. Both IDs matched the next settlement in the original scalar build. Each command took over 3 MB of input. The earlier refill intervals assumed a resident global queue and resident track inputs. A queue confined to the square around the current minimum can hand back much sooner.

One complete M4 Pro video route tested both radii from the same live queue at each of nine builds. Both kernels saw the current corner labels, pending priorities, track square prices, via shortcuts, generation-valid site entries and fine occupancy. The host clipped the square to the search window and supplied a halo wide enough for the via disk. The GPU selected the minimum by priority and vertex ID, priced fresh via squares, wrote only the sites visited in scalar order and relaxed destinations. It returned before a smaller external key, a missing neighbouring square, a source or active stopping cap, or after 256 settlements. The route used the checked GPU settlement IDs and distances with a scalar heap mirror. The mirror maintained the original radix pivot and pending keys during handback. Track square preparation and heap reconstruction remained host work. [Source preparation](backward_patch_study.py) · [Metal queue and via pricing](backward_patch.metal)

| Video window | Phase | Settlements at radii 4 / 12 | Exit at radius 12 | M4 command through synchronization, ms at radii 4 / 12 |
|---:|---|---:|---|---:|
| 19,570 | Endgame | 51 / 62 | Queue exhausted | 18.957 / 22.733 |
| 20,287 | Second chance | 17 / 32 | Source or stopping cap | 7.345 / 8.246 |
| 20,301 | Second chance | 43 / 123 | Neighbour outside patch | 16.694 / 55.983 |
| 20,331 | Second chance | 8 / 44 | Neighbour outside patch | 4.192 / 15.162 |
| 20,413 | Second chance, holdout | 1 / 12 | External minimum | 2.217 / 20.095 |
| 20,818 | Second chance, holdout | 7 / 12 | External minimum | 7.307 / 19.332 |
| 21,046 | Second chance, holdout | 43 / 123 | Neighbour outside patch | 17.576 / 53.162 |
| 22,038 | Cleanup | 82 / 256 | 256-settlement limit | 24.307 / 216.905 |
| 22,246 | Cleanup | 17 / 256 | 256-settlement limit | 6.446 / 75.975 |

Across the nine paired entries, radius four used 3,011,436 input bytes and returned 1,014,180 bytes for 269 settlements. Radius twelve used 15,579,836 and returned 5,221,192 for 920 settlements. The latter included 8,773 fresh site writes from 11,320 site calls. The two radii cover overlapping prefixes. Each radius-12 command on the two large holdouts copied 3,016,524 input bytes, scanned up to 10,404 vertex slots per selection and returned 1,008,232 bytes. A candidate for these cases needs an incrementally maintained global priority queue and access to spatially separated tiles. Enlarging one contiguous patch still leaves the next minimum outside. Both radii ran in a fixed order on unified memory. The individual M4 clocks include gather, first pipeline setup, buffer copy and encode, command and wait, readback, scalar mirroring and validation in separate columns. Evidence-file I/O is included in the whole process. [All 18 dispatches, byte counts, cache operations and clocks](backward-patch-runs.csv)

One incomplete attempt exposed a one-bit pending-distance error even though all 44 settlements in that prefix matched. For the diagonal offer to vertex 186,259, rounding the product before adding the origin gives 13,322.369140625. Contracting the two operations gives 13,322.3681640625. The corrected shader reproduced the scalar label on the saved packet before the complete route below. The archive retains both failed attempts' diagnostics, the rounding regression, all 18 input/output packets, source and binary pins, raw session, process journal and fresh import. [Raw M4 evidence](m4-backward-patch.zip) · [Independent settlement and site-mask checks](backward_patch_evidence.py)

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro correctness | 79.534510 | 18.596200 | 98.130710 | 115.491 | 115.716565 |

This single observation supplies the median and both ends of the range for each column. The canonical scalar session, all non-time logical report and phase fields, 715,034,267 expansions, 22,410 fine-window streams and 32,881,070 ordered backward settlements matched. Fresh KiCad 10.0.8 import reproduced 1,347 of 1,458 connections, 707 vias and zero new violations. Negotiation used zero block-grid builds. Project speed still requires complete StudyPC measurements.

### Keeping the global backward queue on the device between refills

A single Metal heap kept the global pending keys across spatial refills in the two large second-chance holdouts. Starting after settlement 8,192, it selected the next **256 consecutive scalar settlements in each build**, including the distant minima that ended the earlier radius-12 prefixes. At handback every pending key including duplicates matched the original host radix heap. The remaining expense was replacing the spatial inputs around successive minima. [Metal heap](backward_global_heap.metal) · [Live route integration](backward_global_study.py)

| Video window | Pending keys at entry → exit | New keys / stale keys retired | First-use via squares / fresh site writes | Commands / commands with zero settlements | Patch input / returned bytes |
|---|---:|---:|---:|---:|---:|
| 20,413 | 12,382 → 12,550 | 600 / 176 | 287 / 1,000 | 132 / 14 | 52,151,088 / 17,503,104 |
| 20,818 | 2,556 → 2,563 | 339 / 76 | 278 / 1,621 | 154 / 15 | 60,842,936 / 20,419,776 |

The GPU requested a radius-four rectangle around the current minimum whenever it needed a vertex or adjacent square outside the supplied rectangle. It kept its queue while the host gathered the next rectangle. A host mirror maintained labels, the via cache and the scalar radix state for comparison and resumption. An independent replay started with the actual entry keys, regenerated every push and stale removal, checked each device minimum against the complete scalar settlement stream, and reproduced both final key multisets. It also checked each first-use via price, called-site mask and written-site mask against the earlier scalar access ledger. [All 286 dispatches](backward-global-runs.csv) · [Independent replay](backward_global_evidence.py)

M4 command time including synchronization summed to 33.561 and 34.178 ms respectively. Gather took 110.894 and 15.477 ms, including the initial queue setup of 98.752 and 0.065 ms. Encoding and upload took another 10.726 and 12.855 ms. The input byte counts above cover the spatial dispatches. Initializing the resident heap also copied eight bytes per entry key and a four-byte count. The raw archive includes each serialized input and returned state, the initialization and handback keys, the complete video session and a fresh import. [Raw global-queue evidence](m4-backward-global-queue.zip)

A replay then retained all previously loaded spatial regions for each 256-settlement interval. It triggered a load only when the **current raw heap minimum** needed an absent vertex or square, including the vertex lookup for stale keys. With no evictions, radius-four loads fell to **24 and 25**, costing 6,320,320 and 7,762,412 input bytes respectively. This assumes the device keeps authoritative labels, site entries and square prices between loads. It charges each newly loaded record once and the parameter and span blocks per refill. Directory traffic, final handback and synchronization are additional costs.

For comparison with the three original HIP trials, allocate half the complete block-build time uniformly across its scalar settlements. The allowance for 256 settlements is 64.73 [63.14–65.95] µs in window 20,413 and 43.62 [42.81–45.13] µs in 20,818. Even at StudyPC's 63.015 GB/s PCIe ceiling, just loading the retained-region inputs would take 100.30 and 123.18 µs. These allowances depend on the uniform allocation. They identify a concrete requirement for this design: keep board fields available across builds or derive a smaller set of changed inputs before trying to meet the budget with fewer commands. [Per-trial StudyPC clocks and full-route phase sums](corner-refill-clocks.csv)

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro correctness | 77.668630 | 18.385900 | 96.054530 | 112.973 | 113.187028 |

The single trial supplies the median and both range endpoints in each column. The complete scalar session, all non-time logical report and phase fields, 715,034,267 expansions, 22,410 ordered fine-window digests and 32,881,070 ordered backward settlements matched. Fresh KiCad 10.0.8 reproduced 1,347 of 1,458 connections, 707 vias and zero new violations. Negotiation made zero block-grid calls. The 3× whole-video target remains open on StudyPC.

### Returning only committed backward-search changes

The device returned 26,528 and 28,660 bytes for the two 256-settlement second-chance prefixes. Returning the complete patch previously took 17,503,104 and 20,419,776 bytes. In all 286 commands, applying the mutations to the host's entry state reproduced every byte of the previous full return, including pending labels and cache entries never consulted again. The reference route supplied the expected output only during verification. [Independent reconstruction and scalar mask checks](backward_mutation_evidence.py)

| Held-out video window | Commands | Accepted offers | Fresh sites / via squares | Full return → mutation return (bytes) | Read and apply (ms) | GPU command and synchronization (ms) |
|---|---:|---:|---:|---:|---:|---:|
| 20,413 | 132 | 600 | 1,000 / 287 | 17,503,104 → 26,528 | 0.074 | 32.712 |
| 20,818 | 154 | 339 | 1,621 / 278 | 20,419,776 → 28,660 | 0.063 | 35.942 |

A settled vertex needs one word identifying the local slot. An improving offer adds the distance and priority bits. A fresh site adds its memo value. A newly evaluated via square adds its price, called-site mask and written-site mask. The GPU emits these records as the mutations occur. The table includes status, stream length and ordered pop records in the return bytes. Heap initialization and the final key audit are separate. Both final pending key multisets matched, with 12,550 and 2,563 keys. [Implementation](backward_mutation_study.py) · [All commands and clocks](backward-mutation-runs.csv)

Handback now costs about 0.15% and 0.14% of the previous spatial return. The commands still load 52,151,088 and 60,842,936 input bytes, respectively. At the ideal StudyPC PCIe ceiling, the compact returns alone would need 0.42 and 0.45 µs over each prefix. Loading the inputs would need 828 and 966 µs. The next cost to address is inbound spatial data and the wait on each refill. These are conditional link calculations. The recorded M4 costs include host gather, buffer preparation, command and wait, reconstruction, scalar mirroring and validation. Diagnostic hashing and file I/O also count toward the whole-process clock. [Raw mutation logs, complete session, pins and fresh KiCad import](m4-backward-mutations.zip)

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro correctness | 77.723800 | 18.561000 | 96.284800 | 113.281 | 113.489838 |

This single observation gives the median and both range endpoints for each column. The scalar session, every non-time report and phase field, all 22,410 fine-window streams and 32,881,070 ordered backward settlements matched. Fresh KiCad 10.0.8 reproduced 1,347 of 1,458 connections, 707 vias and zero new violations. Negotiation made zero block-grid calls.

### How much of the refill input repeats?

On the two 256-settlement backward prefixes, a dictionary of 16-byte blocks and groups of eight block indices reduced the serialized input to 3,357,728 and 3,609,168 bytes. At the ideal StudyPC link rate those transfers alone would take 53.28 and 57.27 µs. The second prefix exceeds even its largest conditional allowance of 45.13 µs. The first fits its 63.14–65.95 µs allowance on bytes alone. It still has 132 synchronous commands, plus gather, encoding, heap setup and handback.

| Original video samples | Input bytes | Best single-level input bytes (block width) | Two-level input bytes (16-byte blocks, groups of 8) |
|---|---:|---:|---:|
| Backward window 20,413, all 132 refills | 52,151,088 | 4,661,680 (64) | 3,357,728 |
| Backward window 20,818, all 154 refills | 60,842,936 | 5,421,304 (64) | 3,609,168 |
| Forward negotiation, 12 held-out samples | 3,221,840 | 2,598,956 (16) | 2,998,212 |
| Forward second chance, 12 held-out samples | 2,345,444 | 2,111,608 (16) | 2,324,760 |

Each window starts with empty dictionaries. The encoder sees only the current packet and blocks accepted earlier in the same window. It compares the complete block contents, assigns IDs in first-use order and pads the final block with zeros. The second level stores groups of 32-bit leaf references. Top-level indices use 16 bits until the dictionary exceeds 65,536 entries, then 32 bits. The totals include each new dictionary entry, indices, word padding and a 16- or 24-byte command header. A literal that is smaller than the indexed body leaves the dictionary untouched. The forward inputs are the existing generation-filtered field packets. The independent reader reconstructed the original byte string for each of 322 inputs under all eight layouts. [Encoder and decoder](block_dictionary.py) · [Every dispatch, dictionary size and wire digest](block-dictionary-runs.csv)

For the 14 previously extended forward samples, the single-level 16-byte format needs 900,848 bytes in negotiation and 1,423,544 in second chance. Under the prior uniform per-pop allocation, negotiation exceeds all three HIP allowances by 0.59–1.00 µs even before command overhead. Second chance leaves 1.66–2.61 µs across nine handoffs. These are transfer ceilings from the original HIP clocks. This byte screen adds no whole-route timing observations. [Original per-trial clocks and link](studypc-current-label-link.json)

### Decoding the backward dictionary in a complete route

Metal decoded the two-level dictionary into the writable patch before advancing its resident queue. Across all 286 commands, the bytes actually supplied matched the independent encoder, and the committed mutations matched the earlier dense-input route byte for byte. Both 256-settlement prefixes also returned exactly the original pending key multisets, including duplicates. The second prefix grew the leaf buffer once, copying 1,048,576 bytes on the device. The host sent each immutable block only on first use. [Native decoder and gather integration](backward_dictionary_study.py) · [All commands, bytes and clocks](backward-dictionary-runs.csv)

| Held-out second-chance window | Gather (ms) | Stage and allocate (ms) | Encode and store new blocks (ms) | Encode commands (ms) | GPU decode, walk and wait (ms) | Read and apply (ms) |
|---|---:|---:|---:|---:|---:|---:|
| 20,413, 132 refills | 46.085 | 0.847 | 39.205 | 1.349 | 36.116 | 0.071 |
| 20,818, 154 refills | 15.147 | 0.973 | 45.759 | 1.475 | 42.599 | 0.091 |

The M4 clocks sum over commands in each prefix. Gather includes initial heap setup of 34.367 and 0.068 ms respectively. The CSV also records per-command setup, host queue mirroring and validation. Diagnostic journal writes and hashing contribute to whole-process time. The encoder still scans each dense input to find duplicate blocks. Tracking changes where the router writes them and keeping several regions resident would address that scan and the 132/154 waits. Negotiation made zero backward block-grid calls. The earlier forward packet screen is the evidence for that phase.

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro dictionary correctness | 78.580120 | 18.595500 | 97.175620 | 113.967 | 114.249158 |

One completed trial gives the same median and both range endpoints in each column. The complete canonical session, all non-time report fields, 22,410 ordered fine windows and 32,881,070 backward settlements matched. A fresh same-export KiCad 10.0.8 import reproduced 1,347/1,458 connections, 707 vias and zero new violations. The archive includes the session, verified images and settings, phase report, process journal, import checks, and actual transfers and results for both prefixes. [Raw M4 route and journals](m4-backward-dictionary.zip) · [Independent verification](backward_dictionary_evidence.py)

The first implementation incorrectly capped the leaf table at 65,536 entries. It exited at refill 98 of window 20,818 after 103.955667 s and produced no completed session or phase report. The failed job and partials were preserved separately (archive SHA-256 `16038ce9a298b226abf29696852ad13992d779acb8c81d7d982c6bf8da8c8825`). The completed implementation grew the dictionary on device and preserved the indices of all 74,328 leaves in that window. This is M4 correctness evidence. Project speed and the 3× target still require isolated complete StudyPC routes.

### Keeping backward regions across refills

Metal completed the same 256 ordered settlements in each second-chance holdout with **24 and 25 refills**, down from 132 and 154. The device could follow the global heap minimum back into any loaded region. It retained vertex labels, track and via square prices, fine-cell operands, site memos and occupancy at board coordinates. On a miss it requested another radius-four rectangle. The host supplied only first-use records and set the vertex and square validity bytes. The live run used the original heap order, including stale keys, and kept the scalar mirror and fallback. Negotiation made zero backward calls.

| Window | Commands | Host gather (MB) | Shared-buffer input including cold directories (MB) | Returned bytes | Gather / setup / upload (ms) | Command and wait / read and apply (ms) |
|---|---:|---:|---:|---:|---:|---:|
| 20,413 | 24 | 9.482 | 6.844 | 24,368 | 110.549 / 0.675 / 3.073 | 31.917 / 0.072 |
| 20,818 | 25 | 9.877 | 8.288 | 26,080 | 3.590 / 0.241 / 3.440 | 29.002 / 0.050 |

These M4 component clocks include 107.352 and 0.058 ms of initial heap setup in gather. Shared-buffer input counts bytes the host wrote, including 512,622 bytes to clear the two directories in each build. Allocations reserve full-grid address space. The live candidate transferred first-use records uncompressed, requiring at least 108.61 and 131.53 µs at the ideal StudyPC link rate for spatial input alone. The prior dictionary used fewer bytes but still issued a command for each current rectangle. An independent verifier mapped all previous command-local mutations to board coordinates. The new run reproduced every pop, mutation payload and mutation order across the different command boundaries, as well as both complete final pending heaps. [Per-command bytes and clocks](backward-regions-runs.csv) · [Verifier](resident_regions_evidence.py) · [Metal and host changes](resident_regions_study.py)

A separate encoding screen retained the prior device writes and sent only initial values or corrections. No reused location needed a correction on either the original 286 gathers or the new 49. For new records, each group of up to 64 transmits its individual fields as constants, exceptions to a common value, or literals. The decoder rebuilt every input byte, including stale memo fields. On the 49 new gathers this would require 1,234,960 and 1,890,632 bytes. Charging the live directory clears and validity writes plus the fine-grid dimensions gives **1,758,489 and 2,416,691 bytes**. At the ideal StudyPC link ceiling that is 27.91 and 38.35 µs before heap initialization, handback, encoding, decoding or synchronization. The second window has only 42.81–45.13 µs in the conditional 256-settlement budget. These are modeled transfers. The remaining experimental question is how cheaply a device can consume first-use data and how many host waits it can eliminate. [Encoding and decoding](spatial_refill.py) · [Original 286 gathers](spatial-refills.csv)

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro retained regions | 78.392250 | 18.481700 | 96.873950 | 113.864 | 114.205474 |

The single observation supplies the median and both range endpoints. The complete scalar session, all non-time report fields, 22,410 fine-window streams and 32,881,070 backward settlements matched. Fresh KiCad 10.0.8 reproduced 1,347/1,458 connections, 707 vias and zero new violations. [Raw session, gathered records, ordered mutations, pins, process and import](m4-backward-regions.zip)

### Forward packet transfers measured inside the route

The M4 sent 3,880,352 bytes for 18 negotiation handoffs and 3,223,816 for 18 second-chance handoffs. The existing generation-filtered field packets needed 4,774,916 and 3,673,268 bytes. A 16-byte block dictionary reduced the actual input by 18.7% and 12.2%. The dictionary started empty in each sampled window, retained its blocks until the second handoff, and used a literal when indexing would cost more. Metal decoded the received block indices before running the existing field decoder and forward search. All 36 transmitted packets matched the independent encoder. Every returned device record, heuristic probe and commit matched the independent generation-filtered route. [Native integration](forward_dictionary_study.py) · [Verifier](forward_dictionary_evidence.py)

| Held-out phase, 12 handoffs each | Committed pops | Field packet → dictionary (bytes) | Gather (ms) | Field encode / dictionary encode (ms) | Allocate and encode commands (ms) | Command and wait (ms) | Readback (ms) |
|---|---:|---:|---:|---:|---:|---:|---:|
| Negotiation | 1,467 | 3,221,840 → 2,598,956 | 2.821 | 5.942 / 5.940 | 1.545 | 120.260 | 0.200 |
| Second chance | 1,952 | 2,345,444 → 2,111,608 | 5.204 | 5.816 / 4.467 | 1.330 | 106.670 | 0.278 |

Building the Metal pipelines added 45.805 ms on the first negotiation holdout. The table's command clock includes device-local dictionary copies, both decoding steps where needed, the search and synchronization. Growing the private dictionary copied another 870,000 bytes on the negotiation holdouts and 526,480 on the second-chance holdouts within the device. Both literal fallbacks occurred in second chance. Host result application and diagnostic file I/O are included in the whole process. [All 36 component clocks and payloads](forward-dictionary-runs.csv)

On the 14 longer prefixes used for the original conditional StudyPC budget, the measured payload sizes reproduce the earlier byte screen. Negotiation exceeds the input-only allowance in every original HIP trial. Second chance leaves only 1.66–2.61 µs for nine handoffs even at the ideal link ceiling. This M4 route establishes where the bytes go and what the current implementation spends to generate and consume them. A different representation or longer device ownership is needed for negotiation before this design warrants project-speed qualification.

| Complete video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| M4 Pro forward dictionary | 82.488380 | 18.955300 | 101.443680 | 118.819 | 119.108960 |

The median and both range endpoints equal the single observation for this candidate. Canonical scalar copper, every non-time report field and all 22,410 ordered fine-window digests matched. A fresh same-export KiCad 10.0.8 import reproduced 1,347/1,458 connections, 707 vias and zero new violations. [Raw session, wire bytes, device outputs, clocks, source and image pins, fresh import](m4-forward-dictionary.zip)

### Packing the first use of each retained backward row

On the two second-chance holdouts, Metal consumed **945,780 and 1,142,912 host input bytes** to settle the next 256 entries in each global backward heap. The previous retained-region implementation needed 6,843,849 and 8,288,471 bytes at the same 24 and 25 command boundaries. The host grouped first-use addresses by row and layer and encoded each field as zeros, a constant, literals, packed differences from a minimum, or sparse exceptions. Metal cleared its two validity directories locally (512,624 bytes per build), decoded the new rows at their board addresses, then continued the search. Reconstructing each dense input from the actual wire and replaying the returned mutations recovered the independent byte stream and both final pending heaps. [Native encoder](packed_region_rows.hpp) · [Metal decoder](packed_region_rows.metal) · [Independent destination and mutation checks](packed_region_evidence.py)

| Second-chance window | Commands | Encoded runs | Output bytes | Gather / setup (ms) | Pack / upload and encode (ms) | Command and wait / read and apply (ms) |
|---|---:|---:|---:|---:|---:|---:|
| 20,413 | 24 | 16,418 | 24,368 | 65.856 / 0.615 | 2.302 / 0.695 | 27.991 / 0.062 |
| 20,818 | 25 | 20,536 | 26,080 | 3.458 / 0.148 | 2.873 / 0.645 | 29.238 / 0.063 |

At StudyPC's ideal one-way PCIe ceiling, these measured spatial inputs alone would take 15.01 and 18.14 µs. The respective budgets under the earlier uniform half-build allocation are 64.73 [63.14–65.95] and 43.62 [42.81–45.13] µs. Heap initialization, host preparation, execution, synchronization and handback all need time from that budget. The table gives M4 component clocks. A StudyPC implementation would need to measure elapsed device work and how often queue progress requires a host wait. [All 49 commands and clocks](backward-packed-rows-runs.csv) · [Raw route and mutations](m4-backward-packed-rows.zip)

### Passing directed track geometry to the live forward search

Eleven handoffs had stopped when the device needed an exact terminal or near-track edge decision. Preparing eight directed allow bits per staged node extended **every one** against its independent CPU continuation. The device returned which directions it consulted and allowed on each committed pop. The host rechecked those decisions in scalar direction order and updated the ordinary cache and work counters. The input comparison recovered the original generation-filtered packet's dense fields after clearing only the added direction bits. The earlier forward block dictionary is a separate candidate. [Source preparation](forward_geometry_study.py) · [Packet, callback, queue and scalar continuation checks](forward_geometry_evidence.py)

| Selected phase | Handoffs | Earlier → new pops | Earlier → new input bytes | Prepared terminal / near-edge checks | Consumed terminal / near-edge checks |
|---|---:|---:|---:|---:|---:|
| Negotiation | 8 | 899 → 1,350 | 2,040,020 → 2,078,260 | 92 / 34,127 | 0 / 60 |
| Second chance | 3 | 148 → 946 | 614,416 → 637,548 | 3,044 / 24,814 | 0 / 73 |

Seven prefixes next needed spatial data outside the patch, one reached the external queue floor, and three reached the end of their 128 independent oracle rows. The largest second-chance change was window 20,273, from 138 to 808 pops. Across all selected handoffs the host prepared 62,077 directed decisions. The committed prefixes used 133, all near edges and all allowed. A demand-driven design could validate the requested edges before committing a prefix. Denials and terminal checks still need live coverage for that design.

| Held-out phase | Handoffs | Earlier → new pops | Input bytes | Gather / field packing (ms) | Allocation / command encode (ms) | Command and wait / read (ms) |
|---|---:|---:|---:|---:|---:|---:|
| Negotiation | 4 | 124 → 187 | 1,085,256 | 2.465 / 2.228 | 0.272 / 0.148 | 33.474 / 0.056 |
| Second chance | 2 | 139 → 936 | 331,292 | 2.065 / 1.010 | 0.154 / 0.106 | 34.885 / 0.076 |

Applying the prior uniform per-eligible-pop integration allowance to the four negotiation holdouts gives a required input bandwidth of 763 GB/s [748–771] across the three original HIP trials. For the two second-chance holdouts it gives 34.9 GB/s [33.9–35.2]. The denominator in each case uses the newly committed pops. The StudyPC link ceiling is 63.015 GB/s, before overhead. The negotiation holdouts still need substantially more state to survive handoff. The second-chance result is sensitive to sample selection: including the third selected handoff raises its median requirement to 66.5 GB/s [64.6–67.1]. [Original trial clocks and placement policy](studypc-placement-cost.json) · [Allocation calculation](long_prefix_evidence.py)

First-use pipeline setup added 919.652 ms to the negotiation holdouts. Gather includes eager inspection of the edges. Command and wait includes field decoding and exact search. Each row in the CSV records the next stopping condition, byte count and both prepared and committed callback counts. [All 11 handoffs](forward-track-geometry-runs.csv) · [Raw route, field packets, device outputs, import and pins](m4-forward-track-geometry.zip)

| Complete M4 video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Packed backward rows | 79.109330 | 18.971100 | 98.080430 | 115.223 | 115.535582 |
| Directed forward geometry | 84.377220 | 18.967200 | 103.344420 | 120.948 | 121.339884 |

Each candidate has one correctness trial on video. Its median, minimum and maximum equal the recorded observation in every column. Both canonical scalar sessions, full non-time reports and all 22,410 ordered fine windows matched. The packed backward route also matched all 32,881,070 backward settlements. Each fresh same-export KiCad 10.0.8 import reproduced 1,347/1,458 connections, 707 vias and zero new violations. Project speed and all-board qualification remain open.

### Prefetching backward regions from the pending heap

The two second-chance prefixes completed 256 ordered settlements each in **three and two Metal commands**, down from 24 and 25. At a spatial miss the host inspected the current minimum and the 256 keys ranked immediately after it in the live device heap. It loaded the usual radius-four region for the minimum and smaller radius-one regions for pending keys whose adjacent squares were still missing. One packed upload served the whole group. The GPU retained the heap and loaded fields, including its own mutations, until the next missing operand. No lookahead past the current queue was used.

| Second-chance window | Commands before → after | Settlements in each new command | Regions | Packed input before → after (bytes) | Returned mutation and pop data, including headers (bytes) | Heap reads for ranking (bytes) |
|---|---:|---|---:|---:|---:|---:|
| 20,413 | 24 → 3 | 28, 186, 42 | 99 | 945,780 → 783,948 | 23,948 | 12,324 |
| 20,818 | 25 → 2 | 190, 66 | 78 | 1,142,912 → 627,720 | 25,620 | 8,136 |

An independent replay priced seven policies using only the heap available before each raw key was processed. It charged speculative loads even when their keys later proved stale. Sixteen additional keys at radius one yielded 15 and 13 commands, 64 yielded six and five, and 256 yielded three and two. Radius four for all 256 yielded two commands in both windows, at the cost of 6.39 and 7.76 MB of distinct spatial fields before packing. The radius-one choice used 3.87 and 3.07 MB. We chose it using these two existing holdouts, so they also inform the policy choice. [All policies and individual predicted boundaries](backward-prefetch-policies.csv) · [Causal replay](backward_prefetch.py)

In the live run a separate heap of indices visited just enough of the resident binary heap to find the ranked keys, preserving duplicates and priority ties. The independent scalar replay reproduced all five ordered key lists and every rectangle. Decoding the real uploads reconstructed every gathered field across all 177 regions. All 4,637 committed mutations, all 512 settled vertices and distances, and both complete final pending heaps matched the earlier independent streams. [Native integration](backward_prefetch_study.py) · [Verifier](backward_prefetch_evidence.py)

| M4 window | Gather, including rank (ms) | Rank alone (ms) | Buffer setup / packing / upload and encode (ms) | Command and wait (ms) | Read and apply (ms) |
|---|---:|---:|---:|---:|---:|
| 20,413 | 85.913 | 0.050 | 0.641 / 1.690 / 0.575 | 28.773 | 0.052 |
| 20,818 | 2.028 | 0.030 | 0.133 / 1.371 / 0.142 | 23.142 | 0.045 |

Gather includes 83.070 and 0.067 ms of initial pipeline and heap setup, plus writing the ranked-key audit file. Spatial gather read 5,567,076 and 4,259,112 bytes, including overlapping rectangles and configuration. Each build also cleared 512,624 device-local directory bytes. The command clock includes unpacking and a single GPU thread walking the heap. That work still occupied tens of milliseconds on the M4 even with only two or three waits. [Per-command fields, bytes, clocks and mutations](backward-prefetch-runs.csv)

For a discrete-device budget, charge one transfer of the entire initial and final heap, the actual ranked-key reads, packed inputs and returned changes, serialized at the measured StudyPC link's ideal 63.015 GB/s ceiling. The two prefixes would need at least 16.18 and 11.15 µs under that assumption. Allocating half of each original HIP block-build time uniformly by settlements then leaves **16.18 [15.65–16.59] and 16.24 [15.83–16.99] µs per command** for all remaining work. Reading scattered heap entries from the host could cost substantially more on a discrete GPU. Ranking on device and returning a short list of uncovered rectangles would avoid those scattered host reads. A StudyPC implementation also needs to measure the heap walk itself. [All original CPU and HIP trials with their phase sums, whole clocks and transfer assumptions](backward-prefetch-clocks.csv)

| Complete M4 video correctness trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Ranked backward prefetch | 78.961810 | 18.619900 | 97.581710 | 114.830 | 115.127779 |

For this one trial the median and both range endpoints equal the observation. The canonical scalar session, every non-time report field, all 22,410 ordered fine windows and 32,881,070 backward settlements matched. Fresh same-export KiCad 10.0.8 reproduced 1,347/1,458 connections, 707 vias and zero new violations. Negotiation made zero block-grid backward calls. Project speed and all-board qualification remain open. [Full M4 route, exact input records, device answers, build pins and KiCad import](m4-backward-prefetch.zip)

### Measuring the ranked backward heap on StudyPC

In a complete video route on StudyPC, the RX 9070 XT executed all five backward handoffs previously validated on Metal. HIP events around the search kernel measured **40.799 ms for 256 settlements in window 20,413 and 34.107 ms for 256 in 20,818**. These intervals cover the ordered heap, neighbor offers, via evaluation and mutation logging. Events around the unpack kernel totalled 0.450 and 0.076 ms. Reducing transferred bytes alone leaves the measured cost of the single-thread search.

The HIP version ranked pending keys on the device. At each handoff it returned 257 keys to the host, which selected the uncovered rectangles and packed their first-use records. HIP launched one thread per backward heap walk and up to 64 per row to unpack spatial fields. The host maintained the scalar search and checked every device settlement. All five ranked lists, packed input streams, result headers, pop records and mutation streams were byte-identical to the independent M4 evidence. Both complete final heaps, including duplicate keys, matched scalar. [HIP implementation](radeon_backward.hip) · [Shader generation and pinned inputs](radeon_backward_study.py) · [Independent result checks](radeon_backward_evidence.py)

| Video window | Commands | Packed rows + spans sent (bytes) | Ranked keys + results returned (bytes) | GPU unpack / walk (ms) | Host command and wait (ms) | Scalar mirror (ms) |
|---|---:|---:|---:|---:|---:|---:|
| 20,413 | 3 | 783,192 + 396 | 6,168 + 23,948 | 0.450 / 40.799 | 42.617 | 0.729 |
| 20,818 | 2 | 627,216 + 264 | 4,112 + 25,620 | 0.076 / 34.107 | 34.502 | 0.702 |

The table counts explicit payload copies during the five commands. Kernel arguments, initial and final heaps, and runtime or protocol traffic are additional. Gather, including device ranking and its readback, took 17.493 and 15.950 ms. Ranking accounted for 10.341 and 5.124 ms of those intervals. Spatial-buffer setup took 40.226 and 3.061 ms, host packing 3.377 and 2.610 ms, explicit input uploads 1.770 and 2.172 ms, and result readback and application 2.156 and 3.354 ms. The scalar mirror clock includes the ordinary scalar updates and checks of each returned pop in the same instrumented route. It is a diagnostic comparison. GPU events are inside the host command-and-wait clock. [All five component measurements](studypc-ranked-backward-runs.csv)

Under the prior assumption that each settlement gets an equal share of half the original block-build time, the entire 256-settlement allowances were 0.0647 ms [0.0631–0.0659] and 0.0436 ms [0.0428–0.0451] across three original HIP trials. The measured search event intervals alone exceed those conditional allowances on both selected prefixes. Seven prefetch policies were screened on these same two windows before this port. Generalizing the result requires independent cases, and a candidate for project-speed qualification needs to reduce the work done serially per settlement. Negotiation makes zero block-grid backward calls. [Original per-trial clocks and model](backward-prefetch-clocks.csv)

| Complete StudyPC video audit | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Ranked HIP backward search | 102.659560 | 30.131000 | 132.790560 | 162.547 | 162.818402 |

This one audit supplies the median and both range endpoints for each column. It used one router thread and large pages on the Ryzen 9 9950X3D2 with the pinned gfx1201 nightly runtime. The host process observations recorded the owned harness and its single router. The complete canonical scalar session and full non-time logical report matched, including the phase work, all 22,410 ordered fine windows and all 32,881,070 backward settlements. A fresh same-export KiCad 10.0.8 import reproduced 1,347/1,458 connections, 707 vias and zero new violations. The speed of a release implementation and the all-board comparison remain open. [Complete route, native binary, pins, process observations, handoffs and fresh KiCad import](studypc-ranked-backward.zip)

The first attempt queried HIP adapter zero after the router selected its device. Its guard stopped the process before any backward kernel ran, after 121.184027 s. The incomplete log, 153,224,804-byte partial corner trace, settings, image and process journal were archived on StudyPC in `ranked-backward-v1-partial.tar.gz` (SHA-256 `d6c8e8e9aece79d7b9277242dd8235ad0ff337cb988dcb98a0f1da265c0f1949`). The completed build queried the active HIP device and checked its name and architecture before both prefixes.

### Splitting the entry queue from new backward offers on StudyPC

The RX 9070 XT kept the original ranked keys in a sorted array and advanced a cursor when it consumed one. New offers went into a separate binary heap in the workgroup's shared memory. The next key was the lesser of the next entry and the generated heap minimum, ordered by priority bits and node ID. An exact tie consumed the entry first. One lane still performed each settlement and issued offers in scalar order. Across refills the workgroup saved and restored only the generated heap. Ranking merged the entry suffix with an ordered iterator over that heap. [Changes against the previous HIP build](radeon-split-queue.patch)

| Second-chance window | Original keys | Entry keys consumed | Generated keys remaining | Final readback, previous → split (bytes) | Command and wait, previous → split (ms) | Split scalar mirror (ms) |
|---|---:|---:|---:|---:|---:|---:|
| 20,413 | 12,382 | 388 | 556 | 100,404 → 4,456 | 42.617 → 14.843 | 0.517 |
| 20,818 | 2,556 | 314 | 321 | 20,508 → 2,576 | 34.502 → 18.054 | 0.304 |

Each observation covers 256 settlements on the same video prefix, in three and two commands respectively. Final readback includes the old four-byte size or the two new four-byte counters. The host already owned the untouched suffix and compared the reconstructed **complete** final multiset with scalar. A replay of the independently checked settlement and offer streams reproduced the generated heap size and entry cursor at all five boundaries, including stale retirements. All 512 pop records, 4,637 mutations, five ranked lists, input packets and device answers matched the independent M4 run. The original rank and answer payloads still crossed the link. Each command also returned eight bytes of diagnostic counters. [Per-command data](studypc-split-backward-runs.csv) · [Replay and clock checks](radeon_split_evidence.py)

The four-layer offer bound reserved 49,152 shared bytes per launch. The first window restored 4,448 bytes and saved 8,896 bytes across commands. The second restored 1,816 and saved 4,384. These were device-local copies. A device allocation limit would select global memory for the generated heap. Both observed builds used shared memory. In window 20,413 the unpack and walk events summed to 0.136 and 13.659 ms respectively. In 20,818 the final command reported **−0.038380 ms** for unpacking. The CSV retains the raw pair and marks it inconsistent. The host command-and-wait clock covers both kernels and synchronization on every command.

Gather (including ranking and readback) took 12.430/7.034 ms, spatial buffer setup 13.374/1.568 ms, packing 3.469/2.236 ms, explicit uploads 1.618/1.121 ms and read/apply 2.033/1.420 ms. Even the host command-and-wait intervals alone exceeded the prior conditional half-build allowances of 0.0647/0.0436 ms. The two runs per window shown above used different implementations, one observation each. The shorter waits and smaller handbacks on these prefixes leave the serial settlement work far outside that budget. Negotiation makes zero block-grid backward calls.

| Complete StudyPC video diagnostic | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Split backward queue | 84.697990 | 23.489400 | 108.187390 | 131.147 | 131.324143 |

This one trial supplies the median and both range endpoints in each column. The process observations recorded one router at a time. The canonical scalar session and full non-time report matched, including 715,034,267 expansions, 22,410 ordered fine windows and the digest of 32,881,070 backward settlements. Fresh same-export KiCad 10.0.8 reproduced 1,347/1,458 connections, 707 vias and zero new violations. The two prefixes were selected during earlier studies. Whole-route speed and all-board qualification remain open. [Pinned source and executable, commands, logs, real packets, complete route and fresh import](studypc-split-backward.zip)

### How much backward work is ready in the next 32 pending keys?

The complete StudyPC video route exposed **12.63 settlements per batch** in second chance when a batch could use any of the next 32 raw keys present at entry. Requiring disjoint neighborhoods across layers reduced this to **1.54 settlements per batch**. These are counts from two observers attached to the live scalar backward search. A parallel implementation would still have to price and commit the offers. The RX 9070 XT supplied the route's ordinary HIP price batches.

At each batch entry the observers read the current ordered queue, including duplicate and stale keys. They accepted consecutive entries while each matched the actual next minimum. An intervening new key caused the unused suffix to be discarded and the queue ranked again. The spatial guard ended a proposal before the first pair of corners whose 3×3 vertex neighborhoods overlapped in XY on any layer. This covers possible label writes from planar moves, via destinations and memo writes inside incident squares. It also charges boundaries and blocked moves their full possible footprint. The unguarded count allows overlapping reads and writes. Both observers checked every raw minimum against the original heap, which retained its radix ordering and low-key fallback. Stale and cap pops consumed slots and settled zero corners. [Observer and source preparation](pending_batches.hpp) · [Integration](pending_batch_study.py)

| Video phase | Backward builds | Settlements | Raw pops | Rank-only batches | Guarded batches | Guarded batches settling zero / one corner |
|---|---:|---:|---:|---:|---:|---:|
| Negotiation | 0 | 0 | 0 | 0 | 0 | 0 / 0 |
| Endgame | 289 | 7,449,842 | 11,964,853 | 1,063,960 | 8,613,530 | 3,157,324 / 4,328,984 |
| Second chance | 456 | 14,884,196 | 19,911,049 | 1,178,466 | 9,683,525 | 2,302,258 / 4,103,980 |
| Cleanup | 437 | 10,547,032 | 17,029,768 | 1,401,759 | 11,483,685 | 4,342,880 / 5,354,411 |

In second chance, 5,026,495 raw pops were stale and 358 stopped at the cap. Rank-only batches staged 37,684,115 slots. A new priority interrupted 651,667 batches before their staged suffix could be consumed. With the spatial guard the corresponding counts were 20,825,386 slots and 502,767 interruptions. Only seven guarded batches settled all 32 corners. The earlier producer-based bound granted foreknowledge of the settlement order and required at least 564,535 batches. Dividing half of the three original HIP block-stage times by the observed batch counts gives **3.053 [3.020–3.174] µs per rank-only batch** or **0.372 [0.367–0.386] µs per guarded batch**, including all setup, pricing, commit and synchronization. These allowances use the complete second-chance block cost. A persistent GPU kernel could execute multiple batches per launch. [All six original CPU and HIP trial clocks and both allowances](pending-batch-clocks.csv)

Six builds outside the nine earlier price captures saved every push, settlement, stale pop and cap pop. The selection took the first build in each active phase with 100–500 settlements and the first with 3,000–10,000. An independent sorted-list replay reconstructed both observed batch histograms and the complete original settled-node sequences. A third policy reserved a raw slot for a key already known to be stale at batch entry but gave it no spatial footprint. It rechecked that prediction at retirement and restarted on any mismatch. It used only earlier pushes and settlements. [Replay](pending_batch_evidence.py)

| Phase | Video window | Settlements | Guarded batches | Guarded batches recognizing entry-stale keys |
|---|---:|---:|---:|---:|
| Endgame | 19,267 | 218 | 202 | 165 |
| Endgame | 19,275 | 8,045 | 12,818 | 7,154 |
| Second chance | 19,917 | 8,033 | 5,040 | 3,414 |
| Second chance | 19,919 | 163 | 128 | 111 |
| Cleanup | 21,058 | 235 | 147 | 118 |
| Cleanup | 21,081 | 3,986 | 3,582 | 1,908 |

Entry-stale filtering helped all six, but the larger second-chance case still averaged only 2.35 settlements per batch. A more selective guard could check the destinations and cache entries actually touched by each proposal, while validating the frontier and making cache writes visible in scalar order. The new measurements cover only the backward stage.

| Complete StudyPC video diagnostic | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Live pending-key observers | 82.227870 | 27.232400 | 109.460270 | 134.299 | 134.458090 |

This one observation is the median and both range endpoints for the diagnostic. One router ran with one thread and large pages. The session and full non-time report matched independent scalar, including 715,034,267 expansions, 22,410 fine windows and the full trace of 32,881,070 backward settlements. Fresh same-export KiCad 10.0.8 reproduced 1,347/1,458 connections, 707 vias and zero new violations. The diagnostic supplies no release-speed measurement. The first stage failed to compile when removing an old hook also removed the expansion-counter declaration. StudyPC retained that build and its logs in `pending-batches-v1-build-failure.tar.gz` (SHA-256 `5629dbf283c5834983df06483b0a36e8deccb8c3687e75366e510b13b07690aa`). The corrected stage produced the single completed route. [All 1,182 build rows for each policy, six raw queue streams, complete route, binary and fresh import](studypc-pending-batches.zip)

### Pricing pending backward corners together on the Radeon

One RX 9070 XT wave priced up to 32 pending corners against the same live input state. Each lane read its origin, priced eligible planar and via moves, and recorded tentative offers and cache writes in private scratch space. One lane then committed proposals in queue order. It checked the current minimum before every retirement, discarded stale keys and retested each offer against the *current* destination distance. It could therefore preserve successive improvements to the same destination without requiring disjoint neighborhoods. Missing spatial input, a source or the active cap still returned control to the original search. [GPU implementation](backward_proposals.hpp) · [Pinned source preparation](backward_proposal_study.py)

The first build retried a proposal if an earlier corner had filled one of its previously uncached squares or fine sites. This caused 58 retries in window 20,413 and 37 in window 20,818. An independent interpreter decoded the real input packets, recalculated every proposed price at binary32 precision, and reproduced every batch's ranked-key hash, retirement count, settled-lane mask and exit condition. It also reproduced the ordered mutation words for all five handoffs, including fine-site writes, square prices, per-square call/write masks and intermediate label improvements. [Independent pricing and queue replay](backward_proposal_evidence.py)

The second build could use a square cached by another lane when its price bits matched. That avoided all tentative site and square writes for that square. For a still-uncached square, it could also drop an already completed identical site write and clear that site's bit in the square's write mask. An owner-site value of 65,534 can hide a larger unsaturated occupancy used in the original calculation, so that case retained the retry. Price mismatches also retained the retry. [Cache validation and journal compaction](backward_cache_commit.hpp)

| StudyPC second-chance prefix | Batches, retry → merge | Proposed keys, retry → merge | Raw keys retired / settlements | Priority interruptions after merging | Host command and wait, single lane / retry / merge (ms) | Scalar mirror in merged run (ms) |
|---|---:|---:|---:|---:|---:|---:|
| 20,413 | 79 → 28 | 2,528 → 896 | 432 / 256 | 15 | 14.843 / 38.834 / 17.571 | 0.370 |
| 20,818 | 42 → 11 | 1,344 → 352 | 332 / 256 | 0 | 18.054 / 24.342 / 12.018 | 0.250 |

The live batch ledgers matched the independent prediction for the merged policy, including zero remaining square or site conflicts. In 20,413 the replay suppressed 53 duplicate square writes and their 64 tentative site writes, plus 157 redundant site writes inside other squares. In 20,818 the counts were 29, 320 and 140. Narrowing only the retrying policy to eight lanes in replay needed 108 and 68 batches. It issued fewer speculative offers but took more rounds in both windows. Only the 32-lane versions were timed. [Retrying GPU commands and clocks](studypc-backward-proposals-runs.csv) · [Merged GPU commands and clocks](studypc-backward-coalesce-runs.csv)

The merged wave evaluated 11,535 and 3,144 tentative destination offers. Ordered commit pushed 600 and 339 generated keys and retired 44 and 18 generated keys. To find the next 32 candidates, the device also temporarily removed and restored 69 and 33 generated keys, down from 406 and 119 pairs before merging writes. These operation counts are independently reconstructed from the device's ranked-key hashes, settled masks and returned journal. [Queue work for each command](backward-proposal-queue-work.csv)

Both versions used the same three and two host handoffs, input packets and final queue readbacks as the single-lane split queue. Both wave builds reserved 24,576 device bytes for tentative offers and cache writes, reused across rounds. The diagnostic batch buffer reserved 444,648 and 208,824 bytes in the two windows under the full queue bound. The merged build read back just 684 and 272 bytes of batch diagnostics. Its gather, spatial setup, host packing, upload and read/apply intervals were 13.769 / 14.367 / 2.869 / 1.479 / 2.466 ms in the first window and 6.194 / 1.972 / 2.137 / 1.015 / 1.737 ms in the second. Three unpack events across the two routes reported negative times. The per-command files retain the raw readings and flag each inconsistent pair. The table uses the monotonic host interval through GPU completion.

On these two selected prefixes merging redundant writes shortened the wait relative to retrying. Relative to the single lane the wait increased in the first window and decreased in the second. The earlier conditional half-build allocation gives the merged policy **2.312 [2.255–2.355] and 3.966 [3.892–4.103] µs per batch**, including all work. The observed command and wait alone used 17.571 and 12.018 ms for the complete prefixes, against total allowances of 0.0647 and 0.0436 ms. These cases establish exact GPU execution with overlapping corner neighborhoods. A release-speed verdict still requires full interleaved StudyPC routes and all-board qualification. [Original clocks and allocation assumption](backward-prefetch-clocks.csv)

| Complete StudyPC video diagnostic | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Wave retrying shared cache writes | 83.017090 | 21.992600 | 105.009690 | 126.382 | 126.612525 |
| Wave merging identical cache writes | 80.257020 | 20.915300 | 101.172320 | 121.746 | 121.954321 |

Each build has one diagnostic observation, so its median and both range endpoints equal the row shown. One router ran at a time with one thread and large pages on StudyPC. Both builds reproduced the five independent answers covering 512 settlements and 4,637 mutations, both complete final queues, the scalar session and every non-time report field. All 22,410 fine windows and the digest of 32,881,070 backward settlements matched. Both fresh same-export KiCad 10.0.8 imports returned 1,347/1,458 connections, 707 vias and zero new violations. Negotiation made zero block-grid backward calls. [Retrying route, source, executable and fresh import](studypc-backward-proposals.zip) · [Merged route, source, executable and fresh import](studypc-backward-coalesce.zip)

### Sharing complete forward field vectors

A new Metal decoder derives the destination and stride of each 64-word field from the tile layout. The host compares all 64 words before sharing a definition, including across different tiles and layers. A four-byte reference selects a literal, constant or palette in the current upload or in the first upload of the same window. The first packet stays immutable through the second command. Each new window starts cold. The format includes a dense fallback. All 36 live handoffs used the compact format. [Encoder](forward_vectors.hpp) · [Metal decoder](forward_vectors_decode.hpp) · [Independent dense-input verifier](forward_vectors_evidence.py)

| M4 video holdouts, six windows per phase | Negotiation | Second chance |
|---|---:|---:|
| Committed forward pops | 1,467 | 1,952 |
| Previous 16-byte block dictionary input, bytes | 2,598,956 | 2,111,608 |
| New input, first / second handoffs, bytes | 670,576 / 1,176,732 | 647,880 / 954,608 |
| Total new input, bytes | 1,847,308 | 1,602,488 |
| Useful result bytes, including heuristic probes | 158,480 | 209,756 |
| Largest first packet retained on device, bytes | 139,756 | 133,344 |
| Unique definition bytes avoided by retaining it | 14,496 | 10,892 |
| Gather / encode, ms | 2.865 / 5.797 | 5.343 / 5.909 |
| Allocate and encode commands / command and wait / readback, ms | 0.990 / 113.439 / 0.211 | 1.228 / 109.753 / 0.223 |

The 12 calibration handoffs used another 898,172 negotiation bytes and 796,328 second-chance bytes. Pipeline setup across the negotiation holdouts took 98.287 ms, including the first compilation. The wait includes device decoding and the existing single-lane forward expansion. Metal uses shared memory on this machine. The input counts cover the complete host-written wire image, including directories, flags, references, definitions and header. Result bytes count the distinct words read from the shared result buffer. The dense working buffer and the host's exact-key hash table are additional allocations. Each host dictionary entry holds a 256-byte key and four-byte reference before hash-table overhead. [All calibration and holdout costs, bytes, counts and digests](forward-vectors-runs.csv)

For the holdouts, attributing each definition to its first consumer assigns **551,380 bytes to parent and 543,080 to g** in negotiation, and **463,664 and 480,420 bytes** respectively in second chance. Site, board/price and halo definitions together cost just 92,436 and 83,304 bytes. Even removing every parent and g definition for free, while leaving the references and other fields intact, would leave 752,848 negotiation input bytes and 658,404 second-chance input bytes. Reducing label traffic and amortizing each gather over more committed pops both matter.

Under the earlier uniform per-eligible-pop allocation from the three original StudyPC HIP clocks, the 24 held-out handoffs require **165.50 [162.22–167.24] GB/s** for negotiation input and **81.05 [78.67–81.75] GB/s** for second-chance input. Serializing the useful returned words too raises those figures to 179.69 [176.14–181.59] and 91.65 [88.96–92.45] GB/s. Both phases exceed the ideal 63.015 GB/s link ceiling before setup or synchronization. The 14 previously selected long prefixes give a different answer. There the same round-trip calculation yields 61.15 [59.94–61.79] and 53.10 [51.55–53.56] GB/s. Selecting by realized prefix length would overstate the margin available at dispatch. The archive includes all six original CPU/HIP clock rows for each allocation, with phase sums and whole-process times.

| Complete M4 Pro video trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Shared field vectors | 80.858180 | 18.703000 | 99.561180 | 116.858 | 117.171134 |

This single correctness trial supplies its own median and both range endpoints. Every native wire byte matched the offline encoder, and the independent decoder checked every reconstructed word against the generation-filtered captures. The saved device records, ordered commitments, probe counts and all 22,410 fine-window digests matched. The complete canonical scalar session and full non-time report matched, including 715,034,267 expansions. A fresh same-export KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. An initial shell invocation failed before building or starting a router. Its logs are archived. Project speed still requires an integrated release candidate on StudyPC. [Complete route, wire packets, executable, source pins, clocks and fresh import](m4-forward-vectors.zip)

### Relative parent indices and packed integer residuals

Two changes target the largest forward field definitions. For each parent field, subtracting the current board node index makes neighboring predecessors repeat across the tile. A reversible swap preserves both the absent-parent sentinel and an ordinary predecessor at index one less than the current node. The decoder computes the index from the tile, layer and lane with the same edge clamping as the gather. For each 64-word field, the encoder also tries subtracting the minimum nonzero word and packing the unsigned differences at the exact bit width required by the maximum. A 64-bit presence mask is sent only when the field contains zeros. The encoder selects this representation only when it occupies fewer words than the existing constant, palette or literal definition. This arithmetic preserves every float bit in the cost and heuristic fields. The previous-window boundary, exact field equality checks, search, heap ordering and scalar fallback follow the shared-vector route. [Source preparation and Metal decoder](forward_residuals_study.py) · [Host packing](forward_residuals.hpp)

| Held-out input, 12 handoffs per phase (bytes) | Negotiation | Second chance |
|---|---:|---:|
| Previous shared-vector route | 1,847,308 | 1,602,488 |
| Relative parents alone, captured inputs | 1,458,496 | 1,287,772 |
| Packed residuals alone, captured inputs | 1,342,204 | 1,209,496 |
| Both changes, live M4 route | 1,072,852 | 986,388 |
| Useful output from the live route, including probes | 158,480 | 209,756 |

The two single-change encoders ran offline. The independent decoder checked their 72 packets against the pinned dense inputs. In the live route, first and second handoffs sent 411,476 and 661,376 bytes in negotiation, and 423,424 and 562,964 in second chance. Retaining the first packet for the second saved another 11,176 and 8,584 definition bytes respectively, compared with defining each borrowed vector once in the second packet. Peak retained host-written Metal buffer lengths were 84,492 and 85,988 bytes on these holdouts. New definitions first referenced by parent fields fell from 551,380 to 145,604 bytes in negotiation and from 463,664 to 138,020 in second chance. Definitions first referenced by g fell from 543,080 to 314,180 and from 480,420 to 278,644. The six calibration handoffs per phase used 527,932 and 450,124 input bytes. [Single-change reconstruction](forward_residuals_ablation.py) · [All live handoffs](forward-residuals-runs.csv)

| M4 held-out handoffs, summed (ms) | Gather | Encode | Allocate and encode commands | Command and wait | Readback |
|---|---:|---:|---:|---:|---:|
| Negotiation | 2.917 | 6.628 | 0.895 | 122.880 | 0.190 |
| Second chance | 5.202 | 6.727 | 1.071 | 107.928 | 0.270 |

Pipeline setup took another 100.077 ms across negotiation holdouts, including first use. These are M4 shared-memory diagnostic intervals. To price the wire on a discrete device, the existing uniform allocation assumes 3× eligible fine search and 2× second-chance backward work. Across the three original StudyPC HIP trials, the holdouts require 96.12 [94.21–97.13] GB/s negotiation input bandwidth and 49.89 [48.42–50.32] GB/s second-chance input bandwidth. Including the useful output at the same serialized rate raises those requirements to **110.31 [108.13–111.48] and 60.50 [58.72–61.02] GB/s**. The ideal link ceiling is 63.015 GB/s before protocol overhead.

The aggregate second-chance figure conceals four individual handoffs that exceed their allocations on bytes alone. Across all 12 second-chance handoffs, even an ideal link leaves just **0.791 [0.621–1.389] µs total** for all remaining integration. Only three of 12 negotiation handoffs fit individually. Their phase allocation falls short by 8.378 [8.153–8.494] µs in aggregate. This favors carrying search state through more ordered pops before returning to the host. Prefix length becomes known only after execution. The archive includes all 108 individual HIP margin calculations and all six original trial rows for the phase allocations. [Independent decoder and allocation](forward_residuals_evidence.py)

| Complete M4 Pro video correctness trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router report (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Relative parents and packed residuals | 81.138120 | 18.811700 | 99.949820 | 117.307 | 117.642603 |

There was one complete video trial. Its row supplies the median and both range endpoints for each clock. All 36 native packets matched the independent host capture, reconstructed every staged dense word and reproduced the saved device results, ordered commits and probe counts. The complete canonical scalar session, every non-time report field and 22,410 ordered fine windows matched. A fresh same-export KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. The first build stopped before routing because the private Objective-C++ target uses C++17. The failed build's settings and logs are archived. The corrected encoder uses ordinary integer operations. A project speed claim still requires interleaved full StudyPC release routes and all-board qualification. [Complete session, device output, fresh import, native source and clocks](m4-forward-residuals.zip)

### Retaining fields across one scalar fallback expansion

A complete M4 Pro video route made two new dispatches in each of 12 windows. The first began at accepted expansion 8,225. After the device committed its prefix, the host executed one ordinary scalar expansion. The second dispatch gathered the current top keys and tiles from that live frontier, then referenced exact field definitions in the immutable first upload. Its entry was determined by the first result. The host continued using its ordinary radix heap and heuristic cache throughout. Both commands had a 480-expansion limit so that the existing independent 1,024-row CPU continuations covered every possible outcome, including the intervening scalar expansion. [Exact source changes](forward_neighbor_study.py)

The windows were the five negotiation and seven second-chance **early** captures with a previously recorded long CPU continuation. Four negotiation and five second-chance windows belong to the original chronological holdouts. This selection favors windows whose original device prefix had reached 128 pops. The measured cold comparison below encodes the *same newly gathered inputs* with an empty dictionary. The verifier independently decoded both representations, including every parent index. [Verifier and cold encoder](forward_neighbor_evidence.py)

| Held-out forward handoffs | Negotiation, four pairs | Second chance, five pairs |
|---|---:|---:|
| Committed pops, first / second command | 718 / 632 | 1,141 / 1,224 |
| First upload, bytes | 271,304 | 380,800 |
| Second upload encoded cold, bytes | 280,752 | 378,944 |
| Actual second upload with first packet retained, bytes | 166,316 | 193,908 |
| Peak immutable first packet retained on device, bytes | 83,180 | 95,640 |
| Useful output over both commands, including probes, bytes | 173,156 | 294,384 |
| Second-gather fields at new locations / unchanged / changed at the same location | 4,253 / 8,849 / 865 | 3,427 / 12,572 / 1,344 |
| Words differing within the changed fields | 7,203 of 55,360 | 11,706 of 86,016 |

With retention, the second upload still transmitted 25,032 / 30,364 bytes of directories and 55,868 / 69,372 bytes of field references in negotiation / second chance. The host gathered and checked each 64-word field. The unchanged fields and the sparse changes at matching locations identify where sending only changed indices and words could save more. The second commands extended the held-out prefixes by between 3 and 260 negotiation pops and between 4 and 480 second-chance pops. Two second-chance commands reached the diagnostic cap. The three calibration windows committed another 691 negotiation and 1,204 second-chance pops, with 115,216 and 177,108 uploaded bytes. [Every command, boundary, result size, field count and component clock](forward-neighbor-runs.csv)

Replaying the **committed** first GPU result into the common 64-word fields accounted for nearly all of their changes. Across the held-out negotiation refills, the differences fell from 7,203 words to 16 of 621,696. In second chance they fell from 11,706 words to 67 of 890,624. Applying the one independent scalar fallback row then reproduced every common field word in all 12 pairs, including the calibration cases. The reconstruction expands duplicate edge-padding lanes and checks each word. It excludes packet headers, the pending queue, newly covered tiles and fields without a location key. A live implementation would have to preserve the committed values through an incomplete device expansion and charge the directory, new tiles, CPU changes and synchronization. The traffic and clocks above come from the immutable-packet implementation. [Mutation replay](neighbor_committed_fields.py) · [All 12 field comparisons](forward-neighbor-changes.csv)

| M4 holdout sums (ms) | Gather | Encode | Allocate and encode commands | Command and wait | Readback |
|---|---:|---:|---:|---:|---:|
| Negotiation, first commands | 0.898 | 1.698 | 0.367 | 73.475 | 0.091 |
| Negotiation, second commands | 0.753 | 1.358 | 0.176 | 39.231 | 0.073 |
| Second chance, first commands | 1.550 | 2.580 | 0.527 | 70.653 | 0.161 |
| Second chance, second commands | 1.182 | 1.677 | 0.226 | 39.071 | 0.130 |

Initial Metal pipeline setup added 385.137 ms on the first negotiation holdout. Under the original three HIP trials' uniform per-eligible-pop allocation, actual input plus useful output on these pairs would require **59.46 [58.28–60.09] GB/s** in negotiation and **36.28 [35.21–36.59] GB/s** in second chance. Using the cold second packets would raise those figures to 70.60 [69.20–71.35] and 44.00 [42.71–44.38] GB/s. At the ideal 63.015 GB/s ceiling, retention leaves only 0.579 [0.472–0.787] µs across all eight negotiation commands and 10.164 [9.959–10.889] µs across all ten second-chance commands for the remaining integration. The archive contains each original trial's phase clocks and assumptions, including the within-trial sums, and all 72 modeled per-command margins. These paired samples support measuring device ownership through a refill. They do not establish project speed or cover all forward windows.

| Complete M4 video correctness trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Adjacent handoffs with one scalar expansion | 81.444310 | 18.827900 | 100.272210 | 117.718 | 118.043150 |

This one trial supplies the median and both endpoints for each clock. All 5,610 committed expansions matched the independent CPU continuation in order, including every improving offer, changed label, priority and via-cache result. Every non-time scalar report field, the canonical session and 22,410 ordered window digests matched. Fresh same-export KiCad 10.0.8 reproduced 1,347/1,458 connections, 707 vias and zero new violations. [Full route, inputs, transfers, device output, executable and fresh import](m4-forward-neighbor.zip)

### Restoring a refill from committed Metal tiles

The device now keeps a clean copy of the first decoded patch. After the search stops, a Metal kernel applies only the returned, committed pop and offer rows to that copy. This excludes tentative writes from the last incomplete expansion. The host builds the same committed snapshot from its gathered input and returned rows. On the next gather, matching tile IDs select the retained site, layer and occupancy fields. The host compares every shared word and sends an offset and replacement value for each difference. Newly covered tiles use the existing lossless field codec. The packet includes the current header, pending keys, tile directories and maps. The ordinary packet is available as a size fallback. [Host packer](forward_changed_tiles.hpp) · [Committed journal replay and word updates](changed_tiles.metal) · [Metal integration](changed_tiles_study.py)

| Second upload on the same held-out refills | Negotiation, four refills | Second chance, five refills |
|---|---:|---:|
| Previous immutable packet reuse, bytes | 166,316 | 193,908 |
| Actual committed-tile upload, bytes | 91,052 | 73,020 |
| Header and directories | 25,096 | 30,444 |
| Tile mapping and offsets | 2,796 | 3,032 |
| References for new fields | 17,012 | 13,708 |
| New field definitions | 46,020 | 25,300 |
| Corrections to shared words | 16 words, 128 bytes | 67 words, 536 bytes |
| Reused / newly covered tile records, including halo | 448 / 235 | 550 / 188 |

All 12 second commands used the new format. The first commands sent 271,304 and 380,800 bytes on the holdouts. Across both commands, negotiation committed 1,350 pops and returned 173,156 useful bytes. Second chance committed 2,365 pops and returned 294,384 useful bytes. The three calibration pairs used another 92,368 negotiation and 141,980 second-chance input bytes. Each pair retained the first compressed packet plus a dense committed snapshot on device and a dense host mirror. Peak dense snapshot sizes on the respective holdouts were 902,852 and 900,212 bytes. The first commands copied 3,592,664 and 4,482,844 bytes between device buffers to establish the snapshots. Refill still builds the ordinary field packet before compacting it and gathers all current tiles. [All 24 dispatches, costs and sizes](forward-changed-tiles-runs.csv)

| M4 held-out commands, sums in ms | Gather | Encode including compaction | Allocate and encode commands | Command and wait | Readback |
|---|---:|---:|---:|---:|---:|
| Negotiation, first | 0.897 | 1.675 | 0.760 | 69.308 | 0.077 |
| Negotiation, refill | 0.787 | 1.636 | 0.136 | 40.329 | 0.086 |
| Second chance, first | 1.453 | 2.552 | 0.765 | 83.253 | 0.177 |
| Second chance, refill | 1.224 | 2.068 | 0.178 | 40.466 | 0.106 |

Compaction took 0.313 and 0.406 ms within the refill encode columns. Establishing the host mirrors took another 0.234 and 0.231 ms after the first readbacks. First-use pipeline setup contributed 100.963 ms in negotiation. A separate audit command checked **every byte** of each first committed snapshot and each restored second input against the host. Audit readback totaled 7,193,248 and 8,953,016 bytes on the holdouts and took 2.158 and 2.594 ms, respectively. The whole-process time includes these audits. The command-and-wait column covers forward decode, search and the applicable snapshot copy, journal replay or corrections.

Using the existing uniform per-eligible-pop StudyPC integration allocation, the route input plus useful output would require **52.13 [51.10–52.68] GB/s in negotiation** and **31.23 [30.32–31.50] GB/s in second chance** on the selected holdouts. At the 63.015 GB/s ideal serialized link ceiling, that leaves just **1.774 [1.667–1.981] µs across eight negotiation commands** and **12.083 [11.877–12.807] µs across ten second-chance commands** for all remaining integration. This conditional calculation excludes the extra verification command and its full-buffer readback. The M4 component clocks establish the cost on that machine. The samples are the earlier pairs with long scalar continuations, including three calibration pairs, and give no release-speed verdict.

| Complete M4 Pro video correctness trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Router (s) | Whole process (s) |
|---|---:|---:|---:|---:|---:|
| Committed Metal tiles and sparse word corrections | 81.248770 | 18.885200 | 100.133970 | 117.580 | 117.896492 |

The single trial supplies its median and both endpoints. Every gathered input matched the previous independent capture by SHA-256. The independent decoder reconstructed the second inputs from the first committed journals, tile maps, new fields and sparse corrections. All returned device records and ordered commits matched the 5,610 previously scalar-checked expansions. The complete canonical session, full non-time report and all 22,410 ordered fine windows matched. Fresh same-export KiCad 10.0.8 returned 1,347/1,458 connections, 707 vias and zero new violations. The archive contains the new uploads, device results, source and image pins, settings, full session, clocks and import. The unchanged dense inputs are linked through their download hashes to the adjacent-handoff archive. [Complete route and evidence](m4-forward-changed-tiles.zip) · [Independent reconstruction](changed_tiles_evidence.py)

### Building the refill packet directly on the host

The host can encode just the newly covered fields in the order they enter the refill packet. It keeps the first packet's dictionary through the scalar expansion, writes a map entry for each shared tile, and checks that tile against its committed mirror for sparse corrections. A missing dictionary or incompatible generation or layout selects the ordinary encoder. If the direct packet would reach literal size, the host also tries the ordinary encoder. It does not construct both compressed formats to select the smaller one. The dense router gather and device decoder follow the preceding experiment. [Both changed source files, complete image and screen driver](m4-forward-direct-refill.zip)

The host screen reproduced the 24 published packets from the 12 captured pairs. A newly built M4 route then emitted the same bytes independently, including all 12 directly constructed refills. None required a packing fallback. All 5,610 committed device rows matched the checked CPU continuations. All 24 committed or restored buffers passed the separate full-word Metal audit. The held-out refills show where the host still reads unchanged state.

| Host work on held-out refills | Negotiation (4) | Second chance (5) |
|---|---:|---:|
| Fields encoded / total fields | 4,253 / 13,967 | 3,427 / 17,343 |
| Dense field bytes read for dictionary encoding | 1,088,768 | 877,312 |
| Field bytes compared across current and committed inputs | 4,973,568 | 7,124,992 |
| Differing 32-bit words | 16 | 67 |
| Actual uploaded bytes | 91,052 | 73,020 |
| Previously measured host encoding, ms | 1.636 | 2.068 |
| Direct host encoding, ms | 0.871 | 0.905 |
| Dense router gather, ms | 0.805 | 1.233 |
| Allocate buffers and encode commands, ms | 0.155 | 0.189 |
| Search command and wait, ms | 34.911 | 38.772 |
| Read useful output, ms | 0.056 | 0.138 |
| Separate device audit and wait, ms | 1.134 | 1.335 |

The host byte counts describe field operands visited by the loops. They exclude directory lookups, hash-table probes and any cache effects. All clocks are M4 diagnostics summed over the listed refills. Identical input and useful-output sizes give the same conditional StudyPC transfer margins as the preceding experiment. The next opportunity is to record which labels and site memo the scalar expansion touched, gather newly covered tiles directly, and check that this recovers all common words, including padding aliases and generation-filtered labels. [Every handoff and component clock](forward-direct-refill-runs.csv) · [Independent evidence check](direct_refill_evidence.py)

| Apple M4 Pro video correctness trial, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Trial 1 | 81.95658 | 19.05460 | 101.01118 | 119.189197 |
| Median and full range (one trial) | 81.95658 [81.95658–81.95658] | 19.05460 [19.05460–19.05460] | 101.01118 [101.01118–101.01118] | 119.189197 [119.189197–119.189197] |

All 22,410 ordered window digests and modes, the canonical scalar session and every non-time logical report field matched, including 715,034,267 expansions. A fresh same-export KiCad 10.0.8 import matched the scalar result of 1,347/1,458 connections, 707 vias and zero new DRC violations. Whole-route speed and the two phase targets still require an integrated release trial on StudyPC.

### Gathering new tiles and recording the scalar writes

In the 12 adjacent handoff pairs, the router now records the scalar pop and its successful pushes. At refill it copies shared site, label and occupancy records from its committed mirror and gathers only newly covered tiles from the router. For shared tiles it reads back the popped label's flag word, the two via memo words, and four label words for each accepted destination. A value that differs from the mirror becomes an offset/value correction. Ordering these corrections by tile, site or layer, then word offset preserves the existing wire format. The scalar heap still owns the radix last key and all priority decisions, including rekeys. A rekey, multiple scalar expansions, missing mirror, or a writable tile with clamped padding selects the dense gather. All 12 selected refills used the journal. This screen does not exercise those fallback transitions.

| Held-out refills in the complete M4 route | Negotiation (4) | Second chance (5) |
|---|---:|---:|
| Shared 32-bit words checked in previous gather/encoder | 621,696 | 890,624 |
| Candidate words checked from scalar writes | 21 | 76 |
| Words that differed | 16 | 67 |
| Bytes copied from the host mirror | 2,487,672 | 3,563,392 |
| Bytes in the complete host input | 3,600,584 | 4,470,172 |
| Bytes uploaded / useful bytes returned | 91,052 / 81,016 | 73,020 / 157,032 |
| Gather including mirror copies and corrections, ms | 0.512 | 0.662 |
| Encode, ms | 0.581 | 0.538 |
| Allocate buffers and encode commands, ms | 0.115 | 0.162 |
| Command and wait, ms | 38.619 | 38.289 |
| Useful readback, ms | 0.070 | 0.123 |
| Separate audit and wait, ms | 1.023 | 1.258 |

The word counts count each current/committed pair once. Copy bytes are payload length, excluding destination traffic and buffer growth. Each clock sums the actual M4 intervals for the listed refills. Copying common records still materializes the complete dense host input. A compact gather could refer to the resident tiles by index and emit only new field blocks and corrections, with the dense reconstruction reserved for the independent audit. The uploads were identical to the previous route, so the conditional StudyPC budget for transfers and synchronization still applies. [Every handoff and component clock](forward-write-journal-runs.csv)

| Complete M4 Pro video correctness trial, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Trial 1 | 82.85475 | 19.17600 | 102.03075 | 120.060335 |
| Median and full range | 82.85475 [82.85475–82.85475] | 19.17600 [19.17600–19.17600] | 102.03075 [102.03075–102.03075] | 120.060335 [120.060335–120.060335] |

The independent scalar continuations give the pop, number of accepted destinations and exact count of candidate words on each overlap. All 24 gathered inputs matched the original dense captures by SHA-256. The wires and 5,610 device expansion rows matched byte for byte, including every ordered commit and probe count in the route log. All 22,410 window digests and modes, the canonical scalar session and full non-time logical report matched. Fresh same-export KiCad 10.0.8 returned 1,347/1,458 connections, 707 vias and zero new violations. This is one M4 correctness trial. The whole-video and phase targets still need StudyPC release measurements. [Independent checks](write_journal_evidence.py) · [Build, route, commands, clocks and KiCad evidence](m4-forward-write-journal.zip)

### Reading committed tiles by reference on a forward refill

The host now gathers a compact array and records where each borrowed tile block lies in the committed snapshot. Each 16-byte entry gives the logical start, compact insertion point, committed start and length in words. The field encoder resolves a range once for each newly covered vector. The scalar journal reads the affected words directly from the snapshot. Both new fields and corrections keep their original logical offsets on the wire. The first handoff still establishes the complete snapshot. Missing dictionaries and oversized compressed packets can expand the compact input for ordinary encoding. The twelve live refills used the compact path. Two C++ fallback cases use one synthetic board and compare the resulting wires with ordinary encoding. [Source, compact captures and executable](m4-forward-span-refill.zip)

| Held-out refill totals | Negotiation (4) | Second chance (5) |
|---|---:|---:|
| Full device input reconstructed, bytes | 3,600,584 | 4,470,172 |
| Words gathered into compact host arrays, bytes | 1,112,912 | 906,780 |
| Committed data referenced, bytes | 2,487,672 | 3,563,392 |
| Committed data copied into refill arrays, bytes | 0 | 0 |
| Span directory entries / used bytes | 1,352 / 21,632 | 1,854 / 29,664 |
| Compact array / directory allocated capacity, bytes | 1,638,400 / 26,624 | 1,212,416 / 36,864 |
| Scalar correction pairs, bytes | 128 | 536 |
| Actual upload / useful return, bytes | 91,052 / 81,016 | 73,020 / 157,032 |

Allocations in the table are summed vector capacities across refills. The retained snapshot, dictionaries, packet buffers and the separate verification readback add to those allocations. The independent verifier derived every span from the two tile layouts, replayed the first device commits, inserted the compact words and applied the correction pairs. Every resulting word matched the earlier dense router gather. The full readback from each second Metal decode independently matched that same capture by SHA-256. [Verifier](span_refill_evidence.py) · [All 24 handoffs](forward-span-refill-runs.csv)

| M4 held-out refill clocks, summed (ms) | Negotiation | Second chance |
|---|---:|---:|
| Gather | 0.430 | 0.514 |
| Encode | 0.681 | 0.622 |
| Gather and encode together, previous / new | 1.093 / 1.111 | 1.200 / 1.135 |
| Allocate and encode commands | 0.124 | 0.175 |
| Command and wait | 36.816 | 38.017 |
| Useful readback | 0.064 | 0.126 |
| Separate audit and wait | 0.840 | 1.054 |

Eliminating the copies reduced host storage. Gather took less time and encoding took more in this single M4 trial. The wire sizes and resulting conditional StudyPC integration allowances are the same as for the committed-tile experiment. The remaining hardware question is how much an actual Radeon refill costs with the first dictionary and committed tiles resident, including each new upload, setup, dispatch, useful return and synchronization.

| Complete M4 Pro video correctness trial, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Trial 1 | 83.00574 | 19.06880 | 102.07454 | 120.142356 |
| Median and full range | 83.00574 [83.00574–83.00574] | 19.06880 [19.06880–19.06880] | 102.07454 [102.07454–102.07454] | 120.142356 [120.142356–120.142356] |

The 24 wire packets and all 5,610 device expansions matched the previous scalar-checked route. The ordered commits, 22,410 window digests and modes, canonical scalar session and full non-time logical report matched. A fresh same-export KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. All 12 sampled refills avoided a rekey and padded writable tiles. Whole-route project speed still requires an integrated release comparison on StudyPC.

### Measuring the compact forward refill on StudyPC

The RX 9070 XT (gfx1201) consumed the compact forward packets inside a complete single-thread video route on StudyPC. The first upload and its dictionary stayed in device memory. After decoding the first input, HIP made a device-local copy, searched the writable input and replayed the committed rows into the clean copy. The second command decoded new fields, read shared tiles from the clean copy, applied the scalar corrections and searched. The host waited for the result count and stop reason, then copied the corresponding fixed-stride offer and probe rows. A separate audit read the committed first state or freshly decoded second state. The matched device prefix counts and probe outputs give the useful byte count independently of the transport stride.

| Held-out refills in video | Negotiation (4) | Second chance (5) |
|---|---:|---:|
| Bytes uploaded | 91,052 | 73,020 |
| Bytes returned including header / useful bytes | 214,912 / 81,016 | 416,200 / 157,032 |
| Gather / host encode (ms) | 1.090 / 1.569 | 1.297 / 1.840 |
| Host buffer setup / device buffer setup (ms) | 0.431 / 0.067 | 0.450 / 0.002 |
| Host upload (ms) | 1.078 | 1.371 |
| Host launch through synchronized result header (ms) | 78.314 | 67.694 |
| Host return of offer and probe rows (ms) | 1.330 | 1.715 |
| Separate device audit and readback (ms) | 1.782 | 2.203 |
| Conditional integration allowance, median [full range] (µs) | 4.809 [4.759–4.906] | 12.398 [12.292–12.773] |

The allowance uniformly allocates the three earlier StudyPC HIP trials' remaining integration time by eligible pop, assuming 3× fine-search speed and a separate 2× backward block-grid improvement in second chance. The measured uploads alone exceed that entire allowance on both sets of refills. The synchronized launch interval includes decoding, search and the header read. Eight of the 24 HIP event breakdowns had a negative duration or exceeded the enclosing host interval. The CSV flags those rows and preserves their values. The table uses host clocks. [Every transfer, clock, event flag and original per-handoff allowance](studypc-span-refill-runs.csv)

Including the first commands, the eight negotiation handoffs uploaded 362,356 bytes and returned 459,064. The ten second-chance handoffs uploaded 453,820 bytes and returned 804,180. At the ideal serialized PCIe ceiling of 63.015 GB/s, those byte counts alone require 13.04 µs in negotiation against an allowance of 10.27 [10.17–10.48] µs. In second chance they require 19.96 µs against 23.96 [23.75–24.68] µs. Packing the returned rows could remove their padding. The measured host costs also point to keeping the frontier on the device through longer stretches of ordered work. These conditional comparisons apply to the selected handoffs.

| Complete StudyPC diagnostic trial, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Video, HIP, one router thread, large pages | 93.44257 | 24.78830 | 118.23087 | 142.964547 |
| Median and full range | 93.44257 [93.44257–93.44257] | 24.78830 [24.78830–24.78830] | 118.23087 [118.23087–118.23087] | 142.964547 [142.964547–142.964547] |

The launcher waited for the unrelated 32-thread route, its Python harness and its PowerShell launch chain to exit. The empty host preflight was recorded at 18:54:45 UTC. The route's process journal closed at 18:57:31 UTC. A later observed 32-thread harness began after 19:02 UTC. There is no continuous process census during this trial.

All 24 uploads, all 12 compact refills and the 5,610 returned expansion rows matched the M4 captures byte for byte. All 24 full Radeon audit buffers matched independently replayed commitments or dense reference inputs. The 22,410 ordered window digests and modes, canonical scalar session and full non-time logical report matched. Fresh same-export KiCad 10.0.8 returned 1,347/1,458 connections, 707 vias and zero new violations. This trial includes instrumentation, file captures and audit readbacks. The whole-video speed target still requires a release A/B across the benchmark boards. [StudyPC build, images, trial, original sessions and import](studypc-span-refill.zip) · [Verifier](radeon_span_evidence.py)

### Packing the forward return on StudyPC

Packing the committed rows on the RX 9070 XT cut the held-out refill downloads by 82% in each phase. Including the first handoff, the ideal serial transfer time for the measured bytes fits inside all three conditional budgets in both phases. The measured host upload alone still exceeds those budgets. Keeping more consecutive search work on the device would avoid paying setup and synchronization at each of these short boundaries.

One HIP workgroup packs five words per pop and three per accepted offer. Separate 12-bit masks encode the ordered heuristic probes and the subset offered, using the eight planar directions and four layer indices of video. The packer checks the parent and generation before eliding them. The host reads a three-word header, copies the packed body and reconstructs the original ordered rows before consuming them. The existing input packets, radix ordering, cache updates, scalar fallback and second-chance backward search follow the earlier build.

| Held-out video totals | Negotiation, refill | Second chance, refill | Negotiation, both handoffs | Second chance, both handoffs |
|---|---:|---:|---:|---:|
| Commands / committed pops | 4 / 632 | 5 / 1,224 | 8 / 1,350 | 10 / 2,365 |
| Ordered probes / accepted offers | 2,170 / 2,170 | 4,208 / 4,208 | 4,639 / 4,639 | 7,808 / 7,808 |
| Uploaded bytes | 91,052 | 73,020 | 362,356 | 453,820 |
| Previous fixed-stride return, bytes | 214,912 | 416,200 | 459,064 | 804,180 |
| Original rows without padding, bytes | 81,016 | 157,032 | 173,156 | 294,384 |
| Packed return including headers, bytes | 38,728 | 75,036 | 82,764 | 141,116 |
| Return copies, previous / packed | 12 / 8 | 15 / 10 | 24 / 16 | 30 / 20 |
| Ideal serial upload + packed return at 63.015 GB/s, µs | 2.060 | 2.350 | 7.064 | 9.441 |
| Conditional integration allowance, median [range], µs | 4.809 [4.759–4.906] | 12.398 [12.292–12.773] | 10.272 [10.165–10.479] | 23.956 [23.751–24.681] |

The ideal transfer time divides the explicit upload and download bytes by the nominal link ceiling. The allowances distribute the remaining integration time uniformly by eligible pop in three prior StudyPC trials, conditional on 3× forward search and a separate 2× improvement to the second-chance block-grid backward stage. The ideal calculation excludes setup, execution, synchronization and verification traffic.

| StudyPC host clocks, summed (ms) | Negotiation, refill | Second chance, refill | Negotiation, both handoffs | Second chance, both handoffs |
|---|---:|---:|---:|---:|
| Gather | 1.183 | 1.345 | 3.220 | 5.224 |
| Encode input | 1.484 | 1.541 | 4.883 | 6.123 |
| Host setup | 0.477 | 0.527 | 22.524 | 1.019 |
| Device buffer setup | 0.084 | 0.002 | 0.279 | 0.104 |
| Upload | 1.002 | 23.151 | 10.844 | 34.660 |
| Launch through synchronized header | 66.054 | 72.433 | 162.370 | 149.172 |
| Return packed body | 0.742 | 0.998 | 3.621 | 43.283 |
| Unpack on host | 0.018 | 0.031 | 0.032 | 0.060 |
| Update host mirror | 0.001 | 0.001 | 0.630 | 0.824 |
| Separate device audit | 3.057 | 3.067 | 13.229 | 5.618 |

The launch clock includes decode, search, replay where needed, packing and the synchronous header read. Host setup includes audit buffer allocation. Additional verification readbacks totaled 23,418,960 bytes over all 24 handoffs. Nine HIP event breakdowns contain a negative interval or exceed the enclosing host interval. The table uses synchronized host clocks. [All 24 packet sizes, copies, host intervals, raw events and conditional budgets](studypc-span-return-runs.csv)

| Complete StudyPC diagnostic, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Video, HIP, trial 1 | 93.39952 | 24.93400 | 118.33352 | 140.542776 |
| Median [full range] | 93.39952 [93.39952–93.39952] | 24.93400 [24.93400–24.93400] | 118.33352 [118.33352–118.33352] | 140.542776 [140.542776–140.542776] |

The host preflight cleared at 19:21:23 UTC. Fourteen active-route samples showed the owned router (PID 103064) and its parent chain. The largest gap in the process census was 14.57 s. An unrelated PowerShell harness started at 19:23:32.743 UTC and its Python child at 19:23:33.782 UTC, during the final 34 s of the route. Its router started at 19:24:16.400 UTC, after the owned process journal closed at 19:24:06.450 UTC. The host clocks include the parent-harness overlap. This single instrumented trial supports byte counts and correctness. Isolated release speed on the 29 boards remains open.

Independent reconstruction from the full device rows and probe lists reproduced every byte of all 24 return packets. All 5,610 committed expansions, 22,410 ordered windows, canonical scalar copper and full non-time report matched. All 17,875 probes in these samples produced offers. A separate host codec test exercised all 2,048 offer subsets for eleven probes and rejected a via to the source layer, truncated payloads, and incorrect elided fields. Fresh same-export KiCad 10.0.8 reproduced 1,347/1,458 connections, 707 vias and zero new violations. [Independent packet reconstruction](packed_return_evidence.py) · [StudyPC source, images, sessions, raw packets, process census and KiCad import](studypc-span-return.zip)

### Reusing queue keys across forward handoffs

The M4 Pro reconstructed the next ordered queue from the previous input packet and the offers its first search had already generated. Eleven of twelve refills used references. Window 8,321 needed 257 literal keys, including the first excluded key, so the encoder kept the ordinary packet. The four negotiation holdouts saved 2,656 input bytes in total. The five second-chance holdouts saved 6,784.

| Held-out video refills | Negotiation (4) | Second chance (5) |
|---|---:|---:|
| Packed / ordinary refills | 3 / 1 | 5 / 0 |
| References to first input / committed offers | 299 / 228 | 404 / 769 |
| Literal keys in packed refills | 244 | 112 |
| Input bytes, ordinary / new | 91,052 / 88,396 | 73,020 / 66,236 |
| Input bytes including the first handoff, ordinary / new | 362,356 / 359,700 | 453,820 / 447,036 |
| Committed expansions on refill | 632 | 1,224 |

The CPU still owns the radix heap and extracts the exact next prefix after the intervening scalar expansion. The transfer includes its excluded key and every key in order. Each 16-bit token names a previous input slot, a committed offer or a 64-bit literal. Repeated values may use the same source while preserving multiplicity. A window or generation mismatch and a packet that would grow use the ordinary encoder. The device rebuilds the ordinary packet before the existing field decoder runs. This leaves the radix last key, stale retirements, probe order, cache writes and scalar fallback under the existing router logic.

| M4 correctness run, summed refill clocks (ms) | Negotiation | Second chance |
|---|---:|---:|
| Host field gather | 0.469 | 0.485 |
| Total host encoding, including queue references | 0.846 | 0.794 |
| Queue index and token encoding alone | 0.132 | 0.197 |
| Buffer allocation and command encoding | 0.264 | 0.232 |
| Command submission through completion | 35.860 | 38.886 |
| Result readback | 0.070 | 0.071 |
| Separate verification and wait | 1.058 | 1.238 |

Each pair retained the first command's 348,168-byte result buffer through the refill. A packed refill used two device-local copies and one extra compute dispatch in the same command buffer. Its separate audit read the entire reconstructed packet and checked it byte for byte before release. The additional audit reads totaled 42,156 and 73,020 bytes on the two held-out groups. Including the first handoff, this design removed 0.73% and 1.49% of the original input bytes and eliminated zero host waits. The larger remaining opportunity is to keep the search running through a boundary that currently returns to the CPU. Project speed still requires a StudyPC release comparison. [All 24 handoffs and clocks](forward-queue-refill-runs.csv)

| Complete M4 Pro correctness trial, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Video, Metal, trial 1 | 81.90586 | 19.04190 | 100.94776 | 118.957981 |
| Median [full range] | 81.90586 [81.90586–81.90586] | 19.04190 [19.04190–19.04190] | 100.94776 [100.94776–100.94776] | 118.957981 [118.957981–118.957981] |

The independent reader reconstructed all eleven packed packets, checked the size decision for all twelve refills and matched the device expansions and dense state against the scalar-checked captures. All 5,610 committed expansions, 22,410 ordered window digests and modes, the canonical scalar session and full non-time logical report matched. A fresh same-export KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. StudyPC was occupied by another benchmark during this experiment. [Independent verifier](frontier_keys_evidence.py) · [Source, images, process samples, packets, route and fresh import](m4-forward-queue-refill.zip)

### Following external parents during a forward via-spacing check

Three second-chance slices in the 1,024-pop study yielded when a via-spacing check followed a parent outside the loaded tiles. Giving Metal read-only access to those parent links extended all three slices, from 764 to 1,062 scalar-identical expansions in total. A second full video route supplied the links reachable from the entry queue using 1,956 extra bytes across the three commands. Both implementations reached the same new boundaries.

| Second-chance window | Previous → new committed pops | All boundary links, bytes | Entry-queue links, bytes | External reads / distinct nodes | Next stopping condition |
|---|---:|---:|---:|---:|---|
| 19,950, late entry | 325 → 330 | 21,164 | 1,412 | 8 / 8 | Planar neighbour at (1,276, 111) |
| 20,100, early entry | 259 → 373 | 2,124 | 252 | 15 / 9 | First excluded queue key |
| 20,370, early entry | 180 → 359 | 4,340 | 292 | 3 / 3 | Planar neighbour at (889, 768) |

The first build followed outgoing links from every current-generation label in the writable tiles, to the existing via-spacing depth. Each sorted eight-byte record carries the external node ID, its parent and whether its incoming move was a via. Metal reads resident parents from its mutable labels. It consults the external table only when a walk leaves those tiles and yields to scalar if a required record is absent. The original 256-key entry bound, queue order, tile selection and pop cap stayed in force.

The entry-queue build followed the bounded parent chains of the distinct nodes named by the initial queue and recorded only their external links. It supplied 243 records, down from 3,452. The independent reader reconstructed the smaller packet from the first build's inputs, replayed scalar label changes and binary32 via eligibility, and reproduced every external read in order. Six committed pops needed external links. The smaller policy was selected after inspecting those three holdouts and confirmed on the same cases. Its coverage on other entries remains open. Negotiation had no parent-walk exit among the fourteen long prefixes. [Independent replay](parent_frontier_evidence.py)

| M4 Pro component totals across three commands | All boundary links | Entry-queue links |
|---|---:|---:|
| Original input plus parent records, bytes | 2,714,892 + 27,628 | 2,714,892 + 1,956 |
| Parent gather, ms | 0.588 | 0.115 |
| Pipeline, shared-buffer setup and command encoding, ms | 380.057 | 74.657 |
| Submit through completion, ms | 63.334 | 59.221 |
| Read results and audit walks, ms | 0.144 | 0.138 |

Setup includes first-use Metal pipeline creation and clearing a 49,152-byte audit buffer per command. Both builds produced 116,608 useful result bytes, including the ordered probe lists. The M4 clocks describe these instrumented correctness runs. Whole-route release speed still requires an isolated StudyPC measurement. [All boundary-link commands](parent-frontier-runs.csv) · [All entry-queue commands](parent-entry-runs.csv)

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| All boundary links, trial 1 | 81.83150 | 19.27280 | 101.10430 | 119.065658 |
| All boundary links, median [full range] | 81.83150 [81.83150–81.83150] | 19.27280 [19.27280–19.27280] | 101.10430 [101.10430–101.10430] | 119.065658 [119.065658–119.065658] |
| Entry-queue links, trial 1 | 82.30552 | 19.03700 | 101.34252 | 119.277721 |
| Entry-queue links, median [full range] | 82.30552 [82.30552–82.30552] | 19.03700 [19.03700–19.03700] | 101.34252 [101.34252–101.34252] | 119.277721 [119.277721–119.277721] |

The two one-thread routes ran serially. Each matched the canonical scalar session, the full non-time report and all 22,410 ordered window digests and modes. Both fresh same-export KiCad 10.0.8 imports returned 1,347/1,458 connections, 707 vias and zero new violations. The two planar exits give specific missing neighbours for a subsequent device-side continuation. A release comparison would also need a general entry policy and measured coverage beyond these three windows. [All-boundary build and route](m4-parent-frontier.zip) · [Entry-queue build and route](m4-parent-entry.zip)

### Relaxing planar neighbours outside the writable tiles

Five earlier forward handoffs stopped when a planar relaxation needed a neighbour outside the writable tiles. Supplying the one-cell border extended the negotiation holdout by 131 exact pops and the three second-chance holdouts by 92 in total. All five commands, including calibration, next stopped when the minimum queue key itself lay outside the writable tiles.

| Video window / entry | Phase and use | Previous pops | Full border pops | Radius-16 pops | Border bytes, full → radius 16 | Distinct border cells read | Reads / offers |
|---|---|---:|---:|---:|---:|---:|---:|
| 17,545 / early | Negotiation holdout | 305 | 436 | 436 | 110,456 → 110,456 | 35 | 99 / 35 |
| 19,950 / early | Second chance holdout | 375 | 456 | 456 | 86,120 → 76,448 | 6 | 16 / 10 |
| 19,950 / late | Second chance holdout | 330 | 340 | 340 | 156,632 → 156,632 | 6 | 6 / 2 |
| 20,355 / early | Second chance calibration | 231 | 232 | 232 | 96,068 → 89,048 | 3 | 3 / 3 |
| 20,370 / early | Second chance holdout | 359 | 360 | 360 | 106,088 → 106,088 | 2 | 2 / 2 |

Each border cell has a layer mask and a directory offset. Each eligible layer carries nine words for the mutable label, parent, generation, flags, static geometry, congestion, history, forbidden state and heuristic. Metal can relax an exterior label or follow its updated parent. Expanding that label would also need its site and spatial inputs. The device yields before expanding an exterior minimum, and the scalar router continues from the committed prefix.

The second build selected border cells by Chebyshev distance to any of the 256 supplied entry keys. The farthest of the three cells read in calibration was 12 cells away. Of the prespecified radii 1, 4, 8 and 16, only 16 covered all three. That radius was fixed before evaluating the four holdouts. The reader reconstructed every selected directory entry and label word from the full packet. It replayed committed offer order, priorities, pathmax and direction masks against the independent scalar continuation. All four holdouts retained their full-border prefixes. The selector saved 9,672 of 459,296 border bytes across the holdouts (2.11%), all on one second-chance command. The five cases were selected for previously observed planar exits. Their frequency in a whole route remains unmeasured. [Replay](planar_fringe_evidence.py)

| M4 Pro holdouts, summed per group | Dense + parent bytes | Border bytes | Useful result bytes | Border gather, ms | Setup, ms | Submit through completion, ms | Read, ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| Negotiation, full | 899,156 + 4 | 110,456 | 60,832 | 0.081 | 855.617 | 37.606 | 0.049 |
| Negotiation, radius 16 | 899,156 + 4 | 110,456 | 60,832 | 0.091 | 76.215 | 37.757 | 0.042 |
| Second chance, full | 2,714,892 + 1,708 | 348,840 | 121,800 | 0.296 | 0.490 | 50.510 | 0.137 |
| Second chance, radius 16 | 2,714,892 + 1,708 | 339,168 | 121,800 | 0.399 | 0.481 | 52.234 | 0.126 |

The negotiation command includes first-use pipeline setup in each process. Input sizes count logical payloads in Metal shared memory. Useful results count committed rows and probes. Both builds also read the parent-walk and direction audit buffers. The CSVs give each command's costs, including calibration. [Full border](planar-fringe-runs.csv) · [Radius 16](planar-fringe-entry-runs.csv)

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Full border, trial 1 | 82.67888 | 18.87740 | 101.55628 | 119.311010 |
| Full border, median [full range] | 82.67888 [82.67888–82.67888] | 18.87740 [18.87740–18.87740] | 101.55628 [101.55628–101.55628] | 119.311010 [119.311010–119.311010] |
| Radius 16, trial 1 | 81.79042 | 18.84440 | 100.63482 | 118.360245 |
| Radius 16, median [full range] | 81.79042 [81.79042–81.79042] | 18.84440 [18.84440–18.84440] | 100.63482 [100.63482–100.63482] | 118.360245 [118.360245–118.360245] |

Both serial one-thread M4 routes matched the canonical scalar session, complete non-time logical report and all 22,410 ordered window digests and modes. Each fresh same-export KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. These diagnostic builds still select five named handoffs. An isolated StudyPC release comparison needs a general selection policy and a way to continue or refill at an exterior minimum. [Full-border route and inputs](m4-planar-fringe.zip) · [Radius-16 route and inputs](m4-planar-fringe-entry.zip)

### Resuming the forward queue at its first exterior minimum

One new full M4 Pro video route resumed all five suspended forward searches on Metal. The second command supplied the 8×8 tile containing the first exterior minimum and a one-cell planar border. It added 205 scalar-identical expansions on the three second-chance holdouts and three on the negotiation holdout. The calibration window added 124.

| Video window / entry | Phase and use | Committed before → after refill | Additional pops / spatial ceiling | Pending keys retained | Next stopping condition |
|---|---|---:|---:|---:|---|
| 17,545 / early | Negotiation holdout | 436 → 439 | 3 / 17 | 1,476 | Via occupancy outside retained data |
| 19,950 / early | Second chance holdout | 456 → 646 | 190 / 190 | 842 | Next exterior minimum |
| 19,950 / late | Second chance holdout | 340 → 344 | 4 / 4 | 444 | Next exterior minimum |
| 20,355 / early | Second chance calibration | 232 → 356 | 124 / 124 | 682 | Next exterior minimum |
| 20,370 / early | Second chance holdout | 360 → 371 | 11 / 11 | 1,123 | Next exterior minimum |

The first command inspected the minimum before removing it. On an exterior minimum it exposed the key, heap size and cache-valid flag. Only that clean suspension could resume. The host gathered the tile from the original search state before applying either command's offers. The second dispatch used the same heap, mutable labels, site cache, occupancy halo, parent links and result buffers. Where the new tile overlapped an earlier exterior offer, the device read the updated label. The host applied each completed row in order through its original radix heap, retaining its last-key and fallback behavior. A partial expansion never crossed a resume boundary.

The independent reader checked the pending heap against every original and generated key, including duplicates. It checked the cache flag, tile origin, overlapping input fields, committed rows against the independent scalar continuation, and every accepted minimum through the second command. The spatial ceiling counts the following scalar pops until the next excluded key or the next expansion outside the original tiles and the single new tile. Four second-chance entries reached that ceiling. Negotiation exhausted its via occupancy coverage first. [Verifier](tile_resume_evidence.py) · [Per-command records](tile-resume-runs.csv)

| Incremental M4 costs, holdouts only | Negotiation, 1 command | Second chance, 3 commands |
|---|---:|---:|
| New input, bytes | 16,808 | 50,424 |
| Of those, site or label bytes already supplied | 3,120 | 13,968 |
| Additional committed rows and probes, bytes | 768 | 26,748 |
| Diagnostic checkpoint read, bytes including 24-byte header | 11,832 | 19,344 |
| Checkpoint inspection and copy, ms | 0.011 | 0.050 |
| Host tile gather, ms | 0.024 | 0.092 |
| Shared-buffer allocation, copy and encoding, ms | 0.043 | 0.110 |
| Submit through completion, ms | 0.595 | 7.510 |

Each 16,808-byte refill held two origin words, six site words and nine label words per layer at each of 100 cells. The CPU copied the pending keys for independent verification. Only the checkpoint header was needed to select and resume the tile. The base packets and the original synchronization still apply. The table counts the extra Metal shared-memory input and command cost. On these holdouts, one second-chance refill accounted for 190 of 205 additional pops. A general policy would need to distinguish that case from the short continuations before paying for another command.

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Retained queue and one tile refill, trial 1 | 78.12390 | 18.37440 | 96.49830 | 114.018988 |
| Median [full range] | 78.12390 [78.12390–78.12390] | 18.37440 [18.37440–18.37440] | 96.49830 [96.49830–96.49830] | 114.018988 [114.018988–114.018988] |

The one-thread route on the Apple M4 Pro matched the canonical scalar copper, full non-time logical report, 715,034,267 expansions and all 22,410 ordered window digests and modes. Its fresh same-export KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. This is a correctness screen of five selected handoffs. Whole-route release performance and the separate second-chance backward cost remain open on StudyPC. [Source, image, settings, process samples, device checkpoints, route and import](m4-tile-resume.zip)

### Sending only missing fields for a forward tile refill

The M4 rebuilt all five 16,808-byte tile refills on Metal from resident data and a smaller host packet. Negotiation input fell to 8,356 bytes (50.3% less). The three second-chance holdouts together fell to 19,828 bytes (60.7% less). All five resumed searches stopped at the same point as the dense build.

| Video window / entry | Use | Additional exact pops | Host input, bytes | Bytes reused on device | Bytes saved by constant fields | Committed words changed from host snapshot |
|---|---|---:|---:|---:|---:|---:|
| 17,545 / early | Negotiation holdout | 3 | 8,356 | 3,120 | 5,452 | 41 |
| 19,950 / early | Second chance holdout | 190 | 5,700 | 5,304 | 5,924 | 76 |
| 19,950 / late | Second chance holdout | 4 | 8,388 | 3,072 | 5,468 | 10 |
| 20,355 / early | Second chance calibration | 124 | 8,072 | 5,616 | 3,240 | 30 |
| 20,370 / early | Second chance holdout | 11 | 5,740 | 5,592 | 5,596 | 56 |

The host used the original tile and border directories to identify missing records before gathering their fields. It sent each constant field once and the varying fields in cell order. The five group descriptors cost 120 bytes per command. Metal decoded the packet and pulled the omitted fields from the retained sites and labels, including any changes the first dispatch had committed. Unpacking and search shared a command buffer and completion wait. Each run also wrote a 16,808-byte device audit copy per refill.

The verifier reconstructed the host packet from the earlier dense capture, applied the independent scalar prefix to the resident sites and labels, and compared all 4,202 words per device readback. All initial and resumed rows, pending heap keys, direction masks, parent reads and stopping conditions matched the dense route. [Independent packet and state checks](tile_refill_fields.py) · [All command rows and costs](tile-refill-fields-runs.csv)

| Incremental M4 cost, holdouts only | Negotiation, one command | Second chance, three commands |
|---|---:|---:|
| Packed input / useful result bytes | 8,356 / 768 | 19,828 / 26,748 |
| Host gather and pack, ms | 0.043 | 0.099 |
| Buffer setup and command encoding, ms | 0.038 | 0.123 |
| Submit through decode and search completion, ms | 0.625 | 7.539 |
| Final result and audit read, ms | 0.032 | 0.160 |

Three of the four holdouts still exceed their conditional transfer allowance on StudyPC. For each of the three earlier HIP clocks, the margin below is the additional pops times that phase's uniform integration allowance in ns/pop, less the packed input and useful result bytes divided by the 63.015 GB/s ideal link rate. Input and output are successive transfers for the same refill. This calculation assumes 3× eligible forward search and a separate 2× block-grid backward improvement. It allows free host setup, decoding, synchronization and verification. The M4 clocks do not enter it. [StudyPC link and original trial clocks](studypc-current-label-link.json)

| Window / entry | Round 1 margin, ns | Round 2, ns | Round 3, ns | Median [full range], ns |
|---|---:|---:|---:|---:|
| 17,545 / early | −121.5 | −122.0 | −122.2 | −122.0 [−122.2–−121.5] |
| 19,950 / early | 1,506.6 | 1,448.4 | 1,431.9 | 1,448.4 [1,431.9–1,506.6] |
| 19,950 / late | −99.2 | −100.4 | −100.7 | −100.4 [−100.7–−99.2] |
| 20,355 / early, calibration | 947.5 | 909.5 | 898.7 | 909.5 [898.7–947.5] |
| 20,370 / early | −7.2 | −10.6 | −11.5 | −10.6 [−11.5–−7.2] |

The pending heap at the fault gives one causal check on selecting a refill. In window order, 38, 323, 8, 442 and 727 queued keys preceded both the first key outside the proposed footprint and the excluded-key floor. Of those, 1, 10, 1, 3 and 2 were on the new tile. The calculation counts duplicates and stale keys as they stood before the refill. The holdout with the largest covered queue prefix, 727 keys, bought only 11 pops. The 323-key prefix bought 190. Sorting candidates by the length of that prefix would rank these two in the wrong order. A dispatch policy still needs independent windows to judge its coverage.

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Packed refill, trial 1 | 79.22360 | 18.61200 | 97.83560 | 115.483172 |
| Median [full range] | 79.22360 [79.22360–79.22360] | 18.61200 [18.61200–18.61200] | 97.83560 [97.83560–97.83560] | 115.483172 [115.483172–115.483172] |

The one-thread M4 Pro route matched the canonical scalar session, full non-time report, 715,034,267 expansions and all 22,410 ordered window digests and modes. Its fresh same-export KiCad 10.0.8 import found 1,347/1,458 connections, 707 vias and zero new violations. [Build, packets, device readbacks, complete route and fresh import](m4-tile-refill-fields.zip)

### One refill on 24 independently selected video entries

One extra tile bought 17 scalar-identical pops across 12 negotiation entries and 562 across 12 second-chance entries. One second-chance refill accounted for 399 of the 562. The candidate resumed only at a clean exterior minimum, where the queue's next key was on a tile outside the original writable footprint. All seven refills reached another exterior minimum. The other 17 entries fell back or reached the command cap on their first dispatch.

We fixed the sample before running either route. We excluded the 18 earlier windows, then kept four-layer, one-cell-track windows without necking or count dominance that reached pop 8,193. In chronological order, each phase contributed the midpoint of each of 12 equal rank strata. Negotiation had 6,267 eligible windows and second chance had 345. Each entry starts at pop 8,193. This samples that entry point in long windows on video. The two phases have different sampling fractions. [Selection](refill_entry_sample.py) · [All 24 rows, including entries with zero additional pops](rank-refill-runs.csv)

| M4 Pro video, all sampled entries | Negotiation | Second chance |
|---|---:|---:|
| Entries / clean refills | 12 / 3 | 12 / 4 |
| Initial → final committed pops | 2,689 → 2,706 | 4,237 → 4,799 |
| Final exits at exterior minimum / excluded queue key / geometry / 1,024-pop cap | 3 / 5 / 4 / 0 | 4 / 2 / 4 / 2 |
| Initial packet / useful result bytes | 11,788,488 / 253,052 | 11,639,932 / 380,960 |
| Incremental packet / useful result bytes | 24,428 / 1,888 | 25,100 / 51,332 |
| Diagnostic heap / decoded-tile readback bytes | 15,784 / 50,424 | 16,336 / 67,232 |
| Refill checkpoint copy / gather and pack, ms | 0.038 / 0.155 | 0.058 / 0.161 |
| Refill setup / submit through completion, ms | 0.137 / 2.351 | 0.170 / 21.664 |

Under the earlier StudyPC assumptions, all three negotiation refills exceeded their ideal transfer allowance. All four second-chance refills fit it across all three recorded clocks. The margin charges the packed input and useful output at the RX 9070 XT's 63.015 GB/s ideal link rate against the extra pops' uniform allowance. It assumes 3× forward search, a separate 2× block-grid backward improvement and free command setup and synchronization. Initial packets, diagnostic reads and M4 clocks are excluded from this incremental calculation. [StudyPC clock and link inputs](studypc-current-label-link.json)

| Phase | Window | Initial + additional pops | Packed input + useful output, bytes | StudyPC margin across three clocks, median [full range], ns |
|---|---:|---:|---:|---:|
| Negotiation | 2,592 | 13 + 8 | 10,016 + 704 | −109.2 [−109.9–−108.0] |
| Negotiation | 10,680 | 818 + 8 | 6,884 + 928 | −63.1 [−63.7–−61.9] |
| Negotiation | 12,133 | 208 + 1 | 7,528 + 256 | −115.9 [−116.0–−115.8] |
| Second chance | 19,932 | 7 + 399 | 4,704 + 34,804 | 3,414.7 [3,380.0–3,536.9] |
| Second chance | 20,024 | 465 + 36 | 7,664 + 4,400 | 173.2 [170.1–184.2] |
| Second chance | 20,263 | 364 + 55 | 6,496 + 4,448 | 383.4 [378.7–400.3] |
| Second chance | 20,456 | 233 + 72 | 6,236 + 7,680 | 508.5 [502.2–530.5] |

The full retained heap at the most productive refill had 261 keys. All 261 preceded the first competing tile or queue floor, with just one on the new tile. The other three second-chance refills covered 375, 488 and 570 keys but bought 36, 55 and 72 pops. The covered key count alone again missed the longest continuation. The 399-pop refill generated work after the decision to dispatch.

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Independent CPU expansion capture, trial 1 | 77.28807 | 18.55950 | 95.84757 | 113.405685 |
| Median [full range] | 77.28807 [77.28807–77.28807] | 18.55950 [18.55950–18.55950] | 95.84757 [95.84757–95.84757] | 113.405685 [113.405685–113.405685] |
| Live Metal expansion, trial 1 | 81.44629 | 18.99050 | 100.43679 | 118.171113 |
| Median [full range] | 81.44629 [81.44629–81.44629] | 18.99050 [18.99050–18.99050] | 100.43679 [100.43679–100.43679] | 118.171113 [118.171113–118.171113] |

Both one-thread routes used the same app-local Metal pricing module. The live run's 7,505 accepted expansions matched the independently captured CPU rows, including priorities, offered labels and cache updates. Both runs reproduced the canonical scalar session, full non-time logical report, 715,034,267 expansions and 22,410 ordered window digests and modes. Each fresh KiCad 10.0.8 import found 1,347/1,458 connections, 707 vias and zero new violations. StudyPC whole-route release timing and the independent second-chance backward improvement remain open. The archive includes both new source changes relative to the earlier long-prefix oracle and packed-refill candidate, the binaries, build and runtime pins, host and device captures, sessions, reports and imports. [Two complete M4 routes](m4-rank-refills.zip) · [Queue, packet and clock verification](rank_refill_evidence.py)

### Refilling only the cell at the exterior minimum

Shrinking the writable refill from 8×8 cells to one cell cut host uploads by 95.2% in negotiation and 94.7% in second chance. The smaller refill retained 3 of 17 additional negotiation pops and 5 of 562 second-chance pops. All seven commands next stopped at another exterior queue minimum.

The comparison includes every clean fault from the preceding 24-entry screen. The other 17 entries issued no refill there. At each of the seven faults, the host sent missing fields for the cell under the minimum key and its eight neighbours. Metal could expand the centre on any eligible layer, read and update neighbour labels, and reuse the original writable tiles. The five field groups each needed one nine-bit lane mask, a payload offset and constant-field bits. The two origin words and these descriptors took 68 bytes. Both versions issued one refill command at each fault. Upload bytes count the packed data written by the host to Metal shared memory. [All seven handoffs, clocks and transfer margins](point-refill-runs.csv)

| Video window | Wide → one-cell additional pops | Wide → one-cell input, bytes | One-cell useful result, bytes | Wide pops on original tiles / refill | Distinct refill cells expanded by wide run |
|---|---:|---:|---:|---:|---:|
| Negotiation 2,592 | 8 → 1 | 10,016 → 404 | 88 | 0 / 8 | 8 |
| Negotiation 10,680 | 8 → 1 | 6,884 → 372 | 116 | 0 / 8 | 8 |
| Negotiation 12,133 | 1 → 1 | 7,528 → 388 | 256 | 0 / 1 | 1 |
| Second chance 19,932 | 399 → 2 | 4,704 → 272 | 204 | 386 / 13 | 10 |
| Second chance 20,024 | 36 → 1 | 7,664 → 392 | 228 | 26 / 10 | 8 |
| Second chance 20,263 | 55 → 1 | 6,496 → 296 | 88 | 48 / 7 | 7 |
| Second chance 20,456 | 72 → 1 | 6,236 → 360 | 144 | 1 / 71 | 30 |

In window 19,932, giving the ordered search access to ten distinct cells on the larger refill let it complete 386 further pops on already resident tiles. Window 20,456 used the refill differently. Of its 72 pops, 71 were on the new tile. The cell counts come from replaying the wider run after the fault and would be unavailable when choosing the refill. A footprint policy needs to account for the work an exterior cell can unlock on the existing frontier.

| Incremental one-cell cost on M4 Pro | Negotiation, three refills | Second chance, four refills |
|---|---:|---:|
| Packed input / useful result, bytes | 1,164 / 460 | 1,320 / 664 |
| Diagnostic heap / decoded-field readback, bytes | 15,784 / 4,560 | 16,336 / 6,080 |
| Heap inspection and copy, ms | 0.057 | 0.052 |
| Host gather and pack, ms | 0.026 | 0.029 |
| Buffer setup and command encoding, ms | 0.208 | 0.216 |
| Submit through decode and search completion, ms | 1.088 | 1.284 |

At the ideal 63.015 GB/s link rate, the one-cell input and useful result alone exceeded the median conditional StudyPC allowance at each negotiation fault. Window 10,680 fit the most generous clock by 0.018 ns. All four second-chance transfers fit all three allowances. Their median margins were 12.705, 0.291, 4.036 and 2.131 ns in window order. These margins assume 3× eligible forward search, a separate 2× block-grid backward gain, and free setup, synchronization and audit. The M4 costs above are diagnostics. [Original StudyPC clocks and assumptions](studypc-current-label-link.json)

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Single writable cell, trial 1 | 80.16699 | 18.63210 | 98.79909 | 116.389800 |
| Median [full range] | 80.16699 [80.16699–80.16699] | 18.63210 [18.63210–18.63210] | 98.79909 [98.79909–98.79909] | 116.389800 [116.389800–116.389800] |

The seven initial packets and retained heap checkpoints matched the wider capture byte for byte. The reader cropped each original 10×10 host snapshot, replayed its scalar mutations, and checked the new wire packet and all 380 decoded words. All 2,116 device expansions matched the independent CPU oracle in order. The whole route matched canonical scalar copper, the full non-time logical report, 715,034,267 expansions and 22,410 ordered window digests and modes. Its fresh KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. StudyPC release timing remains open. [New build, route, fields and import](m4-point-refill.zip) · [Independent verifier](point_refill_evidence.py) · [Referenced entry data and CPU answers](m4-rank-refills.zip)

### Forecasting a forward refill before the first dispatch

Metal completed 55 additional second-chance pops without a second host wait when the forecast tile matched the exterior minimum in video window 20,263. This was the only match among seven clean faults. The host sent a tile at each of the 24 previously sampled entries, including 17 where the first dispatch ended without requesting one. The forecast packets cost 80,956 bytes in negotiation and 86,532 bytes in second chance. One 6,496-byte packet was used.

The rule was fixed before this run. It inspected the first 32 raw entry keys, skipping origins outside the writable tiles, expanded labels and labels with a different search generation. From each remaining origin it scored finite same-layer border labels by adding the origin’s current cost, the cost of unobstructed diagonal then axial steps at that layer’s directional prices, and the border heuristic. Ties went to the smaller destination node. The host packed the 8×8 tile containing the winning node, with the existing one-cell border. The score omits obstructions, turns and intervening queue updates. The 24 entries had already been characterized in the demand-refill screen. [Entry selection and prior route](m4-rank-refills.zip) · [Independent reconstruction of every forecast](forecast_tile_evidence.py)

Each entry submitted one Metal command buffer. The first search encoder ran against the original writable tiles. A device-side checkpoint copied its stop, heap and cache state for verification. Both the tile decoder and the second search checked the actual exterior minimum against the host’s forecast. On a match, the decoder read the committed resident fields and the second search continued from the retained heap. A miss left the first prefix for normal host retirement and fallback. The host waited once and replayed accepted offers through its original radix heap.

| All 12 entries per phase | Negotiation | Second chance |
|---|---:|---:|
| Predicted tiles / clean faults / matching tiles | 12 / 3 / 0 | 12 / 4 / 1 |
| Additional exact pops, forecast / previous on-demand | 0 / 17 | 55 / 562 |
| Forecast packet bytes used / unused | 0 / 80,956 | 6,496 / 80,036 |
| Additional useful result bytes | 0 | 4,448 |
| Prediction / packet gather, ms | 0.277 / 0.177 | 0.376 / 0.175 |
| Buffer and command setup including initial search, ms | 230.022 | 2.398 |
| Submission through synchronized completion, ms | 144.350 | 161.072 |
| Result and audit read after completion, ms | 0.328 | 0.446 |

The first negotiation setup included Metal pipeline creation and took 227.998 ms. The synchronized intervals include the initial search, the diagnostic checkpoint and both conditional encoders. Packet bytes count host-written shared memory. Each entry also supplied two 12-byte search-control arguments and allocated a 92,192-byte verification buffer in shared memory. The checkpoint wrote 32 header bytes and copied the pending keys only at a clean fault. [All 24 proposals, outcomes and clocks](forecast-tile-runs.csv)

| Window at a clean fault | Rank of actual tile / tiles scored | Additional pops, forecast / previous on-demand |
|---|---:|---:|
| Negotiation 2,592 | 3 / 88 | 0 / 8 |
| Negotiation 10,680 | 22 / 84 | 0 / 8 |
| Negotiation 12,133 | 7 / 16 | 0 / 1 |
| Second chance 19,932 | 10 / 81 | 0 / 399 |
| Second chance 20,024 | 2 / 43 | 0 / 36 |
| Second chance 20,263 | 1 / 121 | 55 / 55 |
| Second chance 20,456 | 8 / 102 | 0 / 72 |

The independent reader ranked all distinct tiles by their best entry score after the run. All seven requested tiles were represented. Their ranks show why sending just the best scored tile missed six opportunities, including the longest continuation. The device used only the first prediction.

Charging every forecast packet and the additional useful results against the previous uniform StudyPC allowance gives a negotiation shortfall of 1.285 µs in each of the three trials. Second chance falls short by 0.870, 0.887 and 0.891 µs, respectively. This incremental calculation grants an ideal serial transfer rate of 63.015 GB/s, 3× eligible forward search, a separate 2× block-grid backward improvement and free prediction, setup, control, synchronization and audit. The M4 measurements establish ordered execution and traffic. Full release speed remains open on StudyPC. [Original StudyPC clocks and link](studypc-current-label-link.json)

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| One predicted tile, trial 1 | 81.95436 | 18.79610 | 100.75046 | 118.445716 |
| Median [full range] | 81.95436 [81.95436–81.95436] | 18.79610 [18.79610–18.79610] | 100.75046 [100.75046–100.75046] | 118.445716 [118.445716–118.445716] |

The 24 entry packets and checkpoints matched the previous captures. Every packed tile matched its host fields, and the one decoded tile matched the on-demand device readback. All 6,981 accepted expansions matched the independent CPU answers. The full route matched canonical scalar copper, the non-time logical report, all 715,034,267 expansions and 22,410 ordered window digests and modes. A fresh KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. [Build, packets, complete session, report and import](m4-forecast-tile.zip)

### Retaining forward fields across different search windows

Keeping a 1 MiB field dictionary on Metal saved 6,508 bytes in negotiation and 23,348 bytes in second chance beyond encoding each initial packet cold. That is 0.43% and 1.33% of the respective cold packets. Most of the reduction from the original dense inputs came from compression within each packet. Across all 24 entries, a dictionary large enough to keep every definition would have saved a further 16,836 bytes with this encoding.

The complete M4 video route used the same 12 negotiation and 12 second-chance entries as the rank sample. At each entry, the host compared complete 64-word fields, including relative-parent codes, against an index of the definitions still on the GPU. A match needed one reference. A new field used the existing literal, palette or residual encoding. Metal appended the new definitions to private memory and decoded the input into separate writable search storage in the first command buffer. Committed search writes therefore left the reusable definitions intact. The host cleared the dictionary and repacked the current entry when the new definitions would exceed 1 MiB. Unsampled windows issued no packets and installed no entries. [Original compression scheme](#relative-parent-indices-and-packed-integer-residuals) · [All windows and command clocks](field-arena-runs.csv)

| First-dispatch field packet, bytes across 12 entries | Negotiation | Second chance |
|---|---:|---:|
| Original dense input | 10,783,536 | 10,762,680 |
| Original encoder, cold at every entry | 1,499,916 | 1,758,808 |
| Uploaded with the retained dictionary | 1,493,408 | 1,735,460 |
| Newly installed definitions within those uploads | 1,251,344 | 1,494,344 |
| References to a definition from an earlier entry, count | 14,924 | 16,575 |
| Reconstructed upload with unlimited retention | 1,490,584 | 1,721,448 |

Repeated references to the same value count each time in the reference row. A cold packet already sends that definition once, so only its first reuse in each packet saves definition bytes. In second chance, 5,564 saved bytes came from definitions first installed in negotiation. The private buffer reset in windows 16,860 and 20,263 and occupied at most 1,026,872 of its 1,048,576 bytes. The host index peaked at 11,298 distinct 64-word keys. The unlimited calculation kept all prior definitions by full content and charged the same directory and reference bytes. It would have accumulated 2,728,852 definition bytes by the final entry. Its advantage over the measured buffer was 2,824 bytes in negotiation and 14,012 in second chance.

The cost-to-come and parent fields accounted for 798,324 bytes of new definitions in negotiation and 948,172 in second chance, assigning each new definition to its first use. A larger dictionary could recover definitions discarded at reset. It could do little for these inputs whose exact field values had never been supplied.

| Complete handoff accounting across the sampled windows | Negotiation | Second chance |
|---|---:|---:|
| Separate parent and planar-border input, bytes | 1,004,952 | 877,252 |
| Later on-demand tile uploads, bytes | 24,428 | 25,100 |
| Total host input / useful result, bytes | 2,522,788 / 254,940 | 2,637,812 / 432,292 |
| Initial pipeline and dictionary initialization interval, ms summed | 92.341 | 0.001 |
| Host field encoding, ms | 11.350 | 12.489 |
| First buffer setup and command encoding, ms | 2.139 | 2.420 |
| First submit through synchronized completion, ms | 149.945 | 160.584 |
| On-demand refill setup / synchronized wait, ms | 0.130 / 2.423 | 0.155 / 20.337 |

Host input counts the data supplied to Metal shared buffers. The first wait includes the device-local dictionary append, decode, dense audit copy and exact search. The audit copied all 10,783,536 and 10,762,680 decoded bytes within the respective phases. The separate host time columns above cover field encoding, setup and waits. They exclude the existing initial field gather and post-command verification.

At the ideal StudyPC link rate of 63.015 GB/s, charging total host input and useful output against all 2,706 negotiation and 4,799 second-chance committed pops gave negotiation shortfalls of 23.075, 23.491 and 23.705 µs on the three original clocks. Second chance had 1.362 µs to spare on the first clock, then fell short by 0.109 and 0.526 µs. This calculation assumes 3× eligible forward search, a separate 2× block-grid backward improvement, uniform allowance per pop and free encoding, setup, synchronization and audit. M4 clocks describe the diagnostic run. [StudyPC budget inputs](studypc-current-label-link.json)

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Retained field dictionary, trial 1 | 80.72443 | 18.81350 | 99.53793 | 117.287112 |
| Median [full range] | 80.72443 [80.72443–80.72443] | 18.81350 [18.81350–18.81350] | 99.53793 [99.53793–99.53793] | 117.287112 [117.287112–117.287112] |

The independent reader checked every reference and reconstructed each original field. All 24 dense device readbacks matched the host captures byte for byte. Running the earlier encoder cold on each of the same inputs reproduced the cold comparison sizes. All 7,505 accepted expansions matched the independent CPU answers. Both phases preserved every prior handoff and stopping condition. The full scalar session, non-time logical report, 715,034,267 expansions and 22,410 ordered window digests and modes matched. Fresh KiCad 10.0.8 returned 1,347/1,458 connections, 707 vias and zero new violations. StudyPC whole-route release timing remains open. [New wires, binary, settings, session, report and import](m4-field-arena.zip) · [Independent verification](field_arena_evidence.py) · [Referenced dense inputs and CPU answers](m4-rank-refills.zip)

### Packing the planar border before forward search

The M4 sent 467,448 bytes of planar-border input in negotiation and 447,040 in second chance for the same 24 video entries. This cut the border packet by 52.9% and 48.8%, respectively. All 24 device readbacks reproduced the original border, including stale labels and float bit patterns. Negotiation still exceeded its conditional StudyPC transfer allowance on all three clocks. Second chance fit in aggregate on all three, with six of its twelve entries over budget on each clock. [All entry sizes, costs, stops and margins](border-columns-runs.csv)

The host kept the same sorted cell directory and label order. It grouped consecutive records in blocks of 32 and encoded each integer column as a minimum plus unsigned differences at the smallest sufficient bit width. Each column used two directory words. A constant column needed no payload. The first Metal command buffer decoded both tables into their original writable layout, copied them for verification, then ran the existing search. The field dictionary, parent links, on-demand refill and host radix-heap retirement used the preceding trial's implementation. The 12 entries per phase were selected by chronological rank in the earlier refill study. This comparison uses those same entries to isolate the transport change. [Entry selection and independent CPU captures](m4-rank-refills.zip) · [Core wire control](m4-field-arena.zip)

| Across the 12 entries in each phase | Negotiation | Second chance |
|---|---:|---:|
| Border cells / layer labels | 6,824 / 25,276 | 5,866 / 22,281 |
| Dense border / uploaded border, bytes | 991,920 / 467,448 | 872,604 / 447,040 |
| Core field / parent / refill uploads, bytes | 1,493,408 / 13,032 / 24,428 | 1,735,460 / 4,648 / 25,100 |
| Total input / useful result, bytes | 1,998,316 / 254,940 | 2,212,248 / 432,292 |
| Committed expansions | 2,706 | 4,799 |
| Entry key and tile selection / remaining core gather, ms | 0.396 / 9.095 | 0.303 / 8.988 |
| Parent / border gather, ms | 0.415 / 1.037 | 0.370 / 1.251 |
| Core / border encoding, ms | 11.286 / 0.354 | 12.691 / 0.319 |
| Pipeline and dictionary initialization interval, ms | 93.344 | 0.001 |
| First command setup / submit through completion, ms | 2.018 / 139.581 | 2.115 / 158.503 |
| Refill gather / setup / submit through completion, ms | 0.115 / 0.105 / 2.245 | 0.153 / 0.145 / 20.373 |

The setup and wait intervals include the verification copies and search. Upload sizes count data placed in Metal shared buffers. The archived wires and download hashes let the reader check both the independent CPU decode and the pre-search device copy against every original border word. The route's 7,505 ordered expansions, queue checkpoints, stop conditions, canonical scalar session, full non-time logical report and 22,410 ordered window digests and modes matched. Fresh KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. [Build, wires, full route, imports and checksums](m4-border-columns.zip) · [Independent reader](border_columns_evidence.py)

At the ideal StudyPC link rate of 63.015 GB/s, total input and useful output exceeded the three negotiation allowances by 14.752, 15.168 and 15.382 µs. Even removing every remaining border and parent byte would leave deficits of 7.127, 7.543 and 7.758 µs. Making this selection viable in negotiation requires fewer core or result bytes, or more accepted pops per handoff. Second chance had 8.115, 6.645 and 6.228 µs to spare across its twelve handoffs. These budgets assume 3× eligible forward search, a separate 2× improvement in block-grid backward search, uniform allocation per committed pop, and free setup, synchronization and auditing. [StudyPC clock inputs](studypc-current-label-link.json)

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Packed planar border, trial 1 | 81.10792 | 18.90960 | 100.01752 | 117.714687 |
| Median [full range] | 81.10792 [81.10792–81.10792] | 18.90960 [18.90960–18.90960] | 100.01752 [100.01752–100.01752] | 117.714687 [117.714687–117.714687] |

The M4 route checks correctness. Project speed still requires an isolated whole-route comparison on StudyPC.

### Uploading and decoding the live entry on StudyPC

StudyPC's Radeon took 8.253 ms across 12 negotiation entries and 10.032 ms across 12 second-chance entries to submit one pinned upload, decode its fields and synchronize. Host gathering and encoding, GPU search, refill and result transfer are outside those intervals. The complete handoff allowances for the same entries were 20.37–21.01 µs and 48.19–50.08 µs across the three original clocks. The first command alone exceeded even the most generous allowance at every entry. [All 24 measured rows and three budget joins](studypc-border-decode-runs.csv)

One complete StudyPC video route gathered the core fields, planar border and parent links at pop 8,193 in each of the earlier 24 rank-selected windows. The host packed the three inputs contiguously in pinned memory. A nonblocking HIP stream issued one host-to-device copy, appended fresh definitions to the retained 1 MiB field dictionary, decoded core and border into device storage and recorded a completion event. The host waited on that event, then downloaded all three buffers for a word-for-word audit. The scalar queue performed every expansion. The existing native HIP prices stayed active. All 24 live wire packets for each encoder, dense inputs and parent lists matched the earlier M4 captures byte for byte. [Original M4 search and independent scalar continuations](m4-rank-refills.zip) · [Packed M4 inputs](m4-border-columns.zip)

| StudyPC diagnostic across 12 entries per phase | Negotiation | Second chance |
|---|---:|---:|
| First-command host-to-device bytes | 1,973,888 | 2,187,148 |
| Key and tile selection / core gather, ms | 0.554 / 6.535 | 0.478 / 11.554 |
| Parent / border gather, ms | 0.671 / 1.841 | 0.587 / 2.549 |
| Core / border encoding, ms | 22.215 / 0.457 | 20.157 / 0.458 |
| Host setup / HIP buffer setup / pinned staging copy, ms | 20.744 / 10.328 / 0.105 | 1.405 / 0.072 / 0.105 |
| Submit through completion, median [full range] per entry, µs | 724.05 [425.50–1,009.00] | 916.50 [440.20–1,189.00] |
| Verification downloads after completion, ms | 8.869 | 8.318 |

The first negotiation entry includes 20.051 ms of host setup, including DLL loading and output vector creation, and 10.113 ms of HIP setup, including event, stream and buffer creation. Buffers were retained and grew on demand. The monotonic host interval from submission through the event wait includes queueing and two kernel launches. HIP reported negative decode-event intervals at windows 980 and 20,068 (−40.96 and −10.18 µs). The CSV preserves those readings. The budget comparison uses the host clock throughout.

The model allocates integration time uniformly per eligible pop, assuming 3× eligible forward search and a separate 2× second-chance block-grid backward improvement. We credited the first command for all 2,706 negotiation and 4,799 second-chance pops verified on M4, including continuations that required another command there. On the middle StudyPC clock, eight windows in each phase had too few scalar pops left after entry to amortize even this one submit-and-wait interval. Charging the measured host preparation too exceeded the allowance for **every remaining pop in all 24 windows**, on each of the three clocks. This result applies to staging a full entry at these points. To test retention across windows, measure the cost of maintaining device fields as the board changes, including the search generations and occupancy updates that invalidate them. [Clock inputs and allocation](studypc-current-label-link.json) · [Independent packet and budget checks](radeon_upload_evidence.py)

| Complete StudyPC video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Live upload and decode, trial 1 | 87.53843 | 23.84160 | 111.38003 | 133.020762 |
| Median [full range] | 87.53843 [87.53843–87.53843] | 23.84160 [23.84160–23.84160] | 111.38003 [111.38003–111.38003] | 133.020762 [133.020762–133.020762] |

The one-thread diagnostic used large pages on StudyPC's Ryzen 9 9950X3D2 and RX 9070 XT (gfx1201). Seventeen process observations covered the launcher and its parents through completion. Only the owned router appeared. Input, project rules, source, compiler setup and app-local runtime pins were checked. The full non-time logical report and canonical scalar session matched, with 715,034,267 expansions and all 22,410 ordered window digests and modes intact. A fresh KiCad 10.0.8 import matched 1,347/1,458 connections, 707 vias and zero new violations. The process time includes diagnostic I/O and device readbacks. Whole-route release speed remains open. [Source, build, clocks, process journal, session and import](studypc-border-decode.zip)

### Maintaining occupancy across forward searches

Keeping both occupancy counts for each requested tile on the M4 reduced second-chance update traffic by 22.3% against loading the same nonzero counts from scratch. Negotiation cost 2,256 bytes more than loading them from scratch. Most requests encountered new tiles. The existing compressed core packet already represented the occupancy fields in only 53,924 negotiation bytes and 62,716 second-chance bytes across 12 entries each. Even a free source of these fields would remove just 3.61% of the core upload in each phase, with the existing dictionary layout and reset points. [All tile requests, update sizes and packet accounting](occupancy-atlas-runs.csv)

The M4 reserved and zeroed a 65,318,912-byte private buffer for the four-layer board, indexed by 8×8 tile, layer and lane. One 32-bit word held the exact and clearance-margin counts for a layer cell. The first request for a tile inspected every valid site. After that, every scalar count write marked its XY lane if the tile was resident. A later request inspected the four layers of each marked site and sent an address and new value only where the packed count differed from its last upload. A return to zero required an update. Dirty lanes on other tiles waited for their next request. At each of the 24 previously ranked entries the host requested the original core and via-halo tiles together. The scalar queue kept ownership of all expansions.

| Across the 12 entries per phase | Negotiation | Second chance |
|---|---:|---:|
| Tile requests / first visits | 1,980 / 1,900 | 1,901 / 1,349 |
| Previously resident tiles, clean / touched since last request | 0 / 80 | 177 / 375 |
| Resident tiles after final entry | 1,900 | 3,249 |
| Scalar count writes / writes to resident tiles | 209,188,137 / 4,550,981 | 45,389,469 / 3,133,962 |
| Nonzero values on first visit / changed resident values | 176,220 / 10,598 | 142,858 / 17,105 |
| Changes that restored a zero | 2,257 | 3,177 |
| Cold address/value pairs / actual update bytes | 1,492,288 / 1,494,544 | 1,647,080 / 1,279,704 |
| Same updates packed into equal-value address runs offline, bytes | 307,992 | 272,624 |
| Removable core directory and references / exclusive definitions, bytes | 31,392 / 22,532 | 30,760 / 31,956 |

The write counts cover intervals ending at the sampled entries. The first second-chance interval starts after the last negotiation sample. The cold calculation charges eight bytes per nonzero packed count at every request. The offline encoding sorts updates by address and combines up to 256 consecutive identical values in two words. The reader decoded each run back to the exact address/value changes, including zeros. The 24-bit address fits this board. Both comparisons preserve the richer two-count resident state. The original core packet sends only the fields its current search mode needs, including derived site and block counts. Its removable-byte calculation preserves every dictionary definition used by another field in the same epoch and keeps the tile identifiers. Even the offline runs cost 254,068 and 209,908 more bytes than the respective removable core fields. [Packet replay and byte attribution](occupancy_atlas_evidence.py) · [Original core wires](m4-field-arena.zip)

| M4 diagnostic intervals and audit, summed | Negotiation | Second chance |
|---|---:|---:|
| Device initialization interval, ms | 55.553 | 0.001 |
| Select requested tiles, inspect counts and pack updates, ms | 1.695 | 1.677 |
| Update command setup / submit through completion, ms | 0.724 / 14.469 | 0.851 / 13.288 |
| Separate verification command through completion, ms | 3.470 | 2.972 |
| Verification tile IDs uploaded / result bytes read | 7,920 / 2,027,520 | 7,604 / 1,946,624 |

Each audit read all four layer counts for every requested tile. The live router checked both halves of every word against its scalar maps. Independent replay recovered all 438,768 and 433,633 occupancy words in the respective phases' original dense core and halo captures, including clipped edge lanes, per-layer counts, site maxima, nonzero layer counts and block totals. Marking a retained lane on a scalar write is included in the whole process time and has no separate clock. The M4 intervals describe maintaining and auditing the buffer. An integrated device search would also need to consume it and maintain its labels, heap and heuristic state.

| Complete M4 Pro video route, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Retained occupancy, trial 1 | 78.84315 | 18.62850 | 97.47165 | 115.077899 |
| Median [full range] | 78.84315 [78.84315–78.84315] | 18.62850 [18.62850–18.62850] | 97.47165 [97.47165–97.47165] | 115.077899 [115.077899–115.077899] |

The full non-time logical report, 715,034,267 expansions, 22,410 ordered window digests and modes, and canonical scalar session matched. A fresh KiCad 10.0.8 import returned 1,347/1,458 connections, 707 vias and zero new violations. StudyPC was running another 32-thread video benchmark. Project speed remains open. [New build, actual updates and readbacks, process journal, route and import](m4-occupancy-atlas.zip)

## Reusing a track cell across backward builds

Across 456 second-chance block-grid builds on video, a cell saved from an earlier build certified 1,758,463 track-square minima. Taking those returns would skip 10,795,535 scalar cell visits at the cost of 2,200,721 cell probes, including 442,258 that failed. That leaves **8,594,814 fewer visits out of 86,365,899 (9.95%)** in the track-square scan. The calculation charges each probe one visit. It excludes the cost of looking up the saved offset, testing its bounds and updating it. Negotiation made no block-grid builds. [Per-build verifier](track_witness.py) · [Full video evidence, including builds.csv](m4-track-witness.zip)

The earlier unit-mask experiment asked which squares a current mask could certify. This audit stored one byte per layer and 4×4 square (1,020,608 bytes on video). After the original shortcuts and first scalar visit, an eligible single-cell, non-neck track scan looked up its saved cell. Only a cell beyond the next scalar position and inside the current clip could trigger a probe. The probe applied the current corridor, forbid set, net or terminal permission, selected occupancy map, hard-routing rule and history cost. A hit retained the offset. On a miss, an original unit return beyond the second visit supplied the next offset. The ordinary per-build price cache already evaluates each square at most once. The saved offsets survived across builds and phases. [Original unit-mask study](../unit-masks/README.md) · [Private source, pins and commands](m4-track-witness.zip)

| Video phase | Builds | Original cell visits | Offset lookups | Cell probes | Failed probes | Scalar visits skipped on hits | Net visits saved |
|---|---:|---:|---:|---:|---:|---:|---:|
| Negotiation | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| Endgame | 289 | 37,645,114 | 2,556,924 | 647,809 | 54,500 | 3,910,226 | 3,262,417 |
| Second chance | 456 | 86,365,899 | 5,936,308 | 2,200,721 | 442,258 | 10,795,535 | 8,594,814 |
| Cleanup | 437 | 56,489,743 | 3,828,780 | 1,480,879 | 476,242 | 6,708,496 | 5,227,617 |

The M4 Pro audit executed the scalar scan on every hit and checked that it returned unit cost. Across all 1,182 builds, requests, scans, eligible unit returns and original visits agreed build by build with the independent demand trace. All 22,410 ordered window digests and modes, the full non-time logical report, and the canonical scalar session matched. A fresh KiCad 10.0.8 import reproduced 5,371 tracks, 707 vias, 1,347 of 1,458 connections, and zero new violations. [Independent demand](../field-profile/m5-square-demand.zip) · [Route, actual device, journals and import](m4-track-witness.zip)

| Complete M4 Pro video audit, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Trial 1 | 78.18169 | 18.51900 | 96.70069 | 114.582670 |
| Median [full range] | 78.18169 [78.18169–78.18169] | 18.51900 [18.51900–18.51900] | 96.70069 [96.70069–96.70069] | 114.582670 [114.582670–114.582670] |

The saved offset addresses one part of track pricing. Via pricing, cache writes, ordered settlements and fine-grid backward search still execute. In the earlier nine sampled builds, every corner requesting a fresh track price also required a fresh via price. This shortcut alone therefore removes no host synchronization at those corners. Its effect on StudyPC whole-route time remains unmeasured. [Nine-build dependency counts](corner-page-batch-builds.csv)

## Reconstructing the forward heuristic from the goal box on StudyPC

At 12 negotiation entries, the Radeon reproduced all 248,832 core heuristic values from the current goal box, weight and tile directory. The 12 packets occupied 4,416 bytes. Replacing the heuristic portion of the existing shared dictionary with these packets would save 141,780 bytes, or **9.49% of the core input**. At all 12 second-chance entries the block-grid backward field was active. It changed 226,591 of 248,832 values. Sending those corrections cost **809,900 extra bytes** compared with keeping the existing dictionary. [All 24 entries and clock joins](studypc-goal-box-runs.csv)

The probe used the same chronological sample and the same first 81 writable tiles as the earlier Radeon upload. On accepted pop 8,193 it sent the board dimensions, clipped goal box, binary64 weight, tile and layer counts, stage and sorted tile IDs. The kernel computed the octile distance in binary64 with floating-point contraction disabled, then rounded to binary32. Stage zero needed no per-layer directory. With a backward field active, the host inspected the current lookup inside the clip. Each 64-cell layer of a tile used the formula throughout, a single constant, two exception masks plus replacement words, or all 64 literals. The host retained the original heap, cache, rekeys, backward search and scalar fallback. The Radeon wrote a separate heuristic buffer for verification. [New source, settings, images, packets and readbacks](studypc-goal-box.zip)

| Quantity over 12 video entries per phase | Negotiation | Second chance |
|---|---:|---:|
| Values different from the goal-box formula | 0 | 226,591 |
| Tile layers using formula / constant / masks / literals | 3,888 / 0 / 0 / 0 | 212 / 140 / 259 / 3,277 |
| Existing core packet bytes | 1,493,408 | 1,735,460 |
| Removable heuristic references / exclusive definition bytes | 15,552 / 130,644 | 15,552 / 67,704 |
| New packet bytes, including the tile directory | 4,416 | 893,156 |
| Tile selection / host packing, ms | 0.628 / 0.004 | 0.448 / 3.914 |
| Host setup / device buffer reservation, including first use, ms | 19.688 / 10.989 | 0.036 / 0.082 |
| Copy to pinned host memory, ms | 0.011 | 0.030 |
| Enqueue through synchronization, ms | 5.042 | 7.130 |
| Per-entry enqueue through synchronization, µs, full range | 165.6–930.3 | 344.8–1,086.9 |
| Separate verification download, ms | 2.437 | 2.447 |

The verifier reconstructed every device output independently and compared all 497,664 binary32 words with the original scalar captures by tile, layer and lane. Byte accounting kept the original dictionary epochs and every definition referenced by another field. It charged the full new packet, including another copy of the tile IDs. The byte savings assume integration into the existing core packet. The measured command ran separately and synchronized once per entry. Each command exceeded even the largest of the three conditional StudyPC integration allowances for its entry, before charging host preparation or the verification download. Charging these command times to a fused search would require a new measurement. [Independent decoder and accounting](goal_box_evidence.py) · [Prior full-packet measurement and conditional budget](studypc-border-decode-runs.csv)

| Complete StudyPC HIP video diagnostic, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Trial 1 | 87.86761 | 23.12300 | 110.99061 | 133.608552 |
| Median [full range] | 87.86761 [87.86761–87.86761] | 23.12300 [23.12300–23.12300] | 110.99061 [110.99061–110.99061] | 133.608552 [133.608552–133.608552] |

StudyPC reported a Ryzen 9 9950X3D2, 32 logical processors and an RX 9070 XT (gfx1201). This one-worker diagnostic used large pages and the pinned nightly HIP runtime. The full non-time logical report, 715,034,267 expansions, 22,410 ordered window digests and modes, and canonical scalar session matched. A fresh KiCad 10.0.8 import reproduced 5,371 tracks, 707 vias, 1,347 of 1,458 connections and zero new violations. The measurements support testing in-kernel goal-box evaluation in negotiation. In second chance the next input to investigate is the underlying backward grid used by the lookup, where multiple output cells can share a source corner. Whole-route acceleration remains open. [Route, process records and fresh import](studypc-goal-box.zip)

## Keeping the coarse backward bounds through a second forward handoff

StudyPC's Radeon reconstructed the forward heuristic at the same 12 second-chance entries using **66,864 bytes** of square bounds, tile addresses and search parameters. The earlier per-cell correction packets occupied 893,156 bytes. All 248,832 answers matched the earlier readbacks bit for bit. The existing core dictionary already shares most of these values. Its removable heuristic references and exclusive definitions occupied 83,256 bytes, leaving a potential saving of **16,392 bytes (0.94% of core input)** at these first handoffs. [Paired transfers and individual command intervals](studypc-block-field-runs.csv) · [Prior correction experiment](studypc-goal-box-runs.csv)

Within each layer and 4×4 square, the scalar backward lookup returns a single bound derived from four corner distances, goal membership and the current search generation. The host took that exact value once per square that intersected the clip. Each newly requested 8×8 tile supplied sixteen binary32 values across the four layers. The Radeon appended those values to private device storage and combined them with its goal-box estimate inside the clip. Each command sent a 64-byte header and 81 four-byte tile addresses. A second selection in the same search reused installed slots and appended only missing tiles. The host discarded the mapping at rekey and window exit. Negotiation required only the header and addresses.

The live router consumed the returned values for on-tile heuristic calls for up to 1,024 accepted pops after each handoff. It executed the ordinary lookup as an audit on each call, preserving lazy cache writes and checking the bits before using the device result. Off-tile calls used the scalar result. Both handoffs left heap ordering and fallback under host control. The test covered the 12 paired second-chance windows and six additional windows per phase. The additional windows were the six chronological stratum midpoints among eligible searches reaching pop 9,217 after excluding the earlier rank and node-access samples. The eligible pools contained 6,070 negotiation and 318 second-chance windows. [Selection and independent resident-slot replay](block_field_evidence.py)

| Window group | Pop at handoff | Reused tiles / requested | Actual upload bytes | Device answers used / off-tile scalar calls | Enqueue through sync, ms total |
|---|---:|---:|---:|---:|---:|
| Held-out negotiation, 6 windows | 8,193 | No backward field | 2,328 | 19,957 / 9,511 | 2.087 |
| Held-out negotiation | 9,217 | No backward field | 2,328 | 22,304 / 6,442 | 1.294 |
| Held-out second chance, 6 windows | 8,193 | 0 / 486 | 33,432 | 24,684 / 2,368 | 4.839 |
| Held-out second chance | 9,217 | 337 / 486 | 11,864 | 21,156 / 8,156 | 2.097 |
| Paired second chance, 12 windows | 8,193 | 0 / 972 | 66,864 | 31,604 / 12,803 | 8.548 |
| Paired second chance | 9,217 | 532 / 972 | 32,816 | 37,838 / 9,752 | 5.152 |

Retaining 337 of 486 tiles avoided 21,568 upload bytes on the second held-out second-chance handoff. Setup and synchronization still dominate this command at the measured intervals. Negotiation enqueue through completion ranged from 144.8 to 623.5 µs and second chance from 204.1 to 1,126.8 µs. Every one of the 48 commands exceeded all three conditional integration allowances, even crediting the command for every accepted pop up to its next boundary, including off-tile work. The clock excludes host gathering, pinned staging and the separate 82,944-byte download per command. The result supports retaining the bounds for direct use by an on-device search. Measuring that search requires fusing lookup into expansion so the host need not wait for a separate heuristic command. [Per-entry selection, packing, setup, submission, wait, readback and budget joins](studypc-block-field-runs.csv)

| Complete StudyPC HIP video audit, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Trial 1 | 92.58678 | 24.22060 | 116.80738 | 140.743482 |
| Median [full range] | 92.58678 [92.58678–92.58678] | 24.22060 [24.22060–24.22060] | 116.80738 [116.80738–116.80738] | 140.743482 [140.743482–140.743482] |

The one-worker route used large pages, the pinned nightly HIP runtime and the RX 9070 XT (gfx1201). All 995,328 device output words matched the live scalar fields and independent packet replay. The router used 157,543 checked GPU answers. The canonical session, 22,410 ordered window digests and modes, and every non-time logical report and phase field matched scalar. A fresh KiCad 10.0.8 import reproduced 5,371 tracks, 707 vias, 1,347 of 1,458 connections and zero new violations. This diagnostic leaves the whole-video speed target open. [Full route, sources, pinned images, packets, readbacks, process journal and import](studypc-block-field.zip)

## Fusing the backward bound into forward expansion

On 12 video windows, the fused forward kernel reproduced 5,610 committed expansions and 17,875 ordered offers and cache probes across 24 handoffs. This first check executed the HIP kernel source as C++ on the M5 Max CPU. The complete video route consumed the returned labels and priorities and continued on the scalar heap after each prefix. The draft includes the pinned candidate for the RX 9070 XT. Its native command and project speed still need measurement. [Inputs, returned work, portable kernel adapter, complete route and fresh import](m5-fused-bound.zip)

The search now computes the goal-box term when testing a popped node or pricing a surviving offer. In second chance it reads one retained 4×4 bound for the current layer inside the clip. Each new tile appends sixteen bounds. The first packet stays resident through the second handoff. A rekey clears the host slot directory, the next window starts a fresh generation, and fine-stage entries take the scalar path. The tested entries cover stage zero and block-grid stage one. The search packet carries eight fields per layer per tile in place of nine. It appends coordinates, weight, tile slots and newly requested bounds to the same upload. The device and host audit snapshots retain their original stride with a zero in the unused field.

| Video handoffs | Entries | Committed pops | Original upload, bytes | Fused upload, bytes | Bound packet included, bytes |
|---|---:|---:|---:|---:|---:|
| Negotiation, first | 5 | 1,198 | 347,624 | 286,260 | 1,940 |
| Negotiation, second | 5 | 843 | 107,100 | 89,632 | 1,940 |
| Second chance, first | 7 | 1,818 | 493,180 | 483,140 | 39,004 |
| Second chance, second | 7 | 1,751 | 102,620 | 103,484 | 9,884 |

Across the second-chance refills, 455 of 567 tile bounds were available from the first packet. Even with that reuse, five of seven refills grew, by 188 to 796 bytes each. The original dictionary shared field values across tiles and layers. The combined packet counts include the cost of the new slot directory as well as every saved definition. The verifier independently reconstructed all 497,664 heuristic words from the combined packets and compared them with the original scalar fields. It checked every returned expansion, offer, probe sequence, stop reason, and the complete committed or restored snapshots. [Per-handoff figures and held-out windows](m5-fused-bound-runs.csv) · [Verifier](fused_bound_evidence.py)

| Complete M5 Max CPU correctness run, seconds | Negotiation | Second chance | Within-trial sum | Whole process |
|---|---:|---:|---:|---:|
| Trial 1 | 69.26895 | 16.37070 | 85.63965 | 101.613615 |
| Median [full range] | 69.26895 [69.26895–69.26895] | 16.37070 [16.37070–16.37070] | 85.63965 [85.63965–85.63965] | 101.613615 [101.613615–101.613615] |

The complete non-time report, all 22,410 ordered search digests and modes, and the canonical scalar session matched. A fresh KiCad 10.0.8 import reproduced 1,347/1,458 connections, 5,371 tracks, 707 vias and zero new violations. This CPU diagnostic supplies no Radeon command timings. It used one worker on macOS 27.2.1 with Apple clang 21.0.0. [Archived report, process clock and KiCad result](m5-fused-bound.zip)

### Rekey during a fused prefix

In a separate M5 Max CPU check, window 19,950 entered the fine heuristic at expansion 8,226, two pops into a 343-pop coarse-stage prefix. The router discarded the remaining 341 pops, invalidated the directory of 81 resident tiles and completed 5,684 fine-stage expansions on the scalar path. It issued one fused handoff in this trial. A scalar-only run in the same binary used the same forced trigger. Every ordered search digest and mode matched across their 22,410 windows, as did their complete non-time reports and 715,238,139 expansions. Both sessions also reproduced the default scalar copper. Separate fresh KiCad 10.0.8 imports found 1,347/1,458 connections and zero new violations in both. [Paired routes, trigger change, binary, imports and exact return](m5-fused-bound-rekey.zip)

| M5 Max CPU diagnostic, one trial per arm | Negotiation, s | Second chance, s | Within-trial sum, s | Whole process, s |
|---|---:|---:|---:|---:|
| Scalar, trial 1 | 70.56983 | 16.44690 | 87.01673 | 103.016694 |
| Scalar median [full range] | 70.56983 [70.56983–70.56983] | 16.44690 [16.44690–16.44690] | 87.01673 [87.01673–87.01673] | 103.016694 [103.016694–103.016694] |
| Fused, trial 1 | 70.93282 | 16.47480 | 87.40762 | 103.354244 |
| Fused median [full range] | 70.93282 [70.93282–70.93282] | 16.47480 [16.47480–16.47480] | 87.40762 [87.40762–87.40762] | 103.354244 [103.354244–103.354244] |

Changing the trigger added 203,872 expansions relative to the default run. These diagnostic clocks are for the two complete portable runs. The StudyPC candidate retains the default trigger.

## Skipping rejected via cells across destination layers

On the complete M5 Max Metal video route, the backward search skipped 62,166,375 of 198,993,109 second-chance via-square cell visits (31.24%). All 55,380,822 fresh via memo writes remained in their original order. Negotiation made no block-grid backward builds on this route. This candidate addresses one component of the second-chance budget. Its effect on elapsed time still needs the StudyPC comparison.

Each backward build starts with an empty 16-bit rejection mask for each physical 4×4 square in its clipped rectangle. Destination layers can reuse four reasons for rejection during that build: outside the corridor, prohibited or already owned via, negative via-check result, or occupied via under hard routing. The search records a via-check rejection after the normal memo write. The remaining bits are scanned in scalar row-major order. Track clearance, destination-layer occupancy and terminal checks are evaluated for the current layer. The peak allocation was 510,304 bytes.

| Phase | Backward builds | Original cell visits | Visits skipped | Scans with no remaining cells |
|---|---:|---:|---:|---:|
| Endgame | 289 | 99,542,740 | 50,804,437 | 2,839,538 |
| Second chance | 456 | 198,993,109 | 62,166,375 | 3,214,922 |
| Cleanup | 437 | 145,784,397 | 73,373,366 | 4,116,304 |

The differential audit checked price bits, ordered fresh writes, counters and site state against the scalar scan. The independent M4 scalar trace matched original demand in all 1,182 builds. The aligned layout also reproduced the 272,457,200-byte backward trace, including 32,881,070 ordered settlements and the request and stop state. Each complete route reproduced the 22,410 ordered forward windows, full non-time report and canonical scalar copper. Fresh KiCad 10.0.8 imports each found 1,347/1,458 connected, 5,371 tracks, 707 vias and zero new violations. [Per-build counts, checked source, images, sessions and imports](m5-backward-via-lanes.zip)

The following are M5 Max correctness runs with instrumentation, Apple clang 21.0.0 on macOS 27.2.1. Each row is one trial, so its median and both endpoints of its range equal the value shown. The sum uses both phases from that trial.

| Configuration | Negotiation (s) | Second chance (s) | Sum (s) | Whole process (s) |
|---|---:|---:|---:|---:|
| Compact, differential audit | 69.30971 | 19.16620 | 88.47591 | 105.280816 |
| Compact | 70.60372 | 15.97000 | 86.57372 | 101.249587 |
| Aligned, ordered trace | 70.33622 | 16.32680 | 86.66302 | 101.798974 |

The release build uses the aligned mask with the diagnostic counters and tracing removed. The StudyPC stage contains 29 pinned inputs and scalar answers for a release check and three interleaved trials per board in each of four arms (control/candidate × CPU/HIP). [Release patch](via_lane_release.py) · [Pinned input source, stage payload and launcher](via-lanes-release-stage.zip)

The M5 release build subsequently reproduced scalar copper, logical reports and fresh KiCad outcomes on all 29 boards. [Per-board phase sums, whole clocks and import results](m5-via-lanes-release-all29.md)

## Reading four-layer bounds from a base layer and exceptions

The seven second-chance refills in the fused search now need 99,868 bytes of combined search and bound input. The previous fused layout needed 103,484 bytes. The earlier search with a separate heuristic field needed 102,620 bytes. Six of the seven new refills fit below that earlier size. Window 20,100 still exceeded it by 120 bytes. These are measured packet lengths at the same ordered search boundaries.

Each new 8×8 tile carries four 4×4 bounds from layer zero. A 12-bit mask identifies which of the corresponding squares on the other three layers differ in their 32-bit float representation. The descriptor also holds the offset of the four base words. For an exception, one population count gives its literal position. If the descriptors, base words and literals together cost at least as much as all sixteen original words per new tile, the packet keeps the flat values. The search already has the tile IDs. A first handoff takes its slot from tile order and a refill sends just one byte per requested slot, padded to a word. Negotiation needs only the 64-byte goal-box header. A reference surviving into a refill uses the first packet’s own encoding flag.

| Complete portable video route, sampled handoffs | Handoffs | Ordered pops | Previous / new bound bytes | Previous / new combined input bytes |
|---|---:|---:|---:|---:|
| Negotiation, first | 5 | 1,198 | 1,940 / 320 | 286,260 / 284,640 |
| Negotiation, refill | 5 | 843 | 1,940 / 320 | 89,632 / 88,012 |
| Second chance, first | 7 | 1,818 | 39,004 / 26,756 | 483,140 / 470,892 |
| Second chance, refill | 7 | 1,751 | 9,884 / 6,268 | 103,484 / 99,868 |

Across the 14 second-chance handoffs, the layer encoding removed 15,864 bytes, or 2.70% of the combined search input. At the StudyPC link's ideal 63.015 GB/s ceiling, this changes the calculated one-way serialization time by 0.252 µs across all 14. Host packing, command count, device instructions and return traffic are separate costs. [StudyPC link assumptions](studypc-current-label-link.json)

The M5 Max CPU ran the changed HIP search source through the portable adapter on the complete video route. All 24 inputs decoded as expected. The returned buffers matched every ordered expansion, offer and probe, plus the committed or restored label state. The route matched all 22,410 window digests and modes, scalar copper and full non-time report. Fresh KiCad 10.0.8 import found 1,347/1,458 connected, 5,371 tracks, 707 vias and zero new violations. The single diagnostic trial took 69.42717 s in negotiation, 16.31950 s in second chance, 85.74667 s for their sum and 101.742667 s for the whole process. For each clock the median and both endpoints equal this one observation. [Source, packets, trial clocks, session and import](m5-layer-bound-exceptions.zip)

A separate M5 Max Metal kernel executed the changed lookup on all 48 earlier Radeon field captures. On the 36 second-chance captures it reproduced all 46,656 requested bound words, including reused slots and one first handoff that kept the flat payload. Twelve stage-zero captures returned the expected inactive sentinel. The six held-out second-chance windows used 23,260 bytes on first entry and 7,112 bytes on refill, down from 33,432 and 11,864. Their refills reused 337 of 486 slots. Metal ran the bound lookup only. The full-route timings above are portable CPU diagnostics. StudyPC has yet to measure the lookup's added instructions against the upload saving. [Independent encoder and replay checks](layer_bound_evidence.py) · [Individual GPU inputs and outputs](m5-layer-bound-exceptions.zip)

## Fused forward lookup on the RX 9070 XT

StudyPC completed the video route with the forward search reading the goal box and retained coarse bounds inside the HIP kernel. Its 24 handoffs reproduced the scalar-checked 5,610 ordered expansions, 17,875 offers and 17,875 cache probes. Every returned prefix, stop, committed or restored snapshot, and all 22,410 ordered search windows matched. The same-export KiCad 10.0.8 import reproduced the scalar 1,347/1,458 connections, 5,371 tracks, 707 vias and zero new violations. Source, input rules, app-local HIP runtime and loaded device were checked. The host observer sampled the routing process under the item 19 harness after the independent CCD run ended. [Full input and output packets, logs, process samples, session and import](studypc-fused-bound.zip)

| Actual Radeon handoffs, summed milliseconds | Negotiation (10) | Second chance (14) |
|---|---:|---:|
| Host gather | 3.671 | 7.614 |
| Host encoding | 4.809 | 8.230 |
| Upload | 3.522 | 23.053 |
| Launch through synchronized result header | 286.707 | 203.194 |
| Return of rows | 3.590 | 42.377 |
| Gather through rows, including setup | 304.421 | 286.505 |
| Additional audit download | 3.373 | 5.484 |

Even the measured upload alone exceeded each of the three prior per-prefix integration allowances on all 24 commands. The host gather-through-rows interval, excluding the separate audit download, ranged from 2.190 to 83.705 ms in negotiation and 1.413 to 44.741 ms in second chance. The first device setup includes initialization. One HIP replay event duration was negative. The synchronized host intervals above use the monotonic clock. These are short audited prefixes inside one route. [All host and device clock boundaries, work counts and allowances](studypc-fused-bound-runs.csv)

| StudyPC HIP correctness trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Whole process (s) |
|---|---:|---:|---:|---:|
| Video, one worker and large pages | 86.01790 | 23.78550 | 109.80340 | 132.325955 |

There was one instrumented trial, so its median and both range endpoints equal the recorded values. The whole time includes diagnostic capture and verification. At the 1,024-pop cap, the complete-route clock analysis gives a conditional limit of 26.167 µs [23.010–26.870] per causal command even with instantaneous eligible forward work. The earlier layer-exception packet saves only 15,864 bytes over the fourteen second-chance handoffs. The much larger costs here are repeated preparation, submission, synchronization and return. [Whole-route assumptions, bounds on cap and per-trial phase sums](studypc-whole-window-budget.md)

### Starting forward search at the first seed

The fused kernel stopped before committing its first pop in all 48 attempts. Both tile layouts supplied the first scalar key at all 24 entries. Every first node was a terminal, and the kernel returned its geometry stop when it needed a directed edge decision. Shrinking the input saved about 70% of the packed bytes. It left the missing edge decision on the first expansion. [Packets, scalar answers, source, settings and KiCad imports](m5-cold-seed-tiles.zip)

The sample took 12 chronological stratum midpoints in each phase among four-layer, single-disk searches selected by the prior-net placement rule. Two negotiation windows and three second-chance windows finished within 8,192 pops. Both arms used the same seeds and one command per window. The full arm grew the tile set to 81 starting at the highest-priority seeds. The ring arm included the seed tiles and their immediate orthogonal neighbours. The queue could supply up to 256 keys. One negotiation queue and four second-chance queues exceeded that limit.

| Phase | Full / ring core tiles | Full / ring halo tiles | Full / ring packed bytes | Committed pops |
|---|---:|---:|---:|---:|
| Negotiation | 972 / 160 | 620 / 258 | 316,540 / 97,480 | 0 / 0 |
| Second chance | 972 / 142 | 618 / 248 | 335,216 / 99,136 | 0 / 0 |

The reader reproduced the selection, tile directories and first scalar keys. Every returned snapshot matched its input after the uncommitted expansion. All three routes matched the complete scalar report, copper and 22,410 ordered windows. Each fresh KiCad 10.0.8 import returned 1,347/1,458 connections, 5,371 tracks, 707 vias and zero new violations. The scalar route opened the M5 Max Metal pricing module. Both forward-search arms executed the HIP source through the portable CPU adapter. [Ordered evidence reader](cold_seed_evidence.py)

| M5 correctness trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Whole (s) |
|---|---:|---:|---:|---:|
| Scalar with Metal pricing | 69.02566 | 16.36640 | 85.39206 | 101.118804 |
| Full tile set | 70.35537 | 16.38850 | 86.74387 | 102.731742 |
| First ring | 70.27371 | 16.45770 | 86.73141 | 102.550768 |

Each arm has one observation, so its median and both range endpoints equal the displayed value. The entry test identifies terminal geometry as a prerequisite for useful work on these sampled seeds.

### Validating only the edges requested from a seed

On the same 24 seed queues, assuming each directed edge would pass geometry and checking that assumption before retirement let the full tile set commit **7,471 scalar expansions**. It finished one entire 348-pop second-chance search. The smaller set committed 933 expansions and reached its tile boundary at every entry. The inputs for both arms were byte-identical to their [first-seed counterparts](m5-cold-seed-tiles.zip).

The portable HIP search returned an eight-direction request mask with each proposed expansion. Before accepting any row, the host checked the requested terminal segments and near-obstacle edges without writing the edge cache or charging logical work. It stopped at the first denial. Retiring each accepted row ran its ordinary geometry calls in scalar direction order to update the original counters and cache. The diagnostic made one proposal per window and discarded the speculative snapshot on a cut. At negotiation window 4,956 the scalar router denied direction 1 from node 3,313,344 on expansion 223. The full arm kept the first 222 of 480 proposed rows, dropped the remaining 258 and resumed the original scalar search. All observed terminal checks passed.

| Phase and tiles | Proposed | Committed | Accepted offers | Terminal / near-edge checks | Packed input (bytes) | Direction masks (bytes) |
|---|---:|---:|---:|---:|---:|---:|
| Negotiation, full | 3,872 | 3,614 | 10,901 | 130 / 1,399 | 316,540 | 15,488 |
| Negotiation, ring | 498 | 498 | 729 | 79 / 434 | 97,480 | 1,992 |
| Second chance, full | 3,857 | 3,857 | 11,115 | 259 / 1,611 | 335,216 | 15,428 |
| Second chance, ring | 435 | 435 | 746 | 119 / 442 | 99,136 | 1,740 |

Fourteen full-set commands stopped at a tile boundary, nine reached the 480-pop cap, and the remaining command emptied its queue in window 20,316. The independent scalar trace contained 348 accepted pops in that complete window. The verifier compared the ordered geometry requests through the first denial, all retired labels, offers, probes and memo writes, and replayed every proposal into its dense snapshot. Each of the three complete routes matched scalar copper, all non-time report fields and 22,410 ordered windows. Three fresh same-export KiCad 10.0.8 imports reproduced 1,347/1,458 connected, 5,371 tracks, 707 vias and zero new violations. [All proposals, independent oracle, sessions, imports and source](m5-seed-edge-demand.zip) · [Offline verifier](seed_edge_evidence.py)

| M5 correctness trial | Negotiation (s) | Second chance (s) | Within-trial sum (s) | Whole (s) |
|---|---:|---:|---:|---:|
| Scalar with Metal pricing | 69.68870 | 16.35980 | 86.04850 | 101.816019 |
| Full tile set | 70.89333 | 16.45940 | 87.35273 | 103.457203 |
| First ring | 71.08994 | 16.44040 | 87.53034 | 103.420219 |

The two proposal arms used the CPU adapter on the M5 Max. Each arm ran once, so its median and both range endpoints are the displayed value. The physical-device cost of returning and validating edge requests needs a native trial.
