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
