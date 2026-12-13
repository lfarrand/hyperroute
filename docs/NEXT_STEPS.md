# HyperRoute: the next steps

[Open the dependency graph](NEXT_STEPS.html). Review of `main` at `25380761`, 13 December 2026 (first written at `c419703` in #143; updated after #144, #145 and step H1). This page is the queue of work. It replaces the [50-step roadmap](NEXT_50.md) and its speed queue (S1 to S6), which stay as history. The numbered plan, [PLAN.md](PLAN.md), still holds each item's reasons, tests and **Done when**: a step here names the plan item it serves. A step fits one pull request or one decision. Its letter is its lane and its number is a name, not an order.

## Where the project stands

Both suites were recorded on Lee's PC on 13 December, after each of the two routing changes that merged that day (#113 and #112); #134, #135, #143, #145 and #144 then landed on `main` (`25380761`). No pre-existing pull request was open before this wave.

| Suite | Measure | After #113 (`pc/0014`, `krt-boards/0007`) | After #112 (`pc/0015`, `krt-boards/0008`) |
|---|---|---:|---:|
| 8 demos | Connected, by KiCad | 2,704 / 2,835 | 2,792 / 2,835 |
| | Vias | 1,049 | 1,407 |
| | Expansions | 987 M | 1,320 M |
| | Router seconds | 179.6 | 638.1 |
| 21 KRT boards | Connected, by KiCad | 3,525 / 4,688 | 3,643 / 4,688 |
| | Vias | 1,269 | 1,464 |
| | Router seconds | 342.4 | 509.3 |
| All 29 | New DRC violations | 0 | 0 |

The seconds are from records made while the PC was in use. They are not an interleaved comparison, and step M5 makes one.

- **Open on the demos, 43:** video 34, coldfire 4, interf_u 3, StickHub 2. The other four are complete. With `--escape-planner` the gate holds coldfire at 534 of 534.
- **Open on the KRT boards, 1,045:** haasoscope_pro_max_test 286, orangecrab_ext_pll 214, ulx3s 214, glasgow_revC 110, rp2350_fpga_eensy_prePlane 79, watchy 35, fb_t2q_human 24, tigard 23, fb_t2q_pairs2 21, fb_t2q_fresh 19, fb_t2q_pairs 19, esp_prog 1. Nine boards are complete.

## What changed the plan

- **#112 bought 206 connections and the price is not yet measured.** The search and the conflict check now agree, which closed 88 connections on the demos and 118 on the KRT boards. The same records show 3.6 times the router seconds on the demos and 358 more vias. Lee accepted interf_u at 197 of 200 and the extra expansions on video. What an expansion now costs, and why the vias rose, are steps M5, S1 and C6.
- **The largest known speed gain is merged and switched off.** `--wide-batch` (item 64, #128) measured 3.36 times faster over 29 boards and 81 more connections before #112 and #113. It has no record on current `main`, loses connections on interf_u, and repair is not yet parallel. Steps S5 to S8 take it to a decision; S9 and S10 use it to judge items 12 and 13.
- **Timing on the PC has a known noise floor and a known defect.** The affinity study (#134) reached 0.73% calibration noise with ordinary pages, and found that Windows backed only 66.6% of the bytes with large pages. Steps M1 to M3.
- **Nothing says why 1,045 KRT connections are open.** The cause ledger covers the demos only. Step K1 extends it, and K2 fixes what it finds.
- **The planner's hardest bar is met.** Coldfire with `--escape-planner` is at 534 of 534. Steps C7 to C9 re-measure the rest and put the default to Lee.
- **The research notes of #135 give replay tests that need no new router.** Steps R1 to R5. Item 19 stays closed: R7 reopens a GPU question only if R2 produces batches large enough to matter.
- **Issue #139** holds three follow-ups to the DSN and grid fixes of #138. Steps H4 and H5.
- **#144 and #145 landed after the initial 13 December review.** #144 defined final-copper routing clean-up audit metrics (corners, stubs, vias in SMD pads, width changes and close-run length) in item 16 (step C6). #145 archived the 54 unmerged branches' 215 unique files under `bench/sweeps/2026-12-13_unmerged-branches/` and preserved the 269 commits of the 51 shared-history branches in PR #145's head (`354670e`), after which those 51 remote branches were deleted; three separate-root branches remain on `origin` for step H3.

## How to read the graph

- **A solid arrow** is a need: the step uses the other's output or its verdict. **A dashed arrow** is an order of work that is proposed, not forced: the later step is better taken after the earlier one.
- **Done** means the step is complete and satisfies any step that needs it. **Ready** means that every need is met. **Waiting for Lee** means that the step is his decision, his boards or his PC's screen. **Conditional** means that it starts only if an earlier step's result asks for it.
- **One timing run at a time on Lee's PC.** Steps M1 to M5, S4, S5, S9, S10, S13, S14 and C7 share that slot. Steps that change routes land one at a time, each with both records.
- **A step does not replace the gates.** Zero new DRC violations on every board, deterministic sessions, and the rest of [AGENTS.md](../AGENTS.md) hold for every one.

## Start here

18 steps have no unmet need (H1 is done). In the order this review would take them:

1. **M5**, then **S1** and **S11**: find what #112 costs, before anything else is timed against it.
2. **S6** and **S5**: finish and record `--wide-batch`, the one measured route to a large gain.
3. **C1** and **K1**: the two cause ledgers. Every completeness step reads them.
4. **M1** and **M2**: one timing protocol, so that S4, S5 and S8 can give verdicts.
5. **H4** and **H5**: issue #139 (H1 is done).
6. Beside them, in sessions of their own: **H2**, **S13**, **C6**, **C7**, **E1**, **E2**, **E5**, **R4**, **R5**, **D1**.

## Waiting for Lee

| Step | What is needed |
|---|---|
| H3 | Decide what happens to the evidence branches |
| M4 | Finish item 32's two build comparisons |
| S8 | Decide the wide-batch default |
| S12 | Apply the stop rule Lee picks |
| C4 | Choose the next move on regional repair |
| C9 | Decide the planner default |
| P1 | Prove the plugin edit loop in KiCad's window |
| W1 | Settle the current contract's open choices |
| W4 | Admit Lee's board corpus |
| V2 | Hand the verified tag to Lee |

Lee also disposes of items 11, 12 and 13 when S13, S9 and S10 report, and sets the bar for any board that cannot be shown completable (decision 33, step C10).

## The steps

### H · Keep the record true

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| H1 | **Reconcile the briefs with the 13 December merges**<br>Reconciled STATUS.md's header, merged list, open list, Lee-decision list and headline measurements to main at 25380761 (#112, #113, #134, #135, #140, #142, #143, #144, #145) with pc/0015 and krt-boards/0008, worded decision 28 as settled in AGENTS.md, asked Lee under Still needs Lee whether the temporary DRC exception for esp_prog, watchy and ulx3s can be removed now that krt-boards/0008 has zero new violations on all 21 boards, and added done status support to NEXT_STEPS.md, NEXT_STEPS.html and test_briefs.py. | none | — | — | done |
| H2 | **Point the dashboard at this roadmap**<br>tools/dev_dashboard.py reads the steps from docs/NEXT_50.html. Teach it the data block of docs/NEXT_STEPS.html, keep tests/python/test_dev_dashboard.py green, then mark NEXT_50 and RAW_SPEED as history. Exit: the dashboard shows these steps and their two kinds of edge. | none | — | H1 | open |
| H3 | **Decide what happens to the evidence branches**<br>#145 archived the 54 unmerged branches' 215 unique files under bench/sweeps/2026-12-13_unmerged-branches/ and preserved the 269 commits of the 51 shared-history branches in PR #145's head (354670e); those 51 remote branches have been deleted from origin. Three separate-root remote branches remain (feature/split-router, feature/track-pcb-routing, wip/items-1-2; their unique files are archived, their separate histories are not). Lee chooses: keep as they are, tag and delete, or delete. Exit: his choice applied and decision 8 closed. | decision 8 | — | — | waiting for Lee |
| H4 | **Finish the DSN limit tests and name the padstack in drill errors**<br>Issue #139, parts 2 and 3. Accept 2,147,483,647 nm and reject one nm more after unit conversion; test both cell saturation bounds and their neighbours in the ceil_to_cell tests. Put the padstack name in the out-of-range via drill error and test a file with two padstacks. Exit: the tests pass, the fuzz regression stays, no routing change. | issue 139 | — | — | open |
| H5 | **Bound clearance memory for large, valid rules**<br>Issue #139, part 1. build_stamp_tables() and the per-net track, neck and via disks of choose_grid() still allocate board-sized tables per class and net: about 432 MB for the stamp tables on a 1,000 by 1,000 grid. Bound both. Exit: bounded storage on a board with several large-clearance nets beside a small default class, equal clearance and history updates including spread_history() under --converge spread, and byte-identical sessions on all 29 boards. | issue 139 | — | — | open |

### M · Measure speed reliably

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| M1 | **Explain the Windows large-page refusal**<br>#134 found that Windows refused three of four nodes blocks with error 1450, so 66.6% of the bytes had large pages while every record since 22 November says --large-pages. Build the diagnostic that records allocation order, sizes and GetLastError() at the first refusal, validate it, and correlate the refusal with size, order and system commit (ticket steps 2, 3, 7 and 8). Exit: the cause, and either full backing requalified or the limit written down. | none | — | — | open |
| M2 | **Adopt one PC timing protocol**<br>Old S1. With ordinary pages in an exclusive slot, calibration noise was 0.73% (#134). On 25 November the same binary ran at two speed levels 1.28 times apart and the PC slept. Write one protocol into BENCHMARKS.md and AGENTS.md: page mode, slot, warm-up, pairs, power plan, and what a record's seconds may claim. Exit: a second block on video inside 5% (max minus min, over the median). | none | — | M1 | open |
| M3 | **Decide main-thread pinning**<br>#134: pinning the main thread to CPU 20 won 11 of 12 pairs, median saving 5.52%, on the asynchronous KR_PERSISTENT_RT build of video. Test one more core on each CCD, synchronous video, interf_u and coldfire (ticket steps 7 to 10). Exit: an opt-in launcher setting only where the gain repeats, checked on a separate day; otherwise normal scheduling stays, with the figures. | none | M2 | — | open |
| M4 | **Finish item 32's two build comparisons**<br>Old S2 and step 04. Repeat the clang-cl instruction-set comparison on all 29 boards and the norm() change on the 21 KRT boards, with #97's arms and hashes. Both wait for Lee's word on the PC slot. Exit: a verdict naming every board (a gain, no gain or not resolved), and item 32 closed. | 32 | M2 | — | waiting for Lee |
| M5 | **Profile the router as it is now**<br>Old S3, and now urgent. Between pc/0014 and pc/0015 (across #112) the demos' router time went from 179.6 s to 638.1 s: video 129.6 s to 561.6 s for 1.61 times the expansions, coldfire 38.0 s to 61.6 s for 0.61 times. The PC was in use, so these are records and not an A/B. Interleave d65d7b4 against 95482ad on video, coldfire, multichannel_mixer and glasgow_revC. Exit: CPU stacks, expansions and nanoseconds per expansion by phase, peak memory, and a ranked list of where the time goes. | 40 | — | M2 | open |

### S · Raw speed

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| S1 | **Cut the cost of the exact-copper rim check**<br>Proposed, if M5 confirms it. #112 checks a hit in a via's padded rim against the other net's exact copper, through a 16 by 16-cell index. Find what an expansion now pays for and remove what does not change the answer. Exit: identical sessions on all 29 boards, and the candidate sent to S4 with its counts. | 40 | M5 | — | open |
| S2 | **Cut repeated tree scans in route_connection**<br>Old S4. Count nodes visited and scratch bytes; try reusing the pad distance from the minimum-distance scan during selection, keeping the node order and the exact cut-off. Exit: an exact candidate for S4 only if it cuts repeated work on long trees and small nets. | none | M5 | — | open |
| S3 | **Cut radix-heap refill work**<br>Old S5. Count multi-entry refills, keys moved and low-heap falls; if finding a bucket minimum still costs time, track it on insertion. Replay identical key streams, equal keys and keys below the last pop included. Exit: an exact candidate for S4 only if the full pop order is the same and refill work falls. | none | M5 | — | open |
| S4 | **Qualify each exact candidate on all 29 boards**<br>Old S6. Each candidate alone on Lee's PC, at least three interleaved runs per arm, median and range per board. Keep it only with byte-identical sessions, identical expansions, zero new DRC, a gain outside the run ranges on a target board, a better sum and no resolved slowdown. Exit: a verdict per candidate naming all 29 boards. | none | M2 | S1, S2, S3, M4 | open |
| S5 | **Record --wide-batch on all 29 boards on current main**<br>Item 64's opt-in landed in #128 with StudyPC figures from before #112 and #113: video 3.77 times faster, all 29 boards 3.36 times, 81 more connections. Run the shipped option on main: both PC series, KiCad DRC on every board, sessions equal at 1, 8 and 32 threads. Exit: the two records and a per-board table against default routing. | 64 | M2 | — | open |
| S6 | **Run rip-up repair's attempts in parallel**<br>Item 64's second half. Between 75% and 100% of repair's time is single-net searches that fail and change nothing (about 51 s across 29 boards; the replay bound is 7.1 times). Run the attempts ahead and commit in the fixed order. Exit: byte-identical sessions across thread counts, zero new DRC, and the gain per board. | 64 | — | — | open |
| S7 | **Hold every routed floor under --wide-batch**<br>At #128, interf_u routed 194 of 200 with --wide-batch; default routing now gives 197. Find each connection the option loses on any board and recover it, or record it for Lee. Exit: no board below its default count, or a signed list of the trades. | 64 | S5 | — | open |
| S8 | **Decide the wide-batch default**<br>Lee decides whether --wide-batch becomes the default. The bars: video at least 3 times faster, the 29-board total faster, zero new DRC, the same session at every thread count and on every platform. Exit: baselines, golden hashes and both records updated in the pull request that changes the default, or the option stays opt-in with the reasons; item 64 closed either way. | 64 | S5, S6, S7 | — | waiting for Lee |
| S9 | **Judge item 12 at eight threads**<br>Item 12 asks for negotiation on video at least 5 times faster at 8 threads than at 1, expansions within 10% of the sequential run, and no fewer routed. Five conflict-colouring candidates and the whole-domain corridor missed it; wide-batch waves reported 5.46 times at 24 threads. Measure at 8. Exit: item 12 met, or its bar restated by Lee, or closed with the figures. | 12 | S5 | — | open |
| S10 | **Judge item 13 with batched late phases**<br>Item 13 asks for endgame, repair and clean-up together at least 3 times faster at 8 threads on coldfire and video. The second chance batches (4.40 times at 24 threads), repair follows in S6, and the endgame stays sequential because 94.9% of it on video is accepted single-pass searches. Exit: the combined figure at 1 and 8 threads, and item 13 closed met or short. | 13 | S5, S6 | — | open |
| S11 | **Price the negotiation tail**<br>After #112 negotiation on video runs 38 passes where it ran 15, and the last nine connections cost about 480 million expansions; a cap of 15 passes still gained 68 connections for less work than the old main. Draw connections against expansions, pass by pass, on video and coldfire. Exit: the curve, and a stop rule by marginal yield for Lee to price under decision 32. It is a stop rule and not a new convergence schedule, which item 28 ruled out. | 39, 40 | M5 | — | open |
| S12 | **Apply the stop rule Lee picks**<br>Output changes, so it lands alone with both records. Exit: video back inside the expansions Lee allows, every protected floor held, zero new DRC on all 29 boards, baselines updated. | 40 | S11 | — | waiting for Lee |
| S13 | **Re-measure --global-route on current main**<br>Old step 07. Global guidance cut video's expansions by 40.9% for five lost connections against the old main, and the selective-release trial missed three floors. The default has since moved (#112). Run default against guided on all eight demos. Exit: the table, and Lee's disposition of item 11: opt-in as it is, another bounded trial, or closed. | 11 | — | S12 | open |
| S14 | **Time two levels across the tiled inputs**<br>Old step 34. The 2, 4, 8 and 16 times tiled video inputs are pinned (#107). Time the existing two-level router on each on Lee's PC and read the multilevel sources. Exit: work, quality and time per size, and a crossover only where the table supports one. | 31 | S13, M2 | — | open |
| S15 | **Make the multilevel go or no-go call**<br>Old step 35. Only if the table warrants it, prototype a third level above the threshold. Exit: identical sessions below it and at least 25% less time on the largest board with nothing lost, or a recorded no-go with the threshold left unset. | 31 | S14 | — | open |

### C · Finish the demos

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| C1 | **Refresh the cause ledger for the 43 open demo connections**<br>pc/0015 leaves 34 open on video, 4 on coldfire, 3 on interf_u and 2 on StickHub. Run item 38's classifier on that record. Exit: one cause per open connection, the reverse-only class confirmed empty, and the count of connections with a clear path and no blocker. | 38, 41 | — | — | open |
| C2 | **Close item 40**<br>#112 merged with two bars missed and Lee's acceptance of both: interf_u at 197 of 200 and 61% more expansions on video. Left: self_check over video, and the diagnostic run after pull-tight so that it checks the copper the board ends with. Exit: both run and recorded, and the item marked done with the accepted trades. | 40 | C1 | S11 | open |
| C3 | **Close or re-scope item 39**<br>Old step 18. The shared-budget reserve of #106 missed its bars. If C1 still finds connections with a clear path left open, try one bounded budget for the starved phase; if it finds none, close the item with the counts. Exit: no demo with a no-blocker connection, or the cost per recovered connection for Lee. | 39 | C1 | — | open |
| C4 | **Choose the next move on regional repair**<br>Old step 25. Two bounded candidates rolled back every trial (#110), and barring locked nets in repair lost two connections on 29 boards (#132). Lee chooses: fund a third candidate that reconnects several outside trees, or close item 14 short with the remaining nets and their geometry. The bars are unchanged: interf_u 200/200 and StickHub 226/226. | 14 | C1 | — | waiting for Lee |
| C5 | **Repair an open connection inside a witnessed neighbourhood**<br>Try a small fixed set of legal approaches around the affected pads before a whole-net search, with frozen copper as an obstacle during the search. Check the width floor on every moved or inserted segment: Waffle's shove gained 19 connections on OrangeCrab and added 23 width errors. Exit: the native-verified StickHub repair, its blocked companion rejected, and both arms compared on all 29 boards. | 53 | C4, E3 | — | open |
| C6 | **Explain the via rise after #112 and finish item 16**<br>#113 cut the demos' vias from 1,190 to 1,049. pc/0015, with #112 on top, has 1,407: video 638 to 935 with 77 more connections, interf_u 72 to 88 with one fewer. First check that the two via passes still run on the copper the new negotiation leaves. Then pull-tight across junctions, parallel spacing, same-layer power daisy-chains, and the final-copper clean-up audit metrics defined in #144 (corners, stubs, vias in SMD pads, width changes, close-run length). Exit: the cause recorded, interf_u at or under 48 vias, demo vias at least 10% under the pre-#113 count, audit columns verified on synthetic boards, nothing lost. | 16 | — | — | open |
| C7 | **Re-measure the escape planner on both suites**<br>The planner gate now holds coldfire at 534 of 534 with --escape-planner, which was the hardest bar for the default. Item 29's via cost (38.3% more) predates #113 and #112, and its record added violations on OrangeCrab and ulx3s that the pad fixes have since addressed. Exit: on and off on all 29 boards on current main, with vias, video's time and DRC. | 15, 29 | — | — | open |
| C8 | **Improve access to fine-pitch pads**<br>Old step 27. Use the pad map that C1 and C7 leave on coldfire and video. Compare legal escapes, unused vias and later layer changes; remove or revise a fanout only if connectivity survives. Exit: per-pad results with the planner on and off, and any change through the ordinary gates. | 15 | C1, C7 | R4 | open |
| C9 | **Decide the planner default**<br>Old step 28; decision 4 is Lee's. Promote only with coldfire 534/534, video no slower, no more than 15% extra vias across the demos and clean DRC on all 29 boards; then pursue video 1458/1458. Exit: the default changed with its records, or opt-in kept with the missed bars. | 15 | C7, C8 | C6 | waiting for Lee |
| C10 | **Account for every remaining demo gap**<br>Old step 29. At default settings compare KiCad's opens with the ledger. For each one left, add a reproducing fixture and a fix, or give the physical evidence and the board-specific bar Lee must set (decision 33). Exit: every open connection on the eight demos accounted for. | 41 | C2, C3, C4, C9 | C5 | open |
| C11 | **Raise the proven floors and re-run the full gate**<br>Old step 30. Set BASELINES and FULL_BASELINES from the new PC record: the targets are 200/200, 226/226, 160/160, 534/534 and 1458/1458, or the alternates Lee accepts. Exit: a green full gate on the result, and item 41 done. | 41 | C10 | — | open |

### K · KRT boards

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| K1 | **Classify the 1,045 open connections on the KRT boards**<br>The KRT suite is at 3,643 of 4,688 with zero new DRC, and its gap is 24 times the demos': haasoscope 286 open, OrangeCrab 214, ulx3s 214, glasgow_revC 110, rp2350 79, watchy 35. No ledger says why. Extend item 38's classifier to this suite and separate nets a stripped pour or plane used to carry, pad access, congestion, and runs the cap cut short. Exit: a cause table per board in the krt-boards record. | proposed | — | — | open |
| K2 | **Fix the leading KRT causes, one pull request per cause**<br>Take the causes in the order of connections they hold. Each fix is reduced to a small board first, changes output, and lands alone with both records. Exit: per cause, connections recovered on every affected board with zero new DRC, and the demos unmoved or better. | proposed | K1 | — | open |
| K3 | **Turn KRT parity into costed plan items**<br>Old step 38. Scope the features of docs/KRT_PARITY.md as plan items, native board I/O first; map pairs, matching, via spans, rules, pours, bus guidance and audits to representative boards. Ask Lee whether any of TopoR's 15 gaps becomes an item. Exit: numbered items in PLAN.md with their done-when. | decision K4 | K1 | S8, C11 | open |

### E · Evidence tools

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| E1 | **Score whole nets and independent pad connections**<br>Replay saved boards with fixed pad identities and two denominators: DRC-clean complete nets and independent clean connections. Count a missing or timed-out session against both. Exit: every score reconciled with KiCad's pad groups on the 29 boards, with false accepts and false refusals published. | 50 | — | — | open |
| E2 | **Resume interrupted paired benchmark runs**<br>Checkpoint each board and arm atomically, keyed on board, rules, DSN, executable, options, worker count and KiCad build. Exit: an interrupted run restarted gives the same ledger and sessions as an uninterrupted one; a changed rule invalidates the pair; timing and determinism trials always run fresh. | 51 | — | — | open |
| E3 | **Explain changed connectivity at the affected pads**<br>Report split and joined pad groups by net, layer and place, and link each to the first differing pass and blocker when the trace supports it. Exit: gains and losses both recovered on a comparison with equal totals, with a proved blocker told apart from an unobserved cause. | 52 | E1 | — | open |
| E4 | **Test on a held-out native KiCad corpus**<br>Choose licensed boards by density, layer count and pad access, kept apart from the boards used for tuning and from both suites. Exit: sources, checksums, rules and exclusions published; whole-board and partial scores reproduced on frozen placements; the two existing gates unchanged. | 54 | E1 | — | open |
| E5 | **Complete the TraceMaker comparison on the demos**<br>#131 added TraceMaker to both suites. In the first benchmark on main the KRT job passed and the demos runner received a shutdown signal while routing. Exit: a finished demos table for every router on a later run of main; if the shutdown repeats, the cause and a split of the job. | none | — | E2 | open |

### R · Research screens

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| R1 | **Replay: choose among earlier paths with a conflict graph**<br>From docs/PCB_ROUTING_SPEED_RESEARCH.md. Between 37% and 86% of a demo's expansions come after the first negotiation pass. Around one recurring conflict on video, save the distinct paths each net has already found, freeze the rest, and select one compatible set. Exit: connections restored, work to build and solve the graph, and searches avoided, against the original next passes. A screen: it decides only whether to build. | proposed | M5 | — | open |
| R2 | **Replay: long legal segments and free rectangles in hard windows**<br>Two arms on the same costly windows, one open and one congested. Line exploration: straight and 45-degree segments to the next obstacle or legal via site. Expansion rectangles: connected free rooms per layer with openings wide enough for the track. Charge construction, invalidation after a copper change, exact checks and fallback. Exit: decisions saved per window and the real batch sizes, with every path verified. | proposed | M5 | — | open |
| R3 | **Run four cheap screens**<br>Each is a count on saved runs: a verified route copied between repeated channels; a flow cut that proves a pin bank has too few exits; a trunk kept only after checking it frees no contested exit; and repair of the nets linked by observed conflicts against a fixed rectangle at equal budget. Exit: the share of expansions each could remove, and which earn a prototype. | proposed | M5 | C4 | open |
| R4 | **Solve the legal pad-contact interval between samples**<br>From docs/GRIDLESS_ROUTING_RESEARCH.md. Off-grid pad access tries eight directions at eight distances. Place a legal contact between two samples, add an obstacle as the blocked control, and solve for the legal interval along the approach with the existing clearance check. Exit: the first case connects, the control is refused, and the fixture stays in the tests. | proposed | — | — | open |
| R5 | **Pin the via hole-spacing boundary in the verifier**<br>Two same-net through vias with 600 µm copper and 300 µm drills need 700 µm between centres for a 400 µm hole gap. Exit: on an empty board the verifier rejects 699 µm and accepts 700 and 701 µm, for two routed vias and for one fixed via. | proposed | — | — | open |
| R6 | **Test directional escape lanes and ordered bus fan-outs**<br>On a regular BGA or connector region, generate lanes with directional layers, explicit via sites and ordered exits, and ask also whether the exit order fits the next channel. Include an irregular control and a large backplane. Exit: escaped pads, inversions, vias, DRC, length and expansions against the planner on all 29 boards and both stress cases. | 55 | C9, E4 | — | open |
| R7 | **Go or no-go on a GPU filter for gridless candidates**<br>Item 19 closed as a no-go (#118, #133), so this starts only if R2 shows batches large enough to matter. Replay identical batches three ways: a CPU spatial index, GPU compute, and hardware ray queries. The filter must return every true blocker. Check Vulkan ray queries on the PC and Metal on Apple silicon. Exit: at least 3 times end to end on video with identical output, or the no-go stands. | 19 (closed) | R2, M2 | — | conditional |

### P · Plugin and harness

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| P1 | **Prove the plugin edit loop in KiCad's window**<br>Old step 05; the rehearsal on a public board merged in #94. On one of Lee's boards in the visible KiCad 10 editor: move a part, choose Re-route selected parts, time it to a reviewable board, undo once. Exit: under 10 seconds and one undo, recorded with the board and the edit; item 7 done. | 7 | — | — | waiting for Lee |
| P2 | **Preview a route in KiCad before applying it**<br>Show the proposed copper on a copy of the editor's board, with counts, KiCad's opens and DRC, and the joined and split pad groups from E3. Apply commits exactly the reviewed copper in one undo step after rechecking the live board. Exit: the fixture where one connection closes and another opens shows both; Discard keeps unsaved edits; an edit after the preview invalidates Apply. | 63 | E3 | — | open |
| P3 | **Answer why a selected pad is open**<br>From a pad selected in KiCad, show the attempted connection, the observed blocker and its place, and say when the report does not cover the pad. A second designer can open the same finding. Exit: two open pads of one net with different causes each get their own answer, and a stale board revision is detected. | 62 | E1, E3, P2, D1 | — | open |
| P4 | **Remove SWIG from the harness path**<br>Old step 36. Port export, import, DRC and scoring to the supported path. Exit: the gate and the full benchmark run with no import of pcbnew on KiCad 10 and on a current nightly, with KiCad 10 results identical to today's. | 18 | P1 | — | open |

### W · Power and current

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| W1 | **Settle the current contract's open choices**<br>The contract merged in #108. Lee agrees the operating cases, the width and via rules, trace against pour, and the filled-copper checks, and confirms the qualification criteria of #49. Exit: the choices written into docs/POWER_CURRENT.md. | 17 | — | — | waiting for Lee |
| W2 | **Estimate track width from current before routing**<br>#120 plans a width estimate for a uniform track carrying a known continuous current, and #137 a comparison with FieldCraft. Exit: independent conductor measurements that say where the estimate applies and how far it can underestimate. | 17 | W1 | — | open |
| W3 | **Choose copper from design current**<br>Old step 32. Width, via and pour decisions from supplied per-connection currents, with an explicit path for an unknown current. Exit: the per-connection report, and routes unchanged when no current is given. | 17 | W1, W2 | — | open |
| W4 | **Admit Lee's board corpus**<br>Old step 31. One private board has a trial record (#115). Lee supplies the rest, their rules, permission, and currents known from elsewhere. Exit: provenance and hashes recorded, each board round-tripped with zero new DRC, every gap mapped to an item. | 5 | — | — | waiting for Lee |
| W5 | **Verify power copper after refill on Lee's boards**<br>Old step 33. Refill in KiCad and check isolated pads, the narrowest routed copper, vias and pour bottlenecks against the given currents. Exit: zero new DRC, no connection narrower than its current needs, and item 17 done. | 17 | W3, W4 | — | open |

### D · Native I/O and pairs

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| D1 | **Carry pair and stackup intent through native KiCad I/O**<br>The first part of the .kicad_pcb reader and writer: P and N identities, endpoints, widths and gaps, stackup, reference layers and permitted transitions, with every other byte of the board preserved. Exit: native fixtures round-trip; a 0.15 mm pair preference against a 0.20 mm board minimum is resolved or refused with the reason; ordinary DSN and SES routing still works. | 56 | — | K3 | open |
| D2 | **Route coupled differential pairs and paired vias**<br>Route both legs together through escapes, bends and layer changes, and rip up both or neither. Compare the joint search with lead-and-follow on the same pair. Exit: native re-import shows the right pad groups, gap and connectivity with zero new DRC on positive and impossible fixtures; determinism and both suites hold. | 57 | D1 | — | open |
| D3 | **Report differential delay and signed skew**<br>A read-only inspector for one declared pair on existing copper: each leg's length, signed mismatch, the peak and its place, uncoupled runs, in versioned JSON. Exit: two opposite bends give near-zero final mismatch with the peak at the first bend; without a stackup it gives the same geometry and says why delay is missing. | 58 | D2 | — | open |
| D4 | **Validate meander geometries with offline field solutions**<br>Use the published geometry and four-port data; FieldCraft once it can run a driven PCB pair (0.9.1 cannot). Exit: the published ranking reproduced with its uncertainty before any cheap selection model is fitted. Solver work stays outside the search. | 59 | D1 | — | open |
| D5 | **Tune skew locally against impedance and area budgets**<br>Try no change, sparse local excursions and a broad trombone on the earlier leg. Exit: pairs inside budget untouched; the cases where sparse tuning meets the budget in less area shown; re-import, DRC, determinism and the 29 boards pass. | 60 | D3, D4 | — | open |

### V · Release

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| V1 | **Qualify the v0.2 release candidate**<br>Old step 39. Item 20's own dependencies (19, 21 and 26) are done. Build the six archives, install the packaged plugin on a clean Windows with KiCad 10, check the changelog, the bundled README and the version. Exit: a green full gate and a green release dry run at one commit, and the five KRT files with no stated licence reviewed before anything public. | 20 | H1, H4, P1 | S8, C11, P4 | open |
| V2 | **Hand the verified tag to Lee**<br>Old step 40. Give Lee the commit, both run links and the archive evidence. Lee tags v0.2.0. Exit: the tag and its assets recorded, and item 20 done. | 20 | V1 | — | waiting for Lee |

### T · Placement with thermals

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| T1 | **Round-trip placement without moving parts**<br>Decision 40 holds placement until the rest of the plan is finished. Extend D1's reader and writer to parts, groups and sheet paths. Exit: on all eight demos KiCad opens the output with unchanged DRC and unconnected counts, and --place off gives identical sessions. | 42 | D1 | V2, C11, W5, S15 | open |
| T2 | **Fetch and cache part data in the run**<br>Read both services' terms and limits first, then query pcbparts.dev and Zenode inside the run and record provenance. Exit: every demo's second run reproduces the first with zero calls; of 50 audited values, more than two wrong holds T3. | 43 | T1 | — | open |
| T3 | **Infer branch currents and part power**<br>Attach a derivation and an uncertainty to every inferred figure. Exit: compared with independent currents on at least three boards, every underestimate listed, and routes unchanged when the data is absent. | 44 | T2 | — | open |
| T4 | **Verify the thermal and DC solver**<br>Compare with closed-form solutions and an independent solver. Exit: at most 2% error on the finest grid and 0.1% heat imbalance, with every difference above 5% explained and all temperatures labelled simulated. | 45 | T1 | — | open |
| T5 | **Place parts with hard constraints**<br>Missing and all modes, scored by routing. Compare an analytical placer with a phased search of gaps (#122), and check block constraints before placing (#127). Exit: the mixer's 19 parts placed legally in missing mode; on eight synthetic cases at least 98% of the designer's routability and length within 15%. | 46 | T1 | — | open |
| T6 | **Test power and digital region weights**<br>Preview named blocks and regions in a deterministic SVG. Exit: inferred classes agree with independent labels on at least 90%; loop area, decoupling distance and routed count against uniform weights per board; uniform weights kept wherever the change fails. | 47 | T3, T5 | — | open |
| T7 | **Check thermal placement rankings**<br>Compare 20 candidate placements per board with the full solver. Exit: rank correlation at least 0.9, and the ordinary placer reproduced when every power is zero. | 48 | T3, T4, T5 | — | open |
| T8 | **Score placement alternatives by routing them**<br>Start with the LED matrix that has one open data connection: try each allowed orientation of one unlocked LED. Then compare block-guided with flat placement without reading the original coordinates. Exit: per placement, the moved parts, clean scores, vias, lengths and work, and the cases where the proxy ranks them wrongly. | 61 | T5, E1, E4 | — | open |
| T9 | **Close the place, route and solve loop**<br>Re-route placed parts, solve on the routed copper, and feed current and heat back through a bounded deterministic iteration. Exit: a change of copper thickness changes the required widths, and every accepted iteration keeps the hard constraints. | 49 | W5, T6, T7 | — | open |
| T10 | **Qualify the integrated workflow**<br>Run the mixer in missing mode and one power board with independent currents, against the designer and the placer without heat. Exit: clean DRC, current capacity checked by the solver, every temperature reported as simulated, and the limits recorded. | 49 | T9 | — | open |

## Where the earlier steps went

| Earlier step | Now |
|---|---|
| 50-step roadmap, 01 to 03, 08 to 17, 19, 21 | Complete on `main` before this review. |
| 04 · 05 · 06 · 07 | M4 · P1 · S9 · S13 |
| 18 · 20 | C3 · merged in #112, with C2 and S11 for what is left |
| 22, 23 · 24, 25 | S10 · C4, then C5 |
| 26 | Merged in #113; C6 for the rest of item 16 |
| 27 · 28 · 29 · 30 | C8 · C9 · C10 · C11 |
| 31 · 32 · 33 | W4 · W1 to W3 · W5 |
| 34 · 35 · 36 | S14 · S15 · P4 |
| 37 | Closed as a no-go (#118, #133). R7 is conditional on R2. |
| 38 · 39 · 40 | K3 · V1 · V2 |
| 41 | D1, extended by T1 |
| 42 to 50 | T1 to T7, T9 and T10 |
| Speed queue S1 · S2 · S3 | M2 · M4 · M5 |
| Speed queue S4 · S5 · S6 | S2 · S3 · S4 |

## Plan items and their steps

| Plan item | Steps | Plan item | Steps |
|---|---|---|---|
| 5 | W4 | 41 | C10, C11 |
| 7 | P1 | 42 to 49 | T1 to T7, T9, T10 |
| 11 | S13 | 50 · 51 · 52 | E1 · E2 · E3 |
| 12 | S9 | 53 · 54 · 55 | C5 · E4 · R6 |
| 13 | S10 | 56 to 60 | D1 to D5 |
| 14 | C4 | 61 | T8 |
| 15 | C7, C8, C9 | 62 · 63 | P3 · P2 |
| 16 | C6 | 64 | S5, S6, S7, S8 |
| 17 | W1, W2, W3, W5 | Issue #139 | H4, H5 |
| 18 | P4 | Decision 8 | H3 |
| 20 | V1, V2 | Decision K4 | K3 |
| 31 | S14, S15 | No item yet | K1, K2, R1 to R5, S1 |
| 32 | M4 | 39 | C3, S11 |
| 40 | C2, M5, S1, S11, S12 | 19 (closed) | R7 |

## Branches on 13 December

- **Deleted, because their tip is on `main` or inside the head of a merged pull request:** 123 local branches and six remote ones (`ci/coverage-parallel-tests`, `docs/physical-analogies-sources`, `evidence/pr104-full-gate-9b482fe`, `feature/dense-negotiation`, `feature/quality`, `test/segments-intersect-and-status`). Fourteen more merged local branches are checked out in worktrees and were left.
- **No branch earned a pull request.** The 36 `evidence/*` and nine `experiment/*` branches hold hosted-run scaffolding and rejected candidates whose findings are under `bench/sweeps`. `archive/item-30-integer-costs` and `wip/item-24-study-data` are archives kept on purpose. Seven are superseded: the four fixes of `item-7-ipc-plugin`'s last commit are on `main` in another form, `t3/gpu-accelerated-astar-research` (#129, closed) landed through #135, `item-34-large-pages` through #65, `feature/track-pcb-routing` through #23, and `docs/item12-archive-status`, `feature/split-router` and `wip/items-1-2` hold only status text and work that later pull requests replaced.
- **Two local branches were never pushed and stay local:** `item-5-mps-controller-trial` and its review, the first drafts of the private-board trial that #115 records.
- **Archived in #145 and cleaned up on `origin`:** #145 gathered the 215 unique files (7.0 MB) of all 54 unmerged remote branches under `bench/sweeps/2026-12-13_unmerged-branches/` and preserved the 269 commits of the 51 shared-history branches in PR #145's head (`354670e`). Those 51 remote branches have been deleted from `origin`. Three separate-root remote branches remain (`feature/split-router`, `feature/track-pcb-routing`, `wip/items-1-2`; their unique files are archived, their separate histories stay on the branches), and step H3 puts them to Lee.

Review scope: the repository at `25380761` (originally reviewed at `c419703` in #143; updated after #144, #145 and step H1), its records, every pull request and issue, and every branch. No router was run, no board was routed and nothing was timed for this review.
