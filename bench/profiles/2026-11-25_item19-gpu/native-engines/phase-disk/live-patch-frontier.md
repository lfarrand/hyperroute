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

The next spatial layout to test is a sparse set of tiles covering several of the lowest pending keys, with their immediate neighbours. This targets the observed cause of 25 exits. In this diagnostic the host copied the heap, supplied 876,128 input bytes per dispatch, prepared estimates for the patch, synchronised, and maintained a host mirror. Multiplying the slice counts by a device rate would omit those costs. The 36 slices cover 1,173 of video's 642,483,206 accepted fine expansions. A StudyPC speed candidate still needs to charge setup, transfers, queue ownership, fallback and the backward search across complete routes. [StudyPC mode and integration budgets](frontier-mode-budget.md)

## Original correctness runs

These single-worker M4 runs used the video DSN and project rules from the independent scalar set. The router's reported seconds are retained for provenance. The correctness harness did not record process wall time or interleave timing arms. The standalone replay supplied each slice's saved state and had no whole-route timing.

| M4 diagnostic | Negotiation (s) | Second chance (s) | Within-run sum (s) | Whole router report (s) |
|---|---:|---:|---:|---:|
| Independent CPU expansion and capture with Metal pricing | 83.253 | 18.976 | 102.230 | 119.903 |
| Live device prefixes with host continuation | 81.455 | 18.812 | 100.266 | 117.536 |
