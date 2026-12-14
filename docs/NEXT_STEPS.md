# HyperRoute: the next steps

[Open the dependency graph](NEXT_STEPS.html). Review of `main` at `33ab055b`, 14 December 2026 (first written at `c419703` in #143; updated after 34 pull requests #146–#182 merged across 13–14 December). This page is the queue of work. It replaces the [50-step roadmap](NEXT_50.md) and its speed queue (S1 to S6), which stay as history. The numbered plan, [PLAN.md](PLAN.md), still holds each item's reasons, tests and **Done when**: a step here names the plan item it serves. A step fits one pull request or one decision. Its letter is its lane and its number is a name, not an order.

## Where the project stands

Both suites were re-recorded on Lee's PC on 14 December in an exclusive slot under the Step M2 timing protocol (ordinary pages) after Step S1 (#181, `1.525×`), Step S3 (#180, `1.038×`), Step S6 (#146) and Step K2 Cause #1 (#168) merged to `main` (`33ab055b`). Two output-changing pull requests are open and 8/8 CI green (#164 Step C3, #157 Step C6).

| Suite | Measure | After #113 (`pc/0014`, `krt-boards/0007`) | After #112 (`pc/0015`, `krt-boards/0008`) | Current `main` (`pc/0016`, `krt-boards/0009`) |
|---|---|---:|---:|---:|
| 8 demos | Connected, by KiCad | 2,704 / 2,835 | 2,792 / 2,835 | 2,792 / 2,835 |
| | Vias | 1,049 | 1,407 | 1,407 |
| | Expansions | 987 M | 1,320 M | 1,320 M |
| | Router seconds | 179.6 | 638.1 | **397.1** |
| 21 KRT boards | Connected, by KiCad | 3,525 / 4,688 | 3,643 / 4,688 | **3,833 / 4,688** (`+190`) |
| | Vias | 1,269 | 1,464 | 1,669 |
| | Router seconds | 342.4 | 509.3 | 670.0 |
| All 29 | New DRC violations | 0 | 0 | **0** |

The `pc/0014` and `pc/0015` seconds were recorded while the PC was in use; `pc/0016` and `krt-boards/0009` are exclusive-slot ordinary-page records under Step M2 (single-run record seconds; see Step S4 #182 for the 424-run interleaved A/B qualification of S1 `1.525×` and S3 `1.038×`).

- **Open on the demos, 43:** video 34, coldfire 4, interf_u 3, StickHub 2 (PR #164 Step C3 closes 6 more; PR #157 Step C6 cuts 134 demo vias). The other four demos are complete. With `--escape-planner` the gate holds coldfire at 534 of 534.
- **Open on the KRT boards, 855 (down from 1,045 after K2 Cause #1 #168):** `boxed-in` fell from 666 to 247 across all 6 affected boards (`ulx3s` `+74`, `haasoscope_pro_max_test` `+61`, `glasgow_revC` `+42`, `orangecrab_ext_pll` `+9`, `rp2350` `+3`, `watchy` `+1`). Nine boards are complete.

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

**34 of 77 steps are done** (entire **E** and **D** lanes complete; **H1/H2/H4/H5**, **M1/M2/M5**, **S1–S4/S6/S11**, **C1/C2**, **K1/K3**, **R1–R5**, **P2/P3** merged), **3 are in progress** (**C3** PR #164, **C6** PR #157, **K2** Cause #1 #168 merged / remaining causes ahead), and **4 non-Lee steps are ready now** in the exclusive PC slot:

1. **Finish landing C3 (#164) and C6 (#157)** one at a time with their exclusive PC records.
2. **M3**: main-thread / CCD pinning on Ryzen 9 9950X3D2 (directly motivated by the `~1.3×` dual-CCD shift seen in Step S4).
3. **S5** (then **S7**, **S9**, **S10**): record `--wide-batch` (now with parallel rip-up repair #146 + S1 + S3) across all 29 boards and judge items 12, 13 and 64.
4. **C7** (then **C8**) and **S13** (then **S14**): re-measure `--escape-planner` and `--global-route` on current `main`, plus remaining **K2** causes (`no-terminal` 202 opens, `fine-pitch`).
5. **Unblocked for Lee right now (7 of 10 waiting-for-Lee steps):** **S12** (Decision 32 stop rule from S11+M5's pricing menu), **C4** (regional repair next move), **H3** (3 separate-root branches), **M4** (item 32 build repeats), **P1** (KiCad GUI edit loop), **W1** (power/current contract), and **W4** (Lee's private boards).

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
| H2 | **Point the dashboard at this roadmap**<br>Merged in #156 (e888f58a): tools/dev_dashboard.py now reads docs/NEXT_STEPS.html directly with both edge types; NEXT_50 and RAW_SPEED marked as history. | none | — | H1 | done |
| H3 | **Decide what happens to the evidence branches**<br>#145 archived the 54 unmerged branches' 215 unique files under bench/sweeps/2026-12-13_unmerged-branches/ and preserved the 269 commits of the 51 shared-history branches in PR #145's head (354670e); those 51 remote branches have been deleted from origin. Three separate-root remote branches remain (feature/split-router, feature/track-pcb-routing, wip/items-1-2; their unique files are archived, their separate histories are not). Lee chooses: keep as they are, tag and delete, or delete. Exit: his choice applied and decision 8 closed. | decision 8 | — | — | waiting for Lee |
| H4 | **Finish the DSN limit tests and name the padstack in drill errors**<br>Merged in #149 (0eb2fa10): exact 2,147,483,647 nm limit and ceil_to_cell saturation tests, plus offending padstack name and line in via drill errors (issue #139 parts 2–3). | issue 139 | — | — | done |
| H5 | **Bound clearance memory for large, valid rules**<br>Merged in #152 (182ad80f): bounded O(min(r, ny)) DiskSpans and stamp tables (432 MB to 159 KB on 1,000x1,000), byte-identical on all 29 boards (issue #139 part 1). | issue 139 | — | — | done |

### M · Measure speed reliably

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| M1 | **Explain the Windows large-page refusal**<br>Merged in #165 (14dee0d3): structured large-page allocation diagnostic with first_refusal and OS memory snapshots; traced Windows error 1450 to 2 MiB physical-frame fragmentation under high commit bursts. | none | — | — | done |
| M2 | **Adopt one PC timing protocol**<br>Merged in #174 (a8a4548a): unified PC timing protocol adopted in AGENTS.md and docs/BENCHMARKS.md; validated on exclusive-slot video at 0.366% spread across 5 ordinary-page runs (<= 5% exit bar). | none | — | M1 | done |
| M3 | **Decide main-thread pinning**<br>#134: pinning the main thread to CPU 20 won 11 of 12 pairs, median saving 5.52%, on the asynchronous KR_PERSISTENT_RT build of video. Test one more core on each CCD, synchronous video, interf_u and coldfire (ticket steps 7 to 10). Exit: an opt-in launcher setting only where the gain repeats, checked on a separate day; otherwise normal scheduling stays, with the figures. | none | M2 | — | open |
| M4 | **Finish item 32's two build comparisons**<br>Old S2 and step 04. Repeat the clang-cl instruction-set comparison on all 29 boards and the norm() change on the 21 KRT boards, with #97's arms and hashes. Both wait for Lee's word on the PC slot. Exit: a verdict naming every board (a gain, no gain or not resolved), and item 32 closed. | 32 | M2 | — | waiting for Lee |
| M5 | **Profile the router as it is now**<br>Merged in #175 (26086991): interleaved quiet-PC profile of d65d7b4 vs 95482ad and main on 4 boards; proved #112 exact-copper rim and diagonal checks were 41.17% of active CPU (~93% of ns/exp slowdown), RadixHeap 9.69%, route_connection tree scans 1.63%, and translated Step S11 tail cuts into PC seconds. | 40 | — | M2 | done |

### S · Raw speed

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| S1 | **Cut the cost of the exact-copper rim check**<br>Merged in #181 (47c3bcb8): board-wide 8x8 exact-copper spatial index, L1 bitmaps, exact-integer squared-distance bounds and scalar min/max in geometry.cpp; qualified KEEP in S4 (#182) at 1.525x (-34.42%) across all 29 boards with 29/29 SHA-256 identity and 0 slowdowns. | 40 | M5 | — | done |
| S2 | **Cut repeated tree scans in route_connection**<br>Completed and evaluated in S4 (#182, candidate PR #179 closed): cut dist_to_pad by 92.4% with 29/29 SHA-256 identity, but rejected under S4 Criterion 6 due to a resolved +3.89% slowdown on video (branch step-s2-tree-scans retained for reference). | none | M5 | — | done |
| S3 | **Cut radix-heap refill work**<br>Merged in #180 (e9972f19): base-16 monotone RadixHeap with inline per-bucket minimum tracking (-100% min-scan, -42.3% multi refills, -44.4% keys moved); qualified KEEP in S4 (#182) at 1.038x (-3.62%) across all 29 boards with 29/29 SHA-256 identity and 0 slowdowns. | none | M5 | — | done |
| S4 | **Qualify each exact candidate on all 29 boards**<br>Merged in #182 (de30bff3): 424 exclusive-slot timed runs across all 29 boards under the M2 protocol with 29/29 SHA-256 + expansion identity and 0 new KiCad 10.0.8 DRC — KEEP S1 (#181, 1.525x), KEEP S3 (#180, 1.038x), REJECT S2 (#179, +3.89% video slowdown). | none | M2 | S1, S2, S3, M4 | done |
| S5 | **Record --wide-batch on all 29 boards on current main**<br>Item 64's opt-in landed in #128 with StudyPC figures from before #112 and #113: video 3.77 times faster, all 29 boards 3.36 times, 81 more connections. Run the shipped option on main: both PC series, KiCad DRC on every board, sessions equal at 1, 8 and 32 threads. Exit: the two records and a per-board table against default routing. | 64 | M2 | — | open |
| S6 | **Run rip-up repair's attempts in parallel**<br>Merged in #146 (b63bff81): parallel rip-up repair under --wide-batch with per-worker sparse RepairOverlay, deterministic fixed-order commit across 1t/4t/8t, and byte-identical default routing; 29-board --wide-batch timing follows in S5/S10. | 64 | — | — | done |
| S7 | **Hold every routed floor under --wide-batch**<br>At #128, interf_u routed 194 of 200 with --wide-batch; default routing now gives 197. Find each connection the option loses on any board and recover it, or record it for Lee. Exit: no board below its default count, or a signed list of the trades. | 64 | S5 | — | open |
| S8 | **Decide the wide-batch default**<br>Lee decides whether --wide-batch becomes the default. The bars: video at least 3 times faster, the 29-board total faster, zero new DRC, the same session at every thread count and on every platform. Exit: baselines, golden hashes and both records updated in the pull request that changes the default, or the option stays opt-in with the reasons; item 64 closed either way. | 64 | S5, S6, S7 | — | waiting for Lee |
| S9 | **Judge item 12 at eight threads**<br>Item 12 asks for negotiation on video at least 5 times faster at 8 threads than at 1, expansions within 10% of the sequential run, and no fewer routed. Five conflict-colouring candidates and the whole-domain corridor missed it; wide-batch waves reported 5.46 times at 24 threads. Measure at 8. Exit: item 12 met, or its bar restated by Lee, or closed with the figures. | 12 | S5 | — | open |
| S10 | **Judge item 13 with batched late phases**<br>Item 13 asks for endgame, repair and clean-up together at least 3 times faster at 8 threads on coldfire and video. The second chance batches (4.40 times at 24 threads), repair follows in S6, and the endgame stays sequential because 94.9% of it on video is accepted single-pass searches. Exit: the combined figure at 1 and 8 threads, and item 13 closed met or short. | 13 | S5, S6 | — | open |
| S11 | **Price the negotiation tail**<br>Merged in #171 (5785ea15): tools/tail_pricing.py marginal-yield curves and Decision 32 stop-rule menu on video and coldfire; M5 (#175) translated M=40M (0 lost) to 384.1 s (-28.0%) and M=20M (-2 lost) to 324.0 s (-39.3%) for Lee to pick in S12. | 39, 40 | M5 | — | done |
| S12 | **Apply the stop rule Lee picks**<br>Output changes, so it lands alone with both records. Exit: video back inside the expansions Lee allows, every protected floor held, zero new DRC on all 29 boards, baselines updated. | 40 | S11 | — | waiting for Lee |
| S13 | **Re-measure --global-route on current main**<br>Old step 07. Global guidance cut video's expansions by 40.9% for five lost connections against the old main, and the selective-release trial missed three floors. The default has since moved (#112). Run default against guided on all eight demos. Exit: the table, and Lee's disposition of item 11: opt-in as it is, another bounded trial, or closed. | 11 | — | S12 | open |
| S14 | **Time two levels across the tiled inputs**<br>Old step 34. The 2, 4, 8 and 16 times tiled video inputs are pinned (#107). Time the existing two-level router on each on Lee's PC and read the multilevel sources. Exit: work, quality and time per size, and a crossover only where the table supports one. | 31 | S13, M2 | — | open |
| S15 | **Make the multilevel go or no-go call**<br>Old step 35. Only if the table warrants it, prototype a third level above the threshold. Exit: identical sessions below it and at least 25% less time on the largest board with nothing lost, or a recorded no-go with the threshold left unset. | 31 | S14 | — | open |

### C · Finish the demos

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| C1 | **Refresh the cause ledger for the 43 open demo connections**<br>Merged in #147 (ce3f3a72): refreshed cause ledger for all 43 open demo connections on pc/0015; reverse-only class confirmed empty. | 38, 41 | — | — | done |
| C2 | **Close item 40**<br>Merged in #161 (30798399): closed plan item 40 with post-pull-tight --explain-unrouted and 8-demo self_check (including video) with 0 failures. | 40 | C1 | S11 | done |
| C3 | **Close or re-scope item 39**<br>In progress (PR #164 ready, 8/8 CI green, running exclusive-slot pc/0017 + krt-boards/0010): clean-component retention and bounded starved clear-path recovery (+17 connections: +6 demos, +11 KRT, 0 new DRC). | 39 | C1 | — | in progress |
| C4 | **Choose the next move on regional repair**<br>Old step 25. Two bounded candidates rolled back every trial (#110), and barring locked nets in repair lost two connections on 29 boards (#132). Lee chooses: fund a third candidate that reconnects several outside trees, or close item 14 short with the remaining nets and their geometry. The bars are unchanged: interf_u 200/200 and StickHub 226/226. | 14 | C1 | — | waiting for Lee |
| C5 | **Repair an open connection inside a witnessed neighbourhood**<br>Try a small fixed set of legal approaches around the affected pads before a whole-net search, with frozen copper as an obstacle during the search. Check the width floor on every moved or inserted segment: Waffle's shove gained 19 connections on OrangeCrab and added 23 width errors. Exit: the native-verified StickHub repair, its blocked companion rejected, and both arms compared on all 29 boards. | 53 | C4, E3 | — | open |
| C6 | **Explain the via rise after #112 and finish item 16**<br>In progress (PR #157 ready, 8/8 CI green, queued after #164 for exclusive PC records): explained #112 +358 via rise, cut 265 vias across all 29 boards (-9.52% demos, -8.95% KRT, interf_u 88->66) with 0 lost connections, 0 new DRC, 4-stage pull-tight and #144 copper audit. | 16 | — | — | in progress |
| C7 | **Re-measure the escape planner on both suites**<br>The planner gate now holds coldfire at 534 of 534 with --escape-planner, which was the hardest bar for the default. Item 29's via cost (38.3% more) predates #113 and #112, and its record added violations on OrangeCrab and ulx3s that the pad fixes have since addressed. Exit: on and off on all 29 boards on current main, with vias, video's time and DRC. | 15, 29 | — | — | open |
| C8 | **Improve access to fine-pitch pads**<br>Old step 27. Use the pad map that C1 and C7 leave on coldfire and video. Compare legal escapes, unused vias and later layer changes; remove or revise a fanout only if connectivity survives. Exit: per-pad results with the planner on and off, and any change through the ordinary gates. | 15 | C1, C7 | R4 | open |
| C9 | **Decide the planner default**<br>Old step 28; decision 4 is Lee's. Promote only with coldfire 534/534, video no slower, no more than 15% extra vias across the demos and clean DRC on all 29 boards; then pursue video 1458/1458. Exit: the default changed with its records, or opt-in kept with the missed bars. | 15 | C7, C8 | C6 | waiting for Lee |
| C10 | **Account for every remaining demo gap**<br>Old step 29. At default settings compare KiCad's opens with the ledger. For each one left, add a reproducing fixture and a fix, or give the physical evidence and the board-specific bar Lee must set (decision 33). Exit: every open connection on the eight demos accounted for. | 41 | C2, C3, C4, C9 | C5 | open |
| C11 | **Raise the proven floors and re-run the full gate**<br>Old step 30. Set BASELINES and FULL_BASELINES from the new PC record: the targets are 200/200, 226/226, 160/160, 534/534 and 1458/1458, or the alternates Lee accepts. Exit: a green full gate on the result, and item 41 done. | 41 | C10 | — | open |

### K · KRT boards

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| K1 | **Classify the 1,045 open connections on the KRT boards**<br>Merged in #154 (e03d5fbd): extended tools/gap_report.py to classify all 1,045 open KRT connections on krt-boards/0008 (666 boxed-in, 202 no-terminal, 80 fine-pitch, 68 congestion, 29 no-blocker, 0 indeterminate). | proposed | — | — | done |
| K2 | **Fix the leading KRT causes, one pull request per cause**<br>In progress: Cause #1 (boxed-in SMD/BGA pad access) merged in #168 (33ab055b) with pc/0016 (397.1 s demos) and krt-boards/0009 (3,833/4,688, +190 KRT routed, boxed-in 666->247, 0 new DRC). Remaining KRT causes (no-terminal 202, fine-pitch, congestion) follow one PR per cause. | proposed | K1 | — | in progress |
| K3 | **Turn KRT parity into costed plan items**<br>Merged in #169 (60767182): turned docs/KRT_PARITY.md into costed plan items 65–72 (Phase N) grounded in K1 and cross-checked TopoR 15 gaps in decision 41. | decision K4 | K1 | S8, C11 | done |

### E · Evidence tools

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| E1 | **Score whole nets and independent pad connections**<br>Merged in #151 (a1451a8a, plan item 50): tools/connectivity_score.py with fixed physical pad identities, separate net/pad denominators, and 29/29 exact KiCad reconciliation. | 50 | — | — | done |
| E2 | **Resume interrupted paired benchmark runs**<br>Merged in #153 (a2eb4604, plan item 51): tools/paired_bench.py atomic checkpoint/resume keyed on board, rules, DSN, binary, options, workers and KiCad build. | 51 | — | — | done |
| E3 | **Explain changed connectivity at the affected pads**<br>Merged in #159 (fa83d77b, plan item 52): tools/connectivity_diff.py reporting split and joined native pad groups by net, layer and location with 3-way trace evidence. | 52 | E1 | — | done |
| E4 | **Test on a held-out native KiCad corpus**<br>Merged in #160 (93732259, plan item 54): tools/heldout_corpus.py and 17-board stratified held-out native KiCad corpus under bench/corpus/heldout/ with 0 new DRC. | 54 | E1 | — | done |
| E5 | **Complete the TraceMaker comparison on the demos**<br>Merged in #167 (9891e0b8): diagnosed hosted OOM on video across 6 runs and split TraceMaker demos job in .github/workflows/benchmark.yml into 3 parallel shards with cgroup memory guard. | none | — | E2 | done |

### R · Research screens

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| R1 | **Replay: choose among earlier paths with a conflict graph**<br>Merged in #177 (4b613ad7): tools/conflict_graph_replay.py verified 100% clearance parity across 13 checkpoints on video and StickHub; NO-GO (0/21 video and 0/13 StickHub clusters resolved due to single coupled conflict web and frozen-board drift). | proposed | M5 | — | done |
| R2 | **Replay: long legal segments and free rectangles in hard windows**<br>Merged in #176 (1e349e14): tools/gridless_window_replay.py across 9 real video and coldfire windows (27/27 verified paths); Line Exploration and Expansion Rectangles do not beat Grid A* when full work is charged, and per-decision batches (7–11, wave median 20–104) confirm R7 GPU filter remains NO-GO. | proposed | M5 | — | done |
| R3 | **Run four cheap screens**<br>Merged in #178 (14817dfb): tools/cheap_screens.py across 16 saved boards (2.65B exp) — Screen 3 contested-exit trunk check (13.30% demos) earns a prototype; Screen 4 conflict-linked repair holds (conditional C4); Screen 2 pin-bank flow cut holds (0 FP); Screen 1 channel copy is no-go. | proposed | M5 | C4 | done |
| R4 | **Solve the legal pad-contact interval between samples**<br>Merged in #166 (7914bbbd): exact geometric pad-contact interval solver fallback in plan_graphic_access() with permanent Catch2 regression fixtures and 0 new DRC. | proposed | — | — | done |
| R5 | **Pin the via hole-spacing boundary in the verifier**<br>Merged in #155 (6ff701da): pinned the 699/700/701 um same-net via hole-spacing boundary in tests/test_router.cpp for routed-routed and routed-fixed vias. | proposed | — | — | done |
| R6 | **Test directional escape lanes and ordered bus fan-outs**<br>On a regular BGA or connector region, generate lanes with directional layers, explicit via sites and ordered exits, and ask also whether the exit order fits the next channel. Include an irregular control and a large backplane. Exit: escaped pads, inversions, vias, DRC, length and expansions against the planner on all 29 boards and both stress cases. | 55 | C9, E4 | — | open |
| R7 | **Go or no-go on a GPU filter for gridless candidates**<br>Item 19 closed as a no-go (#118, #133), and R2 (#176) confirmed per-decision batches of 7–11 (wave median 20–104) — no-go stands unless lockstep multi-net batches >= 2,048 arise on large multi-thousand-net boards. | 19 (closed) | R2, M2 | — | conditional |

### P · Plugin and harness

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| P1 | **Prove the plugin edit loop in KiCad's window**<br>Old step 05; the rehearsal on a public board merged in #94. On one of Lee's boards in the visible KiCad 10 editor: move a part, choose Re-route selected parts, time it to a reviewable board, undo once. Exit: under 10 seconds and one undo, recorded with the board and the edit; item 7 done. | 7 | — | — | waiting for Lee |
| P2 | **Preview a route in KiCad before applying it**<br>Merged in #162 (e12416c5, plan item 63): kicad_plugin/hyperroute_ipc/route_preview.py copy-based KiCad preview with zone refill, DRC and pad-group diff, Apply stale-board guard and single undo. | 63 | E3 | — | done |
| P3 | **Answer why a selected pad is open**<br>Merged in #172 (508446d4, plan item 62): kicad_plugin/hyperroute_ipc/pad_explain.py selected-pad explanations, path-free shareable findings, stale-revision detection and tools/board_fact_verify.py. | 62 | E1, E3, P2, D1 | — | done |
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
| D1 | **Carry pair and stackup intent through native KiCad I/O**<br>Merged in #150 (cca51065, plan item 56): lossless native .kicad_pcb/.kicad_pro/.kicad_dru reader/writer carrying pair intent, stackup, reference layers and rule-floor checks. | 56 | — | K3 | done |
| D2 | **Route coupled differential pairs and paired vias**<br>Merged in #158 (3431770a, plan item 57): native coupled differential-pair and paired-via router (Joint and LeadAndFollow) with atomic pair rip-up and 0 new KiCad DRC. | 57 | D1 | — | done |
| D3 | **Report differential delay and signed skew**<br>Merged in #170 (96271a92, plan item 58): read-only differential delay, signed skew, impedance and return-via inspector (--inspect-diff-pair) with estimated vs calibrated separation. | 58 | D2 | — | done |
| D4 | **Validate meander geometries with offline field solutions**<br>Merged in #163 (033a9a8c, plan item 59): tools/meander_validation.py offline 4-port S-parameter validator across 30 Copperhead .s4p files + independent stackup with Roache GCI uncertainty. | 59 | D1 | — | done |
| D5 | **Tune skew locally against impedance and area budgets**<br>Merged in #173 (1342d1ca, plan item 60): deterministic local differential-pair skew tuner grounded in D3/D4 with in-budget guard, locked-span cleanup preservation and 0 new KiCad DRC. | 60 | D3, D4 | — | done |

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
