# HyperRoute: the next steps

[Open the dependency graph](NEXT_STEPS.html). Review of `main` at `c818e5cb`, 14 December 2026 (first written at `c419703` in #143; updated through #186 and open PR #187, adding the approved 6-stage `MC` · Multicore compute lane for plan items 73–78). This page is the queue of work. It replaces the [50-step roadmap](NEXT_50.md) and its speed queue (S1 to S6), which stay as history. The numbered plan, [PLAN.md](PLAN.md), still holds each item's reasons, tests and **Done when**: a step here names the plan item it serves. A step fits one pull request or one decision. Its prefix is its lane and its number is a name, not an order.

## Where the project stands

Both default-settings suites were re-recorded on Lee's PC on 14 December in an exclusive slot under the Step M2 timing protocol (ordinary pages) after Step C3 (#164, item 39) and Step C6 (#157, item 16) landed on `main`, followed by opt-in 29-board PC records for `--wide-batch` (#184 Step S5, `pc/0019` / `krt-boards/0012`) and `--escape-planner` (#186 Step C7, `pc/0020` / `krt-boards/0013`) and the Step M3 CCD1 pinning sweep + `--pin-main-cpu` launcher (#185). PR #187 (`dafcb29c`, Steps S9/S10/MC1) is open and ready.

| Suite | Measure | After #112 (`pc/0015`, `krt-boards/0008`) | After K2 #168 (`pc/0016`, `krt-boards/0009`) | Current `main` (`pc/0018`, `krt-boards/0011`) |
|---|---|---:|---:|---:|
| 8 demos | Connected, by KiCad | 2,792 / 2,835 | 2,792 / 2,835 | **2,798 / 2,835** (`+6`) |
| | Vias | 1,407 | 1,407 | **1,309** (`-98` vs `pc/0016`, `-114` vs `pc/0017`) |
| | Expansions | 1,320 M | 1,320 M | 1,333 M |
| | Router seconds | 638.1 | 397.1 | **324.1** |
| 21 KRT boards | Connected, by KiCad | 3,643 / 4,688 | 3,833 / 4,688 | **3,849 / 4,688** (`+16` vs `krt/0009`) |
| | Vias | 1,464 | 1,669 | **1,575** (`-159` vs `krt/0010`) |
| | Router seconds | 509.3 | 670.0 | **506.5** |
| All 29 | New DRC violations | 0 | 0 | **0** |

The `pc/0015` seconds were recorded while the PC was in use; `pc/0016`, `pc/0018`, `krt-boards/0009` and `krt-boards/0011` are exclusive-slot ordinary-page records under Step M2 (single-run record seconds; see Step S4 #182, Step S5 #184, Step M3 #185, Step C7 #186 and PR #187 for interleaved A/B timings).

- **Open on the demos, 37 (down from 43 after C3 #164):** `video` 29, `coldfire` 3, `interf_u` 3, `StickHub` 2 (and C6 #157 cut 114 demo vias vs `pc/0017` / 98 vs `pc/0016` with 4-stage `pull_tight` and `#144` copper audit). The other four demos are complete. With `--escape-planner`, `coldfire` reaches 534 of 534 (Step C7 #186).
- **Open on the KRT boards, 839 (down from 1,045 after K2 Cause #1 #168 and C3 #164):** `boxed-in` fell from 666 to 247, `fb_t2q_*` pre-smooth `no-blocker` fell from 29 to 0, and C6 #157 cut 159 KRT vias vs `krt-boards/0010` (`-273` combined across 29 boards). Nine boards are complete.

## What changed the plan

- **#112 bought 206 connections and the price is not yet measured.** The search and the conflict check now agree, which closed 88 connections on the demos and 118 on the KRT boards. The same records show 3.6 times the router seconds on the demos and 358 more vias. Lee accepted interf_u at 197 of 200 and the extra expansions on video. What an expansion now costs, and why the vias rose, are steps M5, S1 and C6.
- **The largest known speed gain is merged and switched off.** `--wide-batch` (item 64, #128) measured 3.36 times faster over 29 boards and 81 more connections before #112 and #113. It has no record on current `main`, loses connections on interf_u, and repair is not yet parallel. Steps S5 to S8 take it to a decision; S9 and S10 use it to judge items 12 and 13.
- **Timing on the PC has a known noise floor and a known defect.** The affinity study (#134) reached 0.73% calibration noise with ordinary pages, and found that Windows backed only 66.6% of the bytes with large pages. Steps M1 to M3.
- **Nothing says why 1,045 KRT connections are open.** The cause ledger covers the demos only. Step K1 extends it, and K2 fixes what it finds.
- **The planner's hardest bar is met.** Coldfire with `--escape-planner` is at 534 of 534. Steps C7 to C9 re-measure the rest and put the default to Lee.
- **The research notes of #135 give replay tests that need no new router.** Steps R1 to R5. Item 19 stays closed: R7 reopens a GPU question only if R2 produces batches large enough to matter.
- **Issue #139** holds three follow-ups to the DSN and grid fixes of #138. Steps H4 and H5.
- **#144 and #145 landed after the initial 13 December review.** #144 defined final-copper routing clean-up audit metrics (corners, stubs, vias in SMD pads, width changes and close-run length) in item 16 (step C6). #145 archived the 54 unmerged branches' 215 unique files under `bench/sweeps/2026-12-13_unmerged-branches/` and preserved the 269 commits of the 51 shared-history branches in PR #145's head (`354670e`), after which those 51 remote branches were deleted; three separate-root branches remain on `origin` for step H3.
- **Multicore Compute Utilization Plan (`MC1`–`MC6`, Plan items 73–78, approved by Lee 14 December 2026).** Step S5 (#184) and PR #187 (`S9`/`S10`/`MC1`) showed default `--max-scratch-mb 2048` caps `video` to 4 workers (uncapped `8w`/`16w` lifts `video` negotiation to `5.01×`/`5.86×` and total to `3.31×`/`3.50×`, but uses `6.2–10.4 GiB` commit and regresses at `32w`/`18.0 GiB`), while serial `layer-change reroute` takes `39%–41%` of `8t` time. The new `MC` lane stages `MC1`–`MC6` with quantitative kill criteria.

## How to read the graph

- **A solid arrow** is a need: the step uses the other's output or its verdict. **A dashed arrow** is an order of work that is proposed, not forced: the later step is better taken after the earlier one.
- **Done** means the step is complete and satisfies any step that needs it. **Ready** means that every need is met. **Waiting for Lee** means that the step is his decision, his boards or his PC's screen. **Conditional** means that it starts only if an earlier step's result asks for it.
- **One timing run at a time on Lee's PC.** Steps M1 to M5, S4, S5, S9, S10, S13, S14, MC1 to MC6 and C7 share that slot. Steps that change routes land one at a time, each with both records.
- **A step does not replace the gates.** Zero new DRC violations on every board, deterministic sessions, and the rest of [AGENTS.md](../AGENTS.md) hold for every one.

## Start here

**38 of 83 steps are done** (entire **E** and **D** lanes complete; **H1/H2/H4/H5**, **M1/M2/M5**, **S1–S6/S11**, **C1–C3/C6/C7**, **K1/K3**, **R1–R5**, **P2/P3** merged), **5 are in progress** (**M3** #185 steps 7–9 merged / step 10 separate-day check ahead; **S9**, **S10** and **MC1** in PR #187 `dafcb29c`; **K2** Cause #1 #168 merged / remaining causes ahead), and **5 non-placement steps are ready on needs** (**S7**, **C8**, **S13**, plus **MC4** [better after **MC3**] and **MC6** [better after **MC2**, **MC3**]; **T1** stays held by decision 40):

1. **Land PR #187 (`S9`/`S10`/`MC1`)** to unlock **MC2** (parallelize `39%–41%` serial `layer-change reroute` under `--wide-batch`) and **MC3** (`32×32` tile-paged worker A* scratch so `8–16` workers fit inside default `2 GiB`).
2. **S7**: fix `watchy`'s 6 `copper_edge_clearance` DRC violations and recover the 10 boards below default routed floor under `--wide-batch` (unblocks **S8** together with **MC2**).
3. **M3 step 10**: separate-day verification run of `tools/ab_bench.py --pin-main-cpu 20` to close **M3** (unblocks **MC5**).
4. **C8** (using Step C7's `pad_map.json` to fix selective fine-pitch access), **S13** (`--global-route` on current `main`), and remaining **K2** causes (`no-terminal` 202 opens, `fine-pitch`).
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
| M3 | **Decide main-thread pinning**<br>In progress (steps 7–9 merged in #185 db388ae7): 78-run balanced CCD1 pinning sweep won 14/15 rounds per core across interf_u, coldfire and video (+5.3% to +15.3%), cut coldfire spread 5.4x, and deployed opt-in tools/ab_bench.py --pin-main-cpu <N> (normal OS scheduling remains default). Remaining for exit (ticket step 10): one separate-day verification run with determinism and KiCad checks. | none | M2 | — | in progress |
| M4 | **Finish item 32's two build comparisons**<br>Old S2 and step 04. Repeat the clang-cl instruction-set comparison on all 29 boards and the norm() change on the 21 KRT boards, with #97's arms and hashes. Both wait for Lee's word on the PC slot. Exit: a verdict naming every board (a gain, no gain or not resolved), and item 32 closed. | 32 | M2 | — | waiting for Lee |
| M5 | **Profile the router as it is now**<br>Merged in #175 (26086991): interleaved quiet-PC profile of d65d7b4 vs 95482ad and main on 4 boards; proved #112 exact-copper rim and diagonal checks were 41.17% of active CPU (~93% of ns/exp slowdown), RadixHeap 9.69%, route_connection tree scans 1.63%, and translated Step S11 tail cuts into PC seconds. | 40 | — | M2 | done |

### S · Raw speed

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| S1 | **Cut the cost of the exact-copper rim check**<br>Merged in #181 (47c3bcb8): board-wide 8x8 exact-copper spatial index, L1 bitmaps, exact-integer squared-distance bounds and scalar min/max in geometry.cpp; qualified KEEP in S4 (#182) at 1.525x (-34.42%) across all 29 boards with 29/29 SHA-256 identity and 0 slowdowns. | 40 | M5 | — | done |
| S2 | **Cut repeated tree scans in route_connection**<br>Completed and evaluated in S4 (#182, candidate PR #179 closed): cut dist_to_pad by 92.4% with 29/29 SHA-256 identity, but rejected under S4 Criterion 6 due to a resolved +3.89% slowdown on video (branch step-s2-tree-scans retained for reference). | none | M5 | — | done |
| S3 | **Cut radix-heap refill work**<br>Merged in #180 (e9972f19): base-16 monotone RadixHeap with inline per-bucket minimum tracking (-100% min-scan, -42.3% multi refills, -44.4% keys moved); qualified KEEP in S4 (#182) at 1.038x (-3.62%) across all 29 boards with 29/29 SHA-256 identity and 0 slowdowns. | none | M5 | — | done |
| S4 | **Qualify each exact candidate on all 29 boards**<br>Merged in #182 (de30bff3): 424 exclusive-slot timed runs across all 29 boards under the M2 protocol with 29/29 SHA-256 + expansion identity and 0 new KiCad 10.0.8 DRC — KEEP S1 (#181, 1.525x), KEEP S3 (#180, 1.038x), REJECT S2 (#179, +3.89% video slowdown). | none | M2 | S1, S2, S3, M4 | done |
| S5 | **Record --wide-batch on all 29 boards on current main**<br>Merged in #184 (3ee6f87c): pc/0019 (2,780/2,835, 1,285 vias, 0 new DRC) and krt-boards/0012 (3,786/4,688, 1,525 vias, 6 new copper_edge_clearance DRC on watchy); 29/29 1t==8t==32t SHA-256 PASS; interleaved M2 A/B video 2.73x (139.05 s vs 379.85 s, capped at 4 workers by 2 GiB scratch), coldfire 1.31x, interf_u 1.19x; flagged watchy 6-DRC blocker and 10 boards below default routed floor for S7. | 64 | M2 | — | done |
| S6 | **Run rip-up repair's attempts in parallel**<br>Merged in #146 (b63bff81): parallel rip-up repair under --wide-batch with per-worker sparse RepairOverlay, deterministic fixed-order commit across 1t/4t/8t, and byte-identical default routing; 29-board --wide-batch timing follows in S5/S10. | 64 | — | — | done |
| S7 | **Hold every routed floor under --wide-batch**<br>Fixed board cutout edge-clearance enforcement in src/obstacles.cpp (0 new KiCad 10.0.8 DRC across all 29/29 boards under --wide-batch, down from 6 on watchy, and 0 on watchy under --escape-planner, down from 7; default routing bit-identical on BASELINES and test_golden). Raised --wide-batch default --max-iterations 14->20 with best-conflict-pass restoration in src/router_negotiate.cpp and chunked penalised second-chance waves with interference-filtered retries in src/router_endgame.cpp: recovered +33 connections vs S5 (6,599/7,523 vs 6,566; demos 2,792/2,835 +12 with 7/8 at or above default: StickHub 224 recovered, interf_u 198 +1, coldfire 533 +2, video 1,420 +10; KRT 3,807/4,688 +21: glasgow_revC +10, ulx3s +8, fb_t2q_pairs2 +6; -105 vias vs default), 1t==8t==16t SHA-256 PASS, and signed 9-board remaining trade list recorded in bench/sweeps/2026-12-14_s7-wide-batch-drc-floors/README.md for S8. | 64 | S5 | — | done |
| S8 | **Decide the wide-batch default**<br>Lee decides whether --wide-batch becomes the default. The bars: video at least 3 times faster, the 29-board total faster, zero new DRC, the same session at every thread count and on every platform. Exit: baselines, golden hashes and both records updated in the pull request that changes the default, or the option stays opt-in with the reasons; item 64 closed either way. | 64 | S5, S6, S7 | MC2 | waiting for Lee |
| S9 | **Judge item 12 at eight threads**<br>In progress (PR #187 open on dafcb29c): exclusive-PC pinned scaling on video shows default 2 GiB cap (4w) hits 3.43x negotiation (short), while uncapped 8w (--max-scratch-mb 24576) hits 5.01x (83.66->16.69 s, MET; 16w 5.86x) at -36.57% expansions (MET) and 1410/1458 routed (-19 vs pc/0018, owned by S7). | 12 | S5 | — | in progress |
| S10 | **Judge item 13 with batched late phases**<br>In progress (PR #187 open on dafcb29c): 8t vs 1t late phases fall short of the 3.0x bar on both boards under both definitions — pre-C6 late 1.66x coldfire / 2.43x video, full late 1.29x coldfire / 1.69x video — because serial Step C6 layer-change reroute takes 39%–41% of 8t router time (8.76 s coldfire, 28.42 s video; handed to MC2). | 13 | S5, S6 | — | in progress |
| S11 | **Price the negotiation tail**<br>Merged in #171 (5785ea15): tools/tail_pricing.py marginal-yield curves and Decision 32 stop-rule menu on video and coldfire; M5 (#175) translated M=40M (0 lost) to 384.1 s (-28.0%) and M=20M (-2 lost) to 324.0 s (-39.3%) for Lee to pick in S12. | 39, 40 | M5 | — | done |
| S12 | **Apply the stop rule Lee picks**<br>Output changes, so it lands alone with both records. Exit: video back inside the expansions Lee allows, every protected floor held, zero new DRC on all 29 boards, baselines updated. | 40 | S11 | — | waiting for Lee |
| S13 | **Re-measure --global-route on current main**<br>Old step 07. Global guidance cut video's expansions by 40.9% for five lost connections against the old main, and the selective-release trial missed three floors. The default has since moved (#112). Run default against guided on all eight demos. Exit: the table, and Lee's disposition of item 11: opt-in as it is, another bounded trial, or closed. | 11 | — | S12 | open |
| S14 | **Time two levels across the tiled inputs**<br>Old step 34. The 2, 4, 8 and 16 times tiled video inputs are pinned (#107). Time the existing two-level router on each on Lee's PC and read the multilevel sources. Exit: work, quality and time per size, and a crossover only where the table supports one. | 31 | S13, M2 | — | open |
| S15 | **Make the multilevel go or no-go call**<br>Old step 35. Only if the table warrants it, prototype a third level above the threshold. Exit: identical sessions below it and at least 25% less time on the largest board with nothing lost, or a recorded no-go with the threshold left unset. | 31 | S14 | — | open |

### MC · Multicore compute

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| MC1 | **Unblock --wide-batch worker cap and thread/memory scaling**<br>In progress (PR #187 open on dafcb29c): measure 1t/4t/8t/16t/32t lifting default --max-scratch-mb 2048 on video and coldfire, effective CPU %, and peak RAM; kill criterion >= 25% negotiation gain at 8–16w vs 4w (PR #187 measured video 8w -31.6% / 5.01x neg / 3.31x total and 16w -41.5% / 5.86x neg / 3.50x total PASS, coldfire -12.6% MISS, 32w regresses at 18.0 GiB commit). | 73 | S5 | — | in progress |
| MC2 | **Parallelize layer-change reroute via RepairOverlay and DROP-LNS / checkerboard**<br>Parallelize Step C6's 39%–41% serial layer-change reroute under --wide-batch using per-worker sparse RepairOverlay and DROP-LNS / checkerboard independent batches with canonical net-order commit. Exit: 1t == Nt deterministic SHA-256, 0 new DRC on all 29 boards, kill criterion >= 2.5x phase speedup on video and coldfire. | 74 | C6, S6, MC1 | — | open |
| MC3 | **Replace flat worker scratch with 2-level 32x32 tile-paged A* scratch**<br>Replace flat ~486–637 MiB/worker NodeRec/SiteRec/OccMemo arrays with lazy 2-level 32x32 spatial tile pages so 8–16 workers fit inside default 2 GiB scratch and 192 MiB dual-X3D L3. Exit: 29/29 bit-identical SHA-256, kill criterion 1t overhead <= 3% and >= 15% net wall gain at 8t–16t. | 75 | MC1 | — | open |
| MC4 | **Speculatively parallelize default sequential routing with read-set TLS**<br>First run an offline 8x8 exact-copper bucket read/write overlap replay screen (kill gate >= 60% lookahead survival across video, coldfire and ulx3s); if passed, speculatively route W-1 lookahead nets on sparse RepairOverlay and commit untouched nets bit-identically. Exit: 0 route/baseline change, kill criterion >= 1.8x default speedup. | 76 | S6 | MC3 | open |
| MC5 | **Break single-net A* Amdahl wall with single-CCD deterministic MultiQueue / epoch-KBFS**<br>Pop top K (16–32) frontier nodes or low RadixHeap bucket across 8 cores within one 96 MiB CCD (or FPT 2024 MultiQueue with admissible stopping bound for astar_weight <= 1) to speed up solo endgame/power nets. Exit: exact optimality and determinism, kill criterion >= 2.0x inside 1 CCD on solo searches > 100K expansions. | 77 | M3 | MC3 | open |
| MC6 | **Vectorize exact-clearance with Zen 5 AVX-512 SoA and add deterministic --portfolio N**<br>(a) Pack ExactTrack/ExactVia buckets in int32 SoA for branchless __mmask16 AVX-512 exact integer clearance (29/29 SHA-256 identical, kill criterion >= 10% resolved M2 A/B speedup); (b) opt-in --portfolio N racing 4–8 deterministic net-order/schedule attempts across both CCDs picking best legal board (0 DRC, most routed, fewest vias, shortest length; kill criterion >= 10 additional clean connections). | 78 | S1 | MC2, MC3 | open |

### C · Finish the demos

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| C1 | **Refresh the cause ledger for the 43 open demo connections**<br>Merged in #147 (ce3f3a72): refreshed cause ledger for all 43 open demo connections on pc/0015; reverse-only class confirmed empty. | 38, 41 | — | — | done |
| C2 | **Close item 40**<br>Merged in #161 (30798399): closed plan item 40 with post-pull-tight --explain-unrouted and 8-demo self_check (including video) with 0 failures. | 40 | C1 | S11 | done |
| C3 | **Close or re-scope item 39**<br>Merged in #164 (652045bc, plan item 39): clean-component retention and bounded exact-hard starved clear-path recovery with pc/0017 (2,798/2,835, +6 demos, +0.229% exp) and krt-boards/0010 (3,850/4,688, +17 KRT vs krt-boards/0009, +23 total across 29 boards), 0 new DRC on all 29 boards. | 39 | C1 | — | done |
| C4 | **Choose the next move on regional repair**<br>Old step 25. Two bounded candidates rolled back every trial (#110), and barring locked nets in repair lost two connections on 29 boards (#132). Lee chooses: fund a third candidate that reconnects several outside trees, or close item 14 short with the remaining nets and their geometry. The bars are unchanged: interf_u 200/200 and StickHub 226/226. | 14 | C1 | — | waiting for Lee |
| C5 | **Repair an open connection inside a witnessed neighbourhood**<br>Try a small fixed set of legal approaches around the affected pads before a whole-net search, with frozen copper as an obstacle during the search. Check the width floor on every moved or inserted segment: Waffle's shove gained 19 connections on OrangeCrab and added 23 width errors. Exit: the native-verified StickHub repair, its blocked companion rejected, and both arms compared on all 29 boards. | 53 | C4, E3 | — | open |
| C6 | **Explain the via rise after #112 and finish item 16**<br>Merged in #157 (73110c89, plan item 16): explained #112 +358 via rise, shipped 4-tier via reduction, 4-stage pull-tight and #144 final-copper audit with pc/0018 (2,798/2,835, 1,309 vias -114/-8.01% vs pc/0017, 324.1 s) and krt-boards/0011 (3,849/4,688, 1,575 vias -159/-9.17% vs krt-boards/0010, 506.5 s; -273 vias combined), 0 new DRC on all 29 boards. | 16 | — | — | done |
| C7 | **Re-measure the escape planner on both suites**<br>Merged in #186 (c818e5cb, items 15 and 29): pc/0020 (2,799/2,835, coldfire 534/534 PASS, video -2, 1,791 vias +36.82% FAIL, 0 demo DRC) and krt-boards/0013 (orangecrab/ulx3s fixed at 0 DRC, watchy 7 copper_edge_clearance DRC FAIL, haasoscope 1,200 s timeout FAIL); interleaved A/B video 2.60x slower FAIL; Step C8 pad_map.json saved. | 15, 29 | — | — | done |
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
| 29 | C7 | 73 to 78 | MC1 to MC6 |
| 31 | S14, S15 | No item yet | K1, K2, R1 to R5, S1 |
| 32 | M4 | 39 | C3, S11 |
| 40 | C2, M5, S1, S11, S12 | 19 (closed) | R7 |

## Branches on 13 December

- **Deleted, because their tip is on `main` or inside the head of a merged pull request:** 123 local branches and six remote ones (`ci/coverage-parallel-tests`, `docs/physical-analogies-sources`, `evidence/pr104-full-gate-9b482fe`, `feature/dense-negotiation`, `feature/quality`, `test/segments-intersect-and-status`). Fourteen more merged local branches are checked out in worktrees and were left.
- **No branch earned a pull request.** The 36 `evidence/*` and nine `experiment/*` branches hold hosted-run scaffolding and rejected candidates whose findings are under `bench/sweeps`. `archive/item-30-integer-costs` and `wip/item-24-study-data` are archives kept on purpose. Seven are superseded: the four fixes of `item-7-ipc-plugin`'s last commit are on `main` in another form, `t3/gpu-accelerated-astar-research` (#129, closed) landed through #135, `item-34-large-pages` through #65, `feature/track-pcb-routing` through #23, and `docs/item12-archive-status`, `feature/split-router` and `wip/items-1-2` hold only status text and work that later pull requests replaced.
- **Two local branches were never pushed and stay local:** `item-5-mps-controller-trial` and its review, the first drafts of the private-board trial that #115 records.
- **Archived in #145 and cleaned up on `origin`:** #145 gathered the 215 unique files (7.0 MB) of all 54 unmerged remote branches under `bench/sweeps/2026-12-13_unmerged-branches/` and preserved the 269 commits of the 51 shared-history branches in PR #145's head (`354670e`). Those 51 remote branches have been deleted from `origin`. Three separate-root remote branches remain (`feature/split-router`, `feature/track-pcb-routing`, `wip/items-1-2`; their unique files are archived, their separate histories stay on the branches), and step H3 puts them to Lee.

Review scope: the repository at `c818e5cb` (originally reviewed at `c419703` in #143; reconciled through #186 and open PR #187, adding Phase O items 73–78 / `MC1`–`MC6`), its records, every pull request and issue, and every branch. No router was run, no board was routed and nothing was timed for this review.
