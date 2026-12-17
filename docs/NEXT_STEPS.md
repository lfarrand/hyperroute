# HyperRoute: the next steps

[Open the dependency graph](NEXT_STEPS.html). Review of `main` at `713f881e`, 16 December 2026 (consolidated sprint closeout; first written at `c419703` in #143; updated through #258 + reopened #179 — 113 PRs merged in the 13–16 December sprint). This page is the queue of work. It replaces the [50-step roadmap](NEXT_50.md) and its speed queue (S1 to S6), which stay as history. The numbered plan, [PLAN.md](PLAN.md), still holds each item's reasons, tests and **Done when**: a step here names the plan item it serves. A step fits one pull request or one decision. Its prefix is its lane and its number is a name, not an order.

## Where the project stands

Both default-settings suites were re-recorded on Lee's PC on 16 December in an exclusive slot under the Step M2 timing protocol (ordinary pages, AMD Clang 24.0.0git, KiCad 10.0.9) across `pc/0022`–`pc/0026` and `krt-boards/0015`–`krt-boards/0019` (`S12` #252 -> `S8` `--wide-batch` default #254 -> `C9` `--escape-planner` default #255 -> `K2` Cause #3 #235 -> `C4`/`C5` #239). Combined across all 29 boards, default routing now reaches **`6,735 / 7,523` (89.5%, `15/29` complete) in `363.6 s` router time (`3.60×` faster than `pc/0021 + krt-boards/0014`) with `0/29` new KiCad 10.0.9 DRC**. Reopened `#179` (`S2`) merged per Lee's 2026-12-16 approval; KRT parity (`65–72`), Automatic Power Planes (`W2`, `W3`, `W6`), placement with thermals (`T1`–`T10`), live UX/resilience (`P5`, `P6`), SWIG-free harness (`P4`), directional escape lanes (`R6`), and Phase P engines (`MC7`–`MC10` Track B, `GPU1`/`GPU2` Phase 1) all landed, while PR `#258` qualified `MC7`, `MC8`, `main --parallel-astar`, and 29-board `C12` under exclusive Step M2 timing. Only **3 physical/human steps (`P1`, `W4`, `V2`)** wait directly on Lee.

| Suite | Measure | After #112 (`pc/0015`, `krt-boards/0008`) | After K2#2 #198 (`pc/0021`, `krt-boards/0014`) | Current `main` (`pc/0026`, `krt-boards/0019`) |
|---|---|---:|---:|---:|
| 8 demos | Connected, by KiCad | 2,792 / 2,835 | 2,798 / 2,835 | **2,803 / 2,835** (`5/8` complete) |
| | Vias | 1,407 | 1,309 | **1,461** |
| | Expansions | 1,320 M | 1,333 M | **1,301.8 M** |
| | Router seconds | 638.1 | 388.7 | **112.0** (`3.47×` vs `pc/0021`) |
| 21 KRT boards | Connected, by KiCad | 3,643 / 4,688 | 3,951 / 4,688 | **3,932 / 4,688** (`10/21` complete) |
| | Vias | 1,464 | 1,691 | **1,711** |
| | Router seconds | 509.3 | 918.7 | **251.6** (`3.65×` vs `krt/0014`) |
| All 29 | New DRC violations | 0 | 0 | **0** |

The `pc/0015` seconds were recorded while the PC was in use; `pc/0021`, `pc/0026`, `krt-boards/0014` and `krt-boards/0019` are exclusive-slot ordinary-page records under Step M2 (single-run record seconds; see Step S4 #182, Step M3 #185/#196, Step MC2 #194, Hybrid Step MC3b / C8–C9 #196, Step MC6(a) / MC5 #201, and Phase P / C12 qualification #258 for interleaved A/B timings).

- **Open on the demos, 32 (down from 37 in `pc/0021`; `5/8` demos complete):** `kit-dev-coldfire-xilinx_5213` is now **`534/534` complete at default settings** (`359` vias, `251.7M` exp, `31.32 s`, PR #255); remaining opens are `video` 26 (`1,432/1,458`, `923` vias, `999.7M` exp, `75.20 s`), `StickHub` 4 (`222/226`), and `interf_u` 2 (`198/200`). The other five demos are complete.
- **Open on the KRT boards, 756 (`10/21` complete including `tigard 290/290`):** after `--wide-batch` default (`S8` #254, `3,892/4,688`, `221.3 s`), Step `K2` Cause #3 (`#235`) recovered `+40` fine-pitch pad-access opens to `3,932/4,688` at `0/21` new KiCad 10.0.9 DRC, and Step `C12` (`#258`) identified `--pass-rollback` (`+7` on `haasoscope_pro_max_test`, `0/29` regressions) as a zero-regression promotion candidate.

## What changed the plan

The first seven points describe the questions at the 13 December review. For current results see [Where the project stands](#where-the-project-stands) and [Start here](#start-here).

- **#112 bought 206 connections and the price is not yet measured.** The search and the conflict check now agree, which closed 88 connections on the demos and 118 on the KRT boards. The same records show 3.6 times the router seconds on the demos and 358 more vias. Lee accepted interf_u at 197 of 200 and the extra expansions on video. What an expansion now costs, and why the vias rose, are steps M5, S1 and C6.
- **The largest known speed gain is merged and switched off.** `--wide-batch` (item 64, #128) measured 3.36 times faster over 29 boards and 81 more connections before #112 and #113. It has no record on current `main`, loses connections on interf_u, and repair is not yet parallel. Steps S5 to S8 take it to a decision; S9 and S10 use it to judge items 12 and 13.
- **Timing on the PC has a known noise floor and a known defect.** The affinity study (#134) reached 0.73% calibration noise with ordinary pages, and found that Windows backed only 66.6% of the bytes with large pages. Steps M1 to M3.
- **Nothing says why 1,045 KRT connections are open.** The cause ledger covers the demos only. Step K1 extends it, and K2 fixes what it finds.
- **The planner's hardest bar is met.** Coldfire with `--escape-planner` is at 534 of 534. Steps C7 to C9 re-measure the rest and put the default to Lee.
- **The research notes of #135 give replay tests that need no new router.** Steps R1 to R5. Item 19 stays closed: R7 reopens a GPU question only if R2 produces batches large enough to matter.
- **[Issue #139](https://github.com/lfarrand/hyperroute/issues/139)** tracked three follow-ups to the DSN and grid fixes of #138. It closed on 16 December after H4 (#149) and H5 (#152).
- **#144 and #145 landed after the initial 13 December review.** #144 defined final-copper routing clean-up audit metrics (corners, stubs, vias in SMD pads, width changes and close-run length) in item 16 (step C6). #145 archived the 54 unmerged branches' 215 unique files under `bench/sweeps/2026-12-13_unmerged-branches/` and preserved the 269 commits of the 51 shared-history branches in PR #145's head (`354670e`), after which those 51 remote branches were deleted; three separate-root branches remain on `origin` for step H3.
- **Phase O Multicore Compute Utilization Plan (`MC1`–`MC6`, Plan items 73–78) is 100% done (15 December 2026).** MC1 (#187) proved `video` `8w`/`16w` negotiation beats `4w` by `-31.6%`/`-41.5%`; MC2 (#190/#194) parallelized `layer-change reroute` (`2.56×` at `8t`); hybrid MC3 (#193/#196) unlocked `16w` inside default `2 GiB` (`video` `4.40×` / `64.43 s` vs default); MC4 (#189) closed NO-GO on offline TLS replay; MC5 (#200/#201) merged opt-in `--parallel-astar` single-CCD `Q=8` sharded parallel A* (`2.57×–3.23×` pure A* on solo `>= 100K` searches, `1.26×–1.46×` `endgame`, `1t==4t==8t==32t` deterministic, `0` new DRC); and MC6 merged both MC6(b) `--portfolio N` (#195, `+40` clean connections) and MC6(a) Zen 5 AVX-512 / AVX2 SoA exact-copper clearance (#199/#201, `29/29` bit-identical).
- **Phase P Next-Wave Compute & Scoped GPU (`MC7`–`MC10`, `GPU1`–`GPU2`, Plan items 79–84, approved by Lee 15 December 2026 following 3-track Parallel Deep Research).** Adds four next-wave CPU compute steps (`MC7` parallel/AVX-512/cached backward-heuristic rekey, `MC8` two-CCD ForkGraph spatial ownership + AVX-512 neighbor generation, `MC9` fixed-tree Region-Based Net Decomposition with exact-clearance portals, `MC10` uProf IBS miss profile + conditional AMAC vs SMT + bounded deterministic CP-SAT/UNSAT-core conflict repair) and a new **`GPU` lane** (`GPU1` CPU-authoritative bulk conflict-graph corridor/track MIS scoring on RX 9070 XT gated on S14; `GPU2` batched dense BGA escape & multi-layer assignment macros) without reviving closed item 19's killed fine-grid GPU families.
- **15 December evening closeouts, Wave 1 Automatic Power Planes, and clean-room Phase Q (`P5`, `P6`, `C12`, `W6`):** Step S13 (#204 `c76daf1b`, item 11) closed default `--global-route` **NO-GO** while keeping opt-in as-is; Step S14/S15 (PR #205, item 31) closed 3rd coarse level **NO-GO** (`N` unset, coarse `<= 1.371%`, peak RAM `<= 11.21 GiB`, `0` new DRC on `17/17` boards) and exposed `60.8%–70.6%` serial `endgame + second_chance` + `16 -> 7` worker throttling on `16×`, prioritizing `MC9` ahead of `GPU1`. Lee settled `W1` (`docs/POWER_CURRENT.md`), `H3` (3 archive tags), `M4` (item 32 closed), `C4` (3rd regional-repair candidate), `S8` (`--wide-batch` default), `C9` (`--escape-planner` default), `S12` (`M = 40M` sequential stop rule), dropped the old KRT DRC exception in `AGENTS.md`, prioritized Automatic Power Planes (`W6` / item 68, `W2` / item 17, item 65 zone slice) into Wave 1, and approved clean-room steps `P5` (item 85), `P6` (item 86), and `C12` (item 87) audited from `fastroute` and `metalrouter`.

## How to read the graph

- **A solid arrow** is a need: the step uses the other's output or its verdict. **A dashed arrow** is an order of work that is proposed, not forced: the later step is better taken after the earlier one.
- **Done** means the step is complete and satisfies any step that needs it. **Ready** means that every need is met. **Waiting for Lee** means that the step is his decision, his boards or his PC's screen. **Conditional** means that it starts only if an earlier step's result asks for it.
- **One timing run at a time on Lee's PC.** Steps M1 to M5, S4, S5, S9, S10, S13, S14, MC1 to MC10, GPU1, GPU2 and C7 share that slot. Steps that change routes land one at a time, each with both records.
- **A step does not replace the gates.** Zero new DRC violations on every board, deterministic sessions, and the rest of [AGENTS.md](../AGENTS.md) hold for every one.

## Start here

**80 of 93 steps are done** across **14 lanes** (entire **H**, **M**, **S**, **E**, **D**, and **T** lanes complete; **MC1–MC8**, **C1–C9/C12**, **K1/K3**, **R1–R6**, **P2–P6**, **W1–W3/W6** done), **5 are in progress** (**K2**, **MC9**, **MC10**, **GPU1**, **GPU2**), **4 are open** (**C10** ready on needs; **C11**, **W5**, **V1** waiting on needs), **3 are waiting for Lee** (**P1**, **W4**, **V2**), and **1 is conditional** (**R7**):

1. **Ready on needs right now — Step C10 (Plan item 41):** Account for the last 32 demo opens on `pc/0026` (`video` 26, `StickHub` 4, `interf_u` 2; 5/8 demos complete including `coldfire 534/534`) and then lock final proven floors in **Step C11**.
2. **Finish the 5 in-progress steps:** **K2** (check the 29-board ledger from #263 against `main`, then use item 127’s pad-access tests to choose the next cause; Causes #1–#3 merged in `#168`/`#198`/`#235`), **MC9** (record the failed no-loss check from #262 and keep the switches opt-in), **MC10** (wire Track B `#229` into repair behind an option, and Track A: AMD uProf IBS miss profile & conditional AMAC vs 32T SMT), **GPU1** Phase 2 (RX 9070 XT MIS kernel after `MC9` timing), and **GPU2** Phase 2 (synthetic screens can start, real-board measurements await `W4`).
3. **Next numbered-plan waves (Phases R through X, items 88–183 in [PLAN.md](PLAN.md)).** Close item **88** (release-zip IPC preview modules, deterministic fuzzing, CI guardrails) ahead of **V1** / **V2** (`v0.2.0`), then work through pre-ship hardening (`89–97`, including PR `#258`'s Step `C12` follow-ups and `ab_bench.py` CCD audit), Copperhead parity (`98–115`), `kicad-pcb-workflow` parity (`116–126`), the 2026-12-16 research round (`127–149`: start with item **127**, the exact pad-access audit of the ledger, and item **136**, KiCad 11's release candidate, which is dated; item **162** then moves the project to KiCad 11 when it is released, by Lee's decision of 2026-12-16), and the trawl of FYTA and Sculta (`150–161`: start with item **150**, the thermal verification cases, and item **161**, the guard against user-home paths in tracked files; item **155** follows 152 and 153).
   Phase W adds footprint power (**163**) and a common input contract (**164**). Implement the Altium, Allegro and Gerber readers (**165–167**) independently after 164. Run the fabrication comparison (**147**) after 107 and 167, and the cross-format route check (**168**) after 163 and all three readers. Cooling contacts (**169**) need 152 and 153. Finding locations (**170**) need 158 and 159. Preview replay (**171**) can start now.
   Phase X (**172–183**) starts with the Glasgow layer transition, original-rule DRC for fab tiers, native plan stages, region labels and bounded profile memory. The part-data and placement comparisons meet at **179** after the independent solver check and real-board current validation. See [the numbered plan](PLAN.md) for all dependencies. These additions leave the 93-step queue unchanged.
4. **Waiting for Lee — 3 physical/human steps remain:** **P1** (KiCad GUI edit loop), **W4** (Lee's private board corpus, unlocking **W5** and **GPU2** Phase 2), and **V2** (tag `v0.2.0`, waiting on **V1**).

## Waiting for Lee

| Step | What is needed |
|---|---|
| P1 | Prove the plugin edit loop in KiCad's window |
| W4 | Admit Lee's board corpus |
| V2 | Hand the verified tag to Lee |

All seven architectural/policy decisions (`H3`, `M4`, `S8`, `S12`, `C4`, `C9`, `W1`, plus `S13`/`S14`/`S15` and the `AGENTS.md` KRT DRC exception) were settled on 15 December 2026 (`H3`, `M4`, `C4`, `W1`, `S13`, `S14`, `S15` are now `done`; `S12`, `S8` and `C9` are `done` too, merged in #252, #254 and #255). Lee also sets the bar for any demo board that cannot be shown completable once `C10` reports (decision 33).

## The steps

### H · Keep the record true

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| H1 | **Reconcile the briefs with the 13 December merges**<br>Reconciled STATUS.md's header, merged list, open list, Lee-decision list and headline measurements to main at 25380761 (#112, #113, #134, #135, #140, #142, #143, #144, #145) with pc/0015 and krt-boards/0008, worded decision 28 as settled in AGENTS.md, asked Lee under Still needs Lee whether the temporary DRC exception for esp_prog, watchy and ulx3s can be removed now that krt-boards/0008 has zero new violations on all 21 boards, and added done status support to NEXT_STEPS.md, NEXT_STEPS.html and test_briefs.py. | none | — | — | done |
| H2 | **Point the dashboard at this roadmap**<br>Merged in #156 (e888f58a): tools/dev_dashboard.py now reads docs/NEXT_STEPS.html directly with both edge types; NEXT_50 and RAW_SPEED marked as history. | none | — | H1 | done |
| H3 | **Decide what happens to the evidence branches**<br>Settled by Lee on 2026-12-15 (decision 8 closed): #145 archived all 54 unmerged branches and deleted the 51 shared-history remote branches; the 3 remaining separate-root branches were preserved as tags archive/feature-split-router (52ae434e), archive/feature-track-pcb-routing (6ee752ed), and archive/wip-items-1-2 (e10c8842) and deleted from origin. | decision 8 | — | — | done |
| H4 | **Finish the DSN limit tests and name the padstack in drill errors**<br>Merged in #149 (0eb2fa10): exact 2,147,483,647 nm limit and ceil_to_cell saturation tests, plus offending padstack name and line in via drill errors (issue #139 parts 2–3). | issue 139 | — | — | done |
| H5 | **Bound clearance memory for large, valid rules**<br>Merged in #152 (182ad80f): bounded O(min(r, ny)) DiskSpans and stamp tables (432 MB to 159 KB on 1,000x1,000), byte-identical on all 29 boards (issue #139 part 1). | issue 139 | — | — | done |

### M · Measure speed reliably

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| M1 | **Explain the Windows large-page refusal**<br>Merged in #165 (14dee0d3): structured large-page allocation diagnostic with first_refusal and OS memory snapshots; traced Windows error 1450 to 2 MiB physical-frame fragmentation under high commit bursts. | none | — | — | done |
| M2 | **Adopt one PC timing protocol**<br>Merged in #174 (a8a4548a): unified PC timing protocol adopted in AGENTS.md and docs/BENCHMARKS.md; validated on exclusive-slot video at 0.366% spread across 5 ordinary-page runs (<= 5% exit bar). | none | — | M1 | done |
| M3 | **Decide main-thread pinning**<br>Merged in #185 (db388ae7) and closed in #196 (2b50986d): 78-run balanced CCD1 pinning sweep won 14/15 rounds per core across interf_u, coldfire and video (+5.3% to +15.3%), deployed opt-in tools/ab_bench.py --pin-main-cpu <N> (normal OS scheduling remains default), and passed separate-day 2026-12-15 Ticket Step 10 verification on interf_u (+16.82%, 3/3) and coldfire (+16.05%, 3/3, 0.87% spread) with ci_regression.py and determinism.py 8/8 PASS. | none | M2 | — | done |
| M4 | **Finish item 32's two build comparisons**<br>Closed by Lee on 2026-12-15 (item 32 done): mimalloc, LTO, PGO, and MSVC vs Clang baseline results from #69 stand (not kept as defaults); remaining clang-cl ISA and #42 norm() 29-board repeat sweeps waived. | 32 | M2 | — | done |
| M5 | **Profile the router as it is now**<br>Merged in #175 (26086991): interleaved quiet-PC profile of d65d7b4 vs 95482ad and main on 4 boards; proved #112 exact-copper rim and diagonal checks were 41.17% of active CPU (~93% of ns/exp slowdown), RadixHeap 9.69%, route_connection tree scans 1.63%, and translated Step S11 tail cuts into PC seconds. | 40 | — | M2 | done |

### S · Raw speed

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| S1 | **Cut the cost of the exact-copper rim check**<br>Merged in #181 (47c3bcb8): board-wide 8x8 exact-copper spatial index, L1 bitmaps, exact-integer squared-distance bounds and scalar min/max in geometry.cpp; qualified KEEP in S4 (#182) at 1.525x (-34.42%) across all 29 boards with 29/29 SHA-256 identity and 0 slowdowns. | 40 | M5 | — | done |
| S2 | **Cut repeated tree scans in route_connection**<br>Reopened and merged in #179 (e11bff3e) per Lee's 2026-12-16 approval: cut tree visits by 89.7%, dist_to_pad by 92.4%, FastDiv by 94.6%, and reallocations by 99.95% with 29/29 SHA-256 byte-identical output. | none | M5 | — | done |
| S3 | **Cut radix-heap refill work**<br>Merged in #180 (e9972f19): base-16 monotone RadixHeap with inline per-bucket minimum tracking (-100% min-scan, -42.3% multi refills, -44.4% keys moved); qualified KEEP in S4 (#182) at 1.038x (-3.62%) across all 29 boards with 29/29 SHA-256 identity and 0 slowdowns. | none | M5 | — | done |
| S4 | **Qualify each exact candidate on all 29 boards**<br>Merged in #182 (de30bff3): 424 exclusive-slot timed runs across all 29 boards under the M2 protocol with 29/29 SHA-256 + expansion identity and 0 new KiCad 10.0.8 DRC — KEEP S1 (#181, 1.525x), KEEP S3 (#180, 1.038x), REJECT S2 (#179, +3.89% video slowdown). | none | M2 | S1, S2, S3, M4 | done |
| S5 | **Record --wide-batch on all 29 boards on current main**<br>Merged in #184 (3ee6f87c): pc/0019 (2,780/2,835, 1,285 vias, 0 new DRC) and krt-boards/0012 (3,786/4,688, 1,525 vias, 6 new copper_edge_clearance DRC on watchy); 29/29 1t==8t==32t SHA-256 PASS; interleaved M2 A/B video 2.73x (139.05 s vs 379.85 s, capped at 4 workers by 2 GiB scratch), coldfire 1.31x, interf_u 1.19x; flagged watchy 6-DRC blocker and 10 boards below default routed floor for S7. | 64 | M2 | — | done |
| S6 | **Run rip-up repair's attempts in parallel**<br>Merged in #146 (b63bff81): parallel rip-up repair under --wide-batch with per-worker sparse RepairOverlay, deterministic fixed-order commit across 1t/4t/8t, and byte-identical default routing; 29-board --wide-batch timing follows in S5/S10. | 64 | — | — | done |
| S7 | **Hold every routed floor under --wide-batch**<br>Merged in #191 (f296b042): fixed board cutout edge-clearance enforcement in src/obstacles.cpp (0 new KiCad 10.0.8 DRC across all 29/29 boards under --wide-batch, down from 6 on watchy, and 0 on watchy under --escape-planner, down from 7; default routing bit-identical on BASELINES and test_golden). Raised --wide-batch default --max-iterations 14->20 with best-conflict-pass restoration in src/router_negotiate.cpp and chunked penalised second-chance waves with interference-filtered retries in src/router_endgame.cpp: recovered +33 connections vs S5 (6,599/7,523 vs 6,566; demos 2,792/2,835 +12 with 7/8 at or above default: StickHub 224 recovered, interf_u 198 +1, coldfire 533 +2, video 1,420 +10; KRT 3,807/4,688 +21: glasgow_revC +10, ulx3s +8, fb_t2q_pairs2 +6; -105 vias vs default), 1t==8t==16t SHA-256 PASS, and signed 9-board remaining trade list recorded in bench/sweeps/2026-12-14_s7-wide-batch-drc-floors/README.md for S8. | 64 | S5 | — | done |
| S8 | **Decide the wide-batch default**<br>Merged in #254 (70dd1357, item 64 done 2026-12-16): promoted --wide-batch to default, added --no-wide-batch, updated BASELINES/FULL_BASELINES/golden hashes, and recorded pc/0023 (2,783/2,835 in 104.30 s, 2.46x vs pc/0022) and krt-boards/0016 (3,892/4,688 in 221.32 s, 2.55x vs krt-boards/0015) with 0/29 new KiCad 10.0.9 DRC. | 64 | S5, S6, S7 | MC2 | done |
| S9 | **Judge item 12 at eight threads**<br>Merged in #187 (7d131e35), refined by S7 (#191) and MC3 (#193/#196): exclusive-PC pinned scaling on video measured 3.43x negotiation capped at 2 GiB (4w), 5.01x uncapped at 8w (83.66->16.69 s, MET) and 5.86x at 16w with -36.57% expansions (MET); S7 cut video routed deficit from -19 to -9 (1,420/1,458, -26.53% exp) and hybrid MC3 unlocked 16w inside default 2 GiB. Item 12 closed 2026-12-15 with figures; remaining -9 trade handed to Lee in S8. | 12 | S5 | — | done |
| S10 | **Judge item 13 with batched late phases**<br>Merged in #187 (7d131e35) and re-scored after MC2 (#190) in #194 (842c6d68): full late phases 8t vs 1t rose from 1.29x coldfire / 1.69x video pre-MC2 to 2.54x coldfire (11.61->4.57 s) and 2.11x video (84.11->39.87 s) post-MC2 — closed short of 3.0x due to serial endgame (14.52 s on video) and narrow late tails. Item 13 closed short 2026-12-15; solo single-net A* scaling moves to MC5 (item 77). | 13 | S5, S6 | — | done |
| S11 | **Price the negotiation tail**<br>Merged in #171 (5785ea15): tools/tail_pricing.py marginal-yield curves and Decision 32 stop-rule menu on video and coldfire; M5 (#175) translated M=40M (0 lost) to 384.1 s (-28.0%) and M=20M (-2 lost) to 324.0 s (-39.3%) for Lee to pick in S12. | 39, 40 | M5 | — | done |
| S12 | **Apply the stop rule Lee picks**<br>Merged in #252 (8d88aa04, 2026-12-16): applied M = 40M sequential negotiation marginal-yield stop rule (yield_w4_m40M_p10) with KiCad 10.0.9 alignment and recorded pc/0022 (2,792/2,835, 879.0M exp, 256.27 s) and krt-boards/0015 (3,935/4,688, 2,402.5M exp, 564.26 s) at 0/29 new DRC. | 40 | S11 | — | done |
| S13 | **Re-measure --global-route on current main**<br>Merged in #204 (c76daf1b, item 11 done 2026-12-15): 48-run exclusive M2/M3 A/B on all 8 demos (video 1.621x faster at -6 routed, pic_programmer 1.190x, coldfire 0.505x slower / -7 routed, interf_u 0.439x slower / +1 routed due to repair blow-up, 0 new DRC, 1t==32t deterministic). Lee closed default promotion NO-GO and kept --global-route opt-in as-is. | 11 | — | S12 | done |
| S14 | **Time two levels across the tiled inputs**<br>Completed in PR #205 (2026-12-15, item 31): 21 timed runs on 1x–16x synthetic tiled video (1,458–23,328 connections) with 0 new KiCad 10.0.8 DRC on 17/17 boards and verified multilevel sources in docs/LITERATURE.md. Coarse stage stays <= 1.371% (9.40 s / 685.48 s, 2.36M coarse nodes, 99.64% hit rate at 16x), peak RAM <= 11.21 GiB, video-2x wb_global 1.492x faster (-45 routed), max_cells=60M coarsens fine grid at 4x–16x; 16x census exposed 60.8%–70.6% serial endgame+second_chance and 2 GiB cap throttling 16->7 workers at 701 MiB slabs. | 31 | S13, M2 | — | done |
| S15 | **Make the multilevel go or no-go call**<br>Closed NO-GO in PR #205 (2026-12-15, item 31 done): third coarse level closed NO-GO with N left unset because two levels scale cleanly through 16x (<= 1.371% coarse time, <= 11.21 GiB RAM) and max_cells=60M is a fine-grid representation cap rather than a coarse-graph limit; unblocks MC9 and GPU1. | 31 | S14 | — | done |

### MC · Multicore compute

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| MC1 | **Unblock --wide-batch worker cap and thread/memory scaling**<br>Merged in #187 (7d131e35, item 73 done 2026-12-14): 35-run pinned M2 scaling on video and coldfire passed the >= 25% kill bar on video (8w -31.6% / 5.01x neg / 3.31x total and 16w -41.5% / 5.86x neg / 3.50x total PASS; coldfire -12.6% MISS; 32w regressed at 18.0 GiB commit; 1t==4t==8t==16t==32t bit-identical) and exposed 39%–41% serial layer-change reroute for MC2 and MC3. | 73 | S5 | — | done |
| MC2 | **Parallelize layer-change reroute via RepairOverlay and DROP-LNS / checkerboard**<br>Merged in #190 (59d8b892) and qualified in #194 (842c6d68, item 74 done 2026-12-15): 100% parallel layer-change reroute under --wide-batch via sparse RepairOverlay and canonical net-order commit; exclusive M2 8t vs 1t hit 2.56x on both video (26.90->10.53 s) and coldfire (7.71->3.01 s), PASS >= 2.5x kill bar, 1t==4t==8t==16t bit-identical, 0 new DRC. | 74 | C6, S6, MC1 | — | done |
| MC3 | **Replace flat worker scratch with 2-level 32x32 tile-paged A* scratch**<br>Merged in #193 (fe54818a) and qualified KEEP in #196 (2b50986d, item 75 done 2026-12-15): hybrid 32x32 tile-paged per-worker A* scratch with zero-overhead flat dispatch and recycle_warm(); <= 3% 1t overhead PASS on all 4 boards, video default 2 GiB 4w->16w 1.41x / -29.01% (93.01->66.03 s), 2.62x less RAM vs 24 GiB flat (11,752->4,492 MiB Peak PF), 100% bit-identical, 0 new DRC. | 75 | MC1 | — | done |
| MC4 | **Speculatively parallelize default sequential routing with read-set TLS**<br>Closed NO-GO in #189 (22f3de25, item 76 done 2026-12-14): offline 3d_8x8 Read-Set TLS replay screen failed >= 60% survival / >= 1.80x speedup on 0/3 targets (video 1.19x / 15.8%, coldfire 1.25x / 27.5%, ulx3s 1.58x / 23.6% at W=8; lockstep < 1.0x on all 5 boards); tools/tls_replay.py (99% coverage) archived for future multi-thousand-net modular boards. | 76 | S6 | MC3 | done |
| MC5 | **Break single-net A* Amdahl wall with single-CCD deterministic MultiQueue / epoch-KBFS**<br>Merged in #200 (76149457) and qualified in #201 (c79bdf73, item 77 done 2026-12-15): Design C single-CCD Q=8 sharded-ownership deterministic parallel A* gated behind opt-in --parallel-astar (default OFF, preserving 100% SHA-256 bit-identity on default and plain --wide-batch and restoring video --wide-batch 1,420/1,458), with par_spin_wait backoff, hardware_concurrency() cap, and safe Windows CCD pinning; 2.57x–3.23x pure A* on coldfire/video solo >= 100K searches, 1.26x–1.46x faster endgame on heavy --wide-batch boards, 1t==4t==8t==32t deterministic, 0 new KiCad 10.0.8 DRC. | 77 | M3 | MC3 | done |
| MC6 | **Vectorize exact-clearance with Zen 5 AVX-512 SoA and add deterministic --portfolio N**<br>Merged in #195 (924e203b), #199 (d22b3b3d), and qualified in #201 (c79bdf73, item 78 done 2026-12-15): MC6(b) opt-in deterministic --portfolio N closed +40 additional KiCad-clean connections across 11 boards (StickHub 226/226, coldfire 534/534, interf_u 199/200, video 1,439/1,458 -37 vias, +23 KRT, 0 new DRC, 1t==8t==16t identical, 4.0x over kill bar); MC6(a) Zen 5 AVX-512 / AVX2 SoA exact-copper clearance (src/exact_copper_simd*) with runtime CPUID + OS XGETBV dispatch passed 29/29 default + 2/2 --wide-batch SHA-256 bit-identity and 2.75x–6.35x kernel micro-screen, merged under Lee's relaxed memory/architecture keep criterion. | 78 | S1 | MC2, MC3 | done |
| MC7 | **Parallel, AVX-512, and cached backward-heuristic rekey**<br>Merged in #211 (c88f3d31) and qualified on Lee's PC in #258 (713f881e, item 79 closed short of kill bar 2026-12-16): 2/2 .ses SHA-256 bit-identical, coldfire +8.57% not resolved, video -5.11% not resolved (endgame+second_chance -8.48% vs >= 20% bar); retained as harmless opt-in infrastructure behind --parallel-astar. | 79 | MC5 | — | done |
| MC8 | **Two-CCD spatial job ownership (ForkGraph) and AVX-512 neighbor generation**<br>Merged in #213 (4b9bb85c) and qualified across all 8 demos on Lee's PC in #258 (713f881e, item 80 closed short of >= 8% kill bar 2026-12-16): 8/8 .ses SHA-256 & exp bit-identical, 0/8 resolved faster (video -2.72%, coldfire -6.59%, 8-demo median sum -3.72%). | 80 | MC3 | — | done |
| MC9 | **Fixed-tree Region-Based Net Decomposition (RND) with exact-clearance portals**<br>In progress (item 81): fixed-tree RND spatial decomposition & portals (#228, 13e3c5ff), paged-scratch worker-count cap & hysteresis churn fix (#232, 59f4e238), and RND portal wiring into global router + deterministic parallel endgame waves (#245, 9f347dd3) are merged. On 17 December, #262 preserved all 29 default sessions but each opt-in setting lost connections on three boards and on synthetic video-4x. That fails the quality requirement. No timing claim. | 81 | S14 | MC8 | in progress |
| MC10 | **uProf IBS miss profile, conditional AMAC vs SMT, and CP-SAT conflict repair**<br>In progress (item 82): Track B bounded deterministic conflict-zone CDCL solver & minimal UNSAT core merged in #229 (8567a786). Remaining (review of 2026-12-16): Track B is a library that router repair does not call yet, so wire it behind an option with 29-board DRC and PC evidence; and Track A, the AMD uProf IBS miss profile on Ryzen 9 9950X3D2 and the conditional AMAC vs 32T SMT verdict. | 82 | MC8 | S14 | in progress |

### GPU · Scoped GPU compute

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| GPU1 | **CPU-authoritative bulk GPU conflict-graph corridor/track MIS and candidate scoring**<br>In progress (item 83): Phase 1 S14 batch census & CPU-authoritative MIS engine merged in #230 (48965497). Remaining: Phase 2 RX 9070 XT advisory kernel prototype and exclusive Step M2 evaluation after MC9 4x–16x timing. Review of 2026-12-16: negotiation does not call the MIS library yet. Use MC9 timing to decide whether bulk conflict batches dominate. | 83 | S14, M2 | MC9 | in progress |
| GPU2 | **Batched GPU dense BGA escape and multi-layer assignment macros**<br>In progress (item 84): Phase 1 CPU-authoritative batched BGA escape (CERT) & multi-layer assignment (GAP-LA) library merged in #243 (6dce7a0a). Remaining: Phase 2 RX 9070 XT advisory kernel evaluation awaiting Lee's multi-BGA boards (W4). Review of 2026-12-16: plan item 84 also allows synthetic multi-BGA boards, so a synthetic Phase 2 screen does not wait for W4. | 84 | R6, W4 | — | in progress |

### C · Finish the demos

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| C1 | **Refresh the cause ledger for the 43 open demo connections**<br>Merged in #147 (ce3f3a72): refreshed cause ledger for all 43 open demo connections on pc/0015; reverse-only class confirmed empty. | 38, 41 | — | — | done |
| C2 | **Close item 40**<br>Merged in #161 (30798399): closed plan item 40 with post-pull-tight --explain-unrouted and 8-demo self_check (including video) with 0 failures. | 40 | C1 | S11 | done |
| C3 | **Close or re-scope item 39**<br>Merged in #164 (652045bc, plan item 39): clean-component retention and bounded exact-hard starved clear-path recovery with pc/0017 (2,798/2,835, +6 demos, +0.229% exp) and krt-boards/0010 (3,850/4,688, +17 KRT vs krt-boards/0009, +23 total across 29 boards), 0 new DRC on all 29 boards. | 39 | C1 | — | done |
| C4 | **Choose the next move on regional repair**<br>Settled by Lee on 2026-12-15: approved funding a third bounded regional-repair candidate (moving to C5 and bounded deterministic CP-SAT / UNSAT-core repair in MC10). Target bars remain interf_u 200/200 and StickHub 226/226 with 0 new DRC. | 14 | C1 | — | done |
| C5 | **Repair an open connection inside a witnessed neighbourhood**<br>Merged in #239 (90aaee99, items 14 and 53 done 2026-12-16): witnessed-neighbourhood legal-approach & bounded multi-tree regional repair with exclusive PC records pc/0026 (2,803/2,835, 1,461 vias, 111.99 s) and krt-boards/0019 (3,932/4,688, 1,711 vias, 251.61 s) at 0/29 new KiCad 10.0.9 DRC. | 53 | C4, E3 | — | done |
| C6 | **Explain the via rise after #112 and finish item 16**<br>Merged in #157 (73110c89, plan item 16): explained #112 +358 via rise, shipped 4-tier via reduction, 4-stage pull-tight and #144 final-copper audit with pc/0018 (2,798/2,835, 1,309 vias -114/-8.01% vs pc/0017, 324.1 s) and krt-boards/0011 (3,849/4,688, 1,575 vias -159/-9.17% vs krt-boards/0010, 506.5 s; -273 vias combined), 0 new DRC on all 29 boards. | 16 | — | — | done |
| C7 | **Re-measure the escape planner on both suites**<br>Merged in #186 (c818e5cb, items 15 and 29): pc/0020 (2,799/2,835, coldfire 534/534 PASS, video -2, 1,791 vias +36.82% FAIL, 0 demo DRC) and krt-boards/0013 (orangecrab/ulx3s fixed at 0 DRC, watchy 7 copper_edge_clearance DRC FAIL, haasoscope 1,200 s timeout FAIL); interleaved A/B video 2.60x slower FAIL; Step C8 pad_map.json saved. | 15, 29 | — | — | done |
| C8 | **Improve access to fine-pitch pads**<br>Merged in #192 (9476c0f0) and timed in #196 (2b50986d): selective 4-sided hollow QFP filter + gap <= w_def_ + dead-end 1-layer via omission gives coldfire 534/534 (354 vias), video 1,435/1,458 (+6 / -320 vias / -57.4% exp vs C7), 8-demo vias +10.92% <= +15%, haasoscope completes (318/544), 0 new DRC across 8 demos + 5 key KRT; #196 measured exclusive video M2 A/B 1.189x (+18.88%), delivering a 3/4 Step C9 scorecard for Lee. | 15 | C1, C7 | R4 | done |
| C9 | **Decide the planner default**<br>Merged in #255 (664f6df4, item 15 done 2026-12-16): promoted --escape-planner to default with KiCad 10.0.9 1 nm RoundRect QFP fix (eb6850dd), recording pc/0024 (2,803/2,835, 5/8 demos complete incl. coldfire 534/534, video 1,432/1,458, 1,461 vias, 117.07 s) and krt-boards/0017 (3,892/4,688, 226.46 s) at 0/29 new KiCad 10.0.9 DRC. | 15 | C7, C8 | C6 | done |
| C10 | **Account for every remaining demo gap**<br>Old step 29. At default settings compare KiCad's opens with the ledger. For each one left, add a reproducing fixture and a fix, or give the physical evidence and the board-specific bar Lee must set (decision 33). Exit: every open connection on the eight demos accounted for. | 41 | C2, C3, C4, C9 | C5 | open |
| C11 | **Raise the proven floors and re-run the full gate**<br>Old step 30. Set BASELINES and FULL_BASELINES from the new PC record: the targets are 200/200, 226/226, 160/160, 534/534 and 1458/1458, or the alternates Lee accepts. Exit: a green full gate on the result, and item 41 done. | 41 | C10 | — | open |
| C12 | **Soft high-via-cost renegotiation (2.5x/1.6x), unroutable pruning, and bad-pass rollback**<br>Merged in #226 (405da094) and qualified across all 29 boards x 4 configs = 116 KiCad 10.0.9 round-trips in #258 (713f881e, item 87 done 2026-12-16): 0/116 new DRC, 6/6 1t==32t PASS — --via-renegotiate DROP (0/41 commits, +3.08% exp), --pass-rollback PROMOTE CANDIDATE (+7 on haasoscope_pro_max_test, 0/29 regressions, +0.14% exp), --prune-unroutable KEEP as opt-in (+12 net, orangecrab -8, +8.01% exp), combined DO NOT BUNDLE. | 87 | S8 | — | done |

### K · KRT boards

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| K1 | **Classify the 1,045 open connections on the KRT boards**<br>Merged in #154 (e03d5fbd): extended tools/gap_report.py to classify all 1,045 open KRT connections on krt-boards/0008 (666 boxed-in, 202 no-terminal, 80 fine-pitch, 68 congestion, 29 no-blocker, 0 indeterminate). | proposed | — | — | done |
| K2 | **Fix the leading KRT causes, one pull request per cause**<br>In progress: Cause #1 (boxed-in SMD/BGA pad access) merged in #168 (33ab055b, +190 KRT); Cause #2 (no-terminal off-grid access + wide-class neck-down) merged in #198 (ab7b391f, +102 KRT, tigard 290/290); Cause #3 (fine-pitch pad access) merged in #235 (bea368c7, +40 KRT to 3,932/4,688, pc/0025 & krt-boards/0018, 0/29 new KiCad 10.0.9 DRC). Remaining (review of 2026-12-16): 756 open on krt-boards/0019: haasoscope_pro_max_test 210, orangecrab_ext_pll 188, ulx3s 138, glasgow_revC 69, rp2350_fpga_eensy_prePlane 46, the four fb_t2q boards 90, watchy 14, esp_prog 1. PR #263 supplies the updated ledger. Item 127 checks it against main and tests pad access with exact geometry before choosing the next cause. | proposed | K1 | — | in progress |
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
| R6 | **Test directional escape lanes and ordered bus fan-outs**<br>Merged in #223 (5a6b2f42, item 55 done 2026-12-16): opt-in directional escape lanes and ordered bus fan-outs (--escape-lanes) with BGA/connector/backplane tests and unchanged default routing. | 55 | C9, E4 | — | done |
| R7 | **Go or no-go on a GPU filter for gridless candidates**<br>Item 19 closed as a no-go (#118, #133), and R2 (#176) confirmed per-decision batches of 7–11 (wave median 20–104) — no-go stands unless lockstep multi-net batches >= 2,048 arise on large multi-thousand-net boards. | 19 (closed) | R2, M2 | — | conditional |

### P · Plugin and harness

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| P1 | **Prove the plugin edit loop in KiCad's window**<br>Old step 05; the rehearsal on a public board merged in #94. On one of Lee's boards in the visible KiCad 10 editor: move a part, choose Re-route selected parts, time it to a reviewable board, undo once. Exit: under 10 seconds and one undo, recorded with the board and the edit; item 7 done. | 7 | — | — | waiting for Lee |
| P2 | **Preview a route in KiCad before applying it**<br>Merged in #162 (e12416c5, plan item 63): kicad_plugin/hyperroute_ipc/route_preview.py copy-based KiCad preview with zone refill, DRC and pad-group diff, Apply stale-board guard and single undo. | 63 | E3 | — | done |
| P3 | **Answer why a selected pad is open**<br>Merged in #172 (508446d4, plan item 62): kicad_plugin/hyperroute_ipc/pad_explain.py selected-pad explanations, path-free shareable findings, stale-revision detection and tools/board_fact_verify.py. | 62 | E1, E3, P2, D1 | — | done |
| P4 | **Remove SWIG from the harness path**<br>Merged in #212 (8a723a95, item 18 done 2026-12-16): SWIG-free pure-Python + kicad-cli harness backend (tools/kicad_noswig.py) with round-trip parity tests; remaining compare_routes/connectivity_score migration tracked in item 89. | 18 | P1 | — | done |
| P5 | **Live browser routing viewer (--live)**<br>Merged in #207 (6014c36e, item 85 done 2026-12-16): embedded zero-dependency 127.0.0.1 HTTP/SSE canvas viewer (--live[=PORT]) with live traces/airlines, pass charts, layer toggles, net highlight, interactive Stop-keep-best, loopback tests, and bit-identical .ses output. | 85 | — | — | done |
| P6 | **Best-so-far checkpoints, graceful Ctrl+C, watchdog, and --initial-session resume**<br>Merged in #209 (06a74542, item 86 done 2026-12-16): atomic best-so-far checkpoints, signal-safe SIGINT/SIGTERM flush, 30 s active stage/net watchdog, and --initial-session resume with unit + KiCad round-trip tests and byte-identical defaults. | 86 | — | — | done |

### W · Power and current

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| W1 | **Settle the current contract's open choices**<br>Settled by Lee on 2026-12-15 in docs/POWER_CURRENT.md: opt-in --auto-planes + --plane NET:LAYER; whole-board + multi-net split inner planes + local pours; geometric/rail selection paired with IPC-2152 (10 C rise, native KiCadStackup thickness_um with flagged 1 oz / 0.5 oz fallback); native (zone ...) thermal reliefs / solid-connect, off-layer stubs + power vias (--plane-share R), and automated KiCad 10.0.8 refill + DRC. Unblocks W2, W3, and Wave 1 priority step W6. | 17 | — | — | done |
| W2 | **Estimate track width from current before routing**<br>Merged in #208 (a7a70aef, 2026-12-16): IPC-2152 per-layer copper-weight ampacity estimator and calibration in src/current_sizing.cpp with explicit assumptions and hard width-floor preservation. | 17 | W1 | — | done |
| W3 | **Choose copper from design current**<br>Merged across #210 (c1a0c8af), #225 (ab1284d6), and #240 (c72a115f, 2026-12-16): IPC-2152 copper-weight sizing, multi-via taps, automatic power/split planes, --obstacle-zones, post-refill thermal auditor, and production hardening with unchanged defaults when no current is supplied. | 17 | W1, W2 | — | done |
| W4 | **Admit Lee's board corpus**<br>Old step 31. One private board has a trial record (#115). Lee supplies the rest, their rules, permission, and currents known from elsewhere. Exit: provenance and hashes recorded, each board round-tripped with zero new DRC, every gap mapped to an item. | 5 | — | — | waiting for Lee |
| W5 | **Verify power copper after refill on Lee's boards**<br>Old step 33. Refill in KiCad and check isolated pads, the narrowest routed copper, vias and pour bottlenecks against the given currents. Exit: zero new DRC, no connection narrower than its current needs, and item 17 done. | 17 | W3, W4 | — | open |
| W6 | **Automatic native power planes and split planes (--auto-planes / --plane-share)**<br>Merged across #210 (c1a0c8af), #222 (bf3faddc), #225 (ab1284d6), and #240 (c72a115f, item 68 done 2026-12-16): opt-in --auto-planes, --plane NET:LAYER, split planes, --plane-share R, native KiCad 10 zone I/O, pico-ice & ESP32-C3-DevKit-Lipo validation, stitching/return vias, --obstacle-zones, and P0-1..P2-7 production hardening. | 68 | W1 | — | done |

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
| V1 | **Qualify the v0.2 release candidate**<br>Old step 39. Items 19, 21 and 26 are done. Item 20 still needs the live plugin check (P1, item 7) and the packaging, CI and fuzzing fixes (item 88). Build the six archives, install the packaged plugin on a clean Windows with KiCad 10, check the changelog, the bundled README and the version. Exit: a green full gate and a green release dry run at one commit, and the five KRT files with no stated licence reviewed before anything public. | 20 | H1, H4, P1 | S8, C11, P4 | open |
| V2 | **Hand the verified tag to Lee**<br>Old step 40. Give Lee the commit, both run links and the archive evidence. Lee tags v0.2.0. Exit: the tag and its assets recorded, and item 20 done. | 20 | V1 | — | waiting for Lee |

### T · Placement with thermals

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| T1 | **Round-trip placement without moving parts**<br>Merged in #233 (a246bffe, item 42 done 2026-12-16): placement board I/O, part classification, KiCad group/sheet preservation, and lossless write-back in src/placement_io.cpp with unchanged --place off sessions. | 42 | D1 | V2, C11, W5, S15 | done |
| T2 | **Fetch and cache part data in the run**<br>Merged in #241 (984a41a6, item 43 done 2026-12-16): part data lookup, provenance tracking, and deterministic local cache in src/part_data.cpp with offline tests and zero network calls when placement is off. | 43 | T1 | — | done |
| T3 | **Infer branch currents and part power**<br>Merged in #242 (b6caad66, item 44 done 2026-12-16): circuit-inferred per-connection design current & per-part power model with derivation chains and overrides in src/current_infer.cpp. | 44 | T2 | — | done |
| T4 | **Verify the thermal and DC solver**<br>Merged in #234 (21298e68, item 45 done 2026-12-16): coupled steady-state DC IR-drop, multi-layer thermal solver, closed-form verification, and min-cut bottleneck analyzer in src/thermal_dc.cpp with simulated labels. | 45 | T1 | — | done |
| T5 | **Place parts with hard constraints**<br>Merged in #237 (0575ea92) and #251 (cc77bd42, item 46 done 2026-12-16): deterministic analytical global placer, legalizer (incl. PlacerMode::Missing fix), refiner, floorplan schema, and unified CLI wiring. | 46 | T1 | — | done |
| T6 | **Test power and digital region weights**<br>Merged in #236 (23ab36c1, item 47 done 2026-12-16): functional-region & net classification, placement rule synthesis, and deterministic SVG floorplan preview in src/region_infer.cpp. | 47 | T3, T5 | — | done |
| T7 | **Check thermal placement rankings**<br>Merged in #244 (8f22ce48, item 48 done 2026-12-16): superposed thermal kernel, full-solver correction, and inductor/capacitor derating benchmark in src/thermal_placement.cpp. | 48 | T3, T4, T5 | — | done |
| T8 | **Score placement alternatives by routing them**<br>Merged in #238 (cd9c75dd, item 61 done 2026-12-16): zero-SWIG route-scored placement evaluator in tools/placement_eval.py with LED orientation and reference-free block-vs-flat evaluation. | 61 | T5, E1, E4 | — | done |
| T9 | **Close the place, route and solve loop**<br>Merged in #250 (92513140) and #251 (cc77bd42, item 49 done 2026-12-16): closed-loop place-route-solve-verify over real copper in src/place_route_loop.cpp with unified CLI wiring. | 49 | W5, T6, T7 | — | done |
| T10 | **Qualify the integrated workflow**<br>Merged in #250 (92513140) and #251 (cc77bd42, item 49 done 2026-12-16): integrated workflow tests, copper-weight width feedback, simulated thermal labeling, and unified CLI qualification. | 49 | T9 | — | done |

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
| 31 | S14, S15 | 79 to 82 | MC7 to MC10 |
| 32 | M4 | 83, 84 | GPU1, GPU2 |
| 39 | C3, S11 | 68 | W6 |
| 40 | C2, M5, S1, S11, S12 | 85 · 86 · 87 | P5 · P6 · C12 |
| No item yet | K1, K2, R1 to R5 | 19 (closed) | R7 |

## Branches on 13 December

- **Deleted, because their tip is on `main` or inside the head of a merged pull request:** 123 local branches and six remote ones (`ci/coverage-parallel-tests`, `docs/physical-analogies-sources`, `evidence/pr104-full-gate-9b482fe`, `feature/dense-negotiation`, `feature/quality`, `test/segments-intersect-and-status`). Fourteen more merged local branches are checked out in worktrees and were left.
- **No branch earned a pull request.** The 36 `evidence/*` and nine `experiment/*` branches hold hosted-run scaffolding and rejected candidates whose findings are under `bench/sweeps`. `archive/item-30-integer-costs` and `wip/item-24-study-data` are archives kept on purpose. Seven are superseded: the four fixes of `item-7-ipc-plugin`'s last commit are on `main` in another form, `t3/gpu-accelerated-astar-research` (#129, closed) landed through #135, `item-34-large-pages` through #65, `feature/track-pcb-routing` through #23, and `docs/item12-archive-status`, `feature/split-router` and `wip/items-1-2` hold only status text and work that later pull requests replaced.
- **Two local branches were never pushed and stay local:** `item-5-mps-controller-trial` and its review, the first drafts of the private-board trial that #115 records.
- **Archived in #145 and cleaned up on `origin` (Step H3 closed 2026-12-15):** #145 gathered the 215 unique files (7.0 MB) of all 54 unmerged remote branches under `bench/sweeps/2026-12-13_unmerged-branches/` and preserved the 269 commits of the 51 shared-history branches in PR #145's head (`354670e`). Those 51 remote branches were deleted from `origin`, and on 15 December the remaining three separate-root branches were preserved as tags `archive/feature-split-router` (`52ae434e`), `archive/feature-track-pcb-routing` (`6ee752ed`), and `archive/wip-items-1-2` (`e10c8842`) and deleted from `origin` (closing decision 8 and Step `H3`).

Review scope: the repository at `713f881e` (originally reviewed at `c419703` in #143; reconciled through #258 + reopened #179 — 113 PRs merged in the 13–16 December sprint), its records, every pull request and issue, and every branch. No router was run, no board was routed and nothing was timed for this review.
