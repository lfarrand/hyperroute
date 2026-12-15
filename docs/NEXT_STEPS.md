# HyperRoute: the next steps

[Open the dependency graph](NEXT_STEPS.html). Review of `main` at `c76daf1b`, 15 December 2026 (evening; first written at `c419703` in #143; updated through #204 and open PR #205 — 58 PRs merged in the 13–15 December sprint). This page is the queue of work. It replaces the [50-step roadmap](NEXT_50.md) and its speed queue (S1 to S6), which stay as history. The numbered plan, [PLAN.md](PLAN.md), still holds each item's reasons, tests and **Done when**: a step here names the plan item it serves. A step fits one pull request or one decision. Its prefix is its lane and its number is a name, not an order.

## Where the project stands

Both default-settings suites were re-recorded on Lee's PC on 15 December in an exclusive slot under the Step M2 timing protocol (ordinary pages) after Step K2 Cause #2 (#198, `plan_no_terminal_pad_access()` + wide-class neck-down) landed on `main` (`pc/0021` / `krt-boards/0014`). On 15 December afternoon/evening, #202 (CI speedup), #203 (docs reconciliation + Phase P), and #204 (Step S13 `--global-route` 48-run 8-demo re-measurement) merged, while PR #205 completed Step S14 (`1×–16×` tiled-`video` two-level scaling, `0` new DRC on `17/17` boards, closing item 31 / Step S15 **NO-GO** on a 3rd coarse level). Lee settled every pending policy/architectural decision (`W1`, `S8`, `C9`, `S13`, `S12`, `C4`, `H3`, `M4`), dropped the obsolete KRT DRC exception in `AGENTS.md`, prioritized **Automatic Power Planes (`W6` / item 68, `W2` / item 17, item 65 zone slice)** to the top of Wave 1, and approved adding clean-room steps **`P5` (item 85)**, **`P6` (item 86)**, and **`C12` (item 87)** from `fastroute` and `metalrouter`. Only **3 physical/human steps (`P1`, `W4`, `V2`)** remain waiting on Lee.

| Suite | Measure | After #112 (`pc/0015`, `krt-boards/0008`) | After C6 #157 (`pc/0018`, `krt-boards/0011`) | Current `main` (`pc/0021`, `krt-boards/0014`) |
|---|---|---:|---:|---:|
| 8 demos | Connected, by KiCad | 2,792 / 2,835 | 2,798 / 2,835 | **2,798 / 2,835** (`=`) |
| | Vias | 1,407 | 1,309 | **1,309** (`=`) |
| | Expansions | 1,320 M | 1,333 M | 1,333 M |
| | Router seconds | 638.1 | 324.1 | **388.7** |
| 21 KRT boards | Connected, by KiCad | 3,643 / 4,688 | 3,849 / 4,688 | **3,951 / 4,688** (`+102` vs `krt/0011`) |
| | Vias | 1,464 | 1,575 | **1,691** (`+116` vs `krt/0011`) |
| | Router seconds | 509.3 | 506.5 | **918.7** |
| All 29 | New DRC violations | 0 | 0 | **0** |

The `pc/0015` seconds were recorded while the PC was in use; `pc/0018`, `pc/0021`, `krt-boards/0011` and `krt-boards/0014` are exclusive-slot ordinary-page records under Step M2 (single-run record seconds; see Step S4 #182, Step S5 #184, Step M3 #185/#196, Step C7 #186, Step MC1 #187, Step MC2 #194, Hybrid Step MC3b / C8–C9 #196, and Step MC6(a) / MC5 #201 for interleaved A/B timings).

- **Open on the demos, 37 (down from 43 after C3 #164):** `video` 29, `coldfire` 3, `interf_u` 3, `StickHub` 2 (and C6 #157 cut 114 demo vias vs `pc/0017` / 98 vs `pc/0016` with 4-stage `pull_tight` and `#144` copper audit; `pc/0021` matches `pc/0018` identically on all 8 demos). The other four demos are complete. With `--escape-planner`, `coldfire` reaches 534 of 534 (Step C7 #186 / C8 #192).
- **Open on the KRT boards, 737 (down from 1,045 after K2 Cause #1 #168, C3 #164, and K2 Cause #2 #198):** `boxed-in` fell from 666 to 247 (#168), `no-terminal` fell from 202 to 41 (`-79.7%`, #198: `haasoscope +28`, `rp2350 +25`, `tigard +23` to `290/290`, `watchy +19`, `orangecrab +7`), and `fb_t2q_*` pre-smooth `no-blocker` fell from 29 to 0. **Ten KRT boards are now complete** (up from 9).

## What changed the plan

- **#112 bought 206 connections and the price is not yet measured.** The search and the conflict check now agree, which closed 88 connections on the demos and 118 on the KRT boards. The same records show 3.6 times the router seconds on the demos and 358 more vias. Lee accepted interf_u at 197 of 200 and the extra expansions on video. What an expansion now costs, and why the vias rose, are steps M5, S1 and C6.
- **The largest known speed gain is merged and switched off.** `--wide-batch` (item 64, #128) measured 3.36 times faster over 29 boards and 81 more connections before #112 and #113. It has no record on current `main`, loses connections on interf_u, and repair is not yet parallel. Steps S5 to S8 take it to a decision; S9 and S10 use it to judge items 12 and 13.
- **Timing on the PC has a known noise floor and a known defect.** The affinity study (#134) reached 0.73% calibration noise with ordinary pages, and found that Windows backed only 66.6% of the bytes with large pages. Steps M1 to M3.
- **Nothing says why 1,045 KRT connections are open.** The cause ledger covers the demos only. Step K1 extends it, and K2 fixes what it finds.
- **The planner's hardest bar is met.** Coldfire with `--escape-planner` is at 534 of 534. Steps C7 to C9 re-measure the rest and put the default to Lee.
- **The research notes of #135 give replay tests that need no new router.** Steps R1 to R5. Item 19 stays closed: R7 reopens a GPU question only if R2 produces batches large enough to matter.
- **Issue #139** holds three follow-ups to the DSN and grid fixes of #138. Steps H4 and H5.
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

**56 of 93 steps are done** across **14 lanes** (entire **H**, **M**, **E**, and **D** lanes plus all six Phase O **MC1–MC6** steps complete; **S1–S7/S9–S11/S13–S15**, **C1–C4/C6–C8**, **K1/K3**, **R1–R5**, **P2/P3**, **W1** done), **1 is in progress** (**K2**: Causes #1–#2 merged, `fine-pitch` & `congestion` remaining), and **12 non-placement open steps are ready on needs** (**W6**, **W2**, **S8**, **C9**, **S12**, **C5**, **MC7**, **MC8**, **MC9**, **GPU1**, **P5**, **P6**; **T1** stays held by decision 40):

1. **TOP WAVE 1 PRIORITY — Automatic Power Planes: Step W6 (`--auto-planes` / `--plane-share`, Plan item 68) + Step W2 (Plan item 17) + item 65 zone slice:** `W1` is settled by Lee (`docs/POWER_CURRENT.md`). Deliver opt-in native KiCad whole-board + multi-net split inner planes + local power pours (`--auto-planes`, `--plane NET:LAYER`, `--plane-share R`), IPC-2152 sizing (`10 °C` rise, native stackup `thickness_um`), thermal reliefs / solid-connect, and automated KiCad `10.0.8` refill + DRC (`0` isolated/starved pads, `0` new DRC).
2. **APPROVED BY LEE — Output-changing default promotions (land ONE at a time with PC records):** **Step S8** (`--wide-batch` default, item 64 — `video 4.40×`, `0/29` new DRC), **Step S12** (`M = 40M` sequential negotiation stop rule, item 40), and **Step C9** (`--escape-planner` default, item 15 — `coldfire 534/534`, `+9` clean demo connections, `+10.92%` vias, `0` new DRC).
3. **Ready to start now — Phase P compute, completion, and clean-room UX:** **MC7** (parallel/AVX-512/cached backward-heuristic rekey + segmented `(min,+)` scan), **MC8** (two-CCD ForkGraph spatial job ownership + AVX-512 neighbor generation), **MC9** (unblocked by closed `S14` and prioritized ahead of `GPU1` to attack `60.8%–70.6%` serial `endgame + second_chance` and `16 -> 7` worker throttling on `16×`), **C5** (unblocked by Lee's `C4` approval of a 3rd bounded regional-repair candidate), **K2** Cause #3 (`fine-pitch` / `congestion`), **P5** (live browser routing viewer `--live[=PORT]`, item 85), **P6** (atomic checkpoints, graceful `Ctrl+C`, watchdog, `--initial-session`, item 86), and **GPU1** (ordered after `MC9`).
4. **Waiting for Lee — ONLY 3 physical/human steps remain:** **P1** (KiCad GUI edit loop), **W4** (Lee's private board corpus), and **V2** (tag `v0.2.0`, waiting on `V1`).

## Waiting for Lee

| Step | What is needed |
|---|---|
| P1 | Prove the plugin edit loop in KiCad's window |
| W4 | Admit Lee's board corpus |
| V2 | Hand the verified tag to Lee |

All seven architectural/policy decisions (`H3`, `M4`, `S8`, `S12`, `C4`, `C9`, `W1`, plus `S13`/`S14`/`S15` and the `AGENTS.md` KRT DRC exception) were settled on 15 December 2026 (`H3`, `M4`, `C4`, `W1`, `S13`, `S14`, `S15` are now `done`; `S8`, `S12`, `C9` are `open` and approved for implementation). Lee also sets the bar for any demo board that cannot be shown completable once `C10` reports (decision 33).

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
| S2 | **Cut repeated tree scans in route_connection**<br>Completed and evaluated in S4 (#182, candidate PR #179 closed): cut dist_to_pad by 92.4% with 29/29 SHA-256 identity, but rejected under S4 Criterion 6 due to a resolved +3.89% slowdown on video (branch step-s2-tree-scans retained for reference). | none | M5 | — | done |
| S3 | **Cut radix-heap refill work**<br>Merged in #180 (e9972f19): base-16 monotone RadixHeap with inline per-bucket minimum tracking (-100% min-scan, -42.3% multi refills, -44.4% keys moved); qualified KEEP in S4 (#182) at 1.038x (-3.62%) across all 29 boards with 29/29 SHA-256 identity and 0 slowdowns. | none | M5 | — | done |
| S4 | **Qualify each exact candidate on all 29 boards**<br>Merged in #182 (de30bff3): 424 exclusive-slot timed runs across all 29 boards under the M2 protocol with 29/29 SHA-256 + expansion identity and 0 new KiCad 10.0.8 DRC — KEEP S1 (#181, 1.525x), KEEP S3 (#180, 1.038x), REJECT S2 (#179, +3.89% video slowdown). | none | M2 | S1, S2, S3, M4 | done |
| S5 | **Record --wide-batch on all 29 boards on current main**<br>Merged in #184 (3ee6f87c): pc/0019 (2,780/2,835, 1,285 vias, 0 new DRC) and krt-boards/0012 (3,786/4,688, 1,525 vias, 6 new copper_edge_clearance DRC on watchy); 29/29 1t==8t==32t SHA-256 PASS; interleaved M2 A/B video 2.73x (139.05 s vs 379.85 s, capped at 4 workers by 2 GiB scratch), coldfire 1.31x, interf_u 1.19x; flagged watchy 6-DRC blocker and 10 boards below default routed floor for S7. | 64 | M2 | — | done |
| S6 | **Run rip-up repair's attempts in parallel**<br>Merged in #146 (b63bff81): parallel rip-up repair under --wide-batch with per-worker sparse RepairOverlay, deterministic fixed-order commit across 1t/4t/8t, and byte-identical default routing; 29-board --wide-batch timing follows in S5/S10. | 64 | — | — | done |
| S7 | **Hold every routed floor under --wide-batch**<br>Merged in #191 (f296b042): fixed board cutout edge-clearance enforcement in src/obstacles.cpp (0 new KiCad 10.0.8 DRC across all 29/29 boards under --wide-batch, down from 6 on watchy, and 0 on watchy under --escape-planner, down from 7; default routing bit-identical on BASELINES and test_golden). Raised --wide-batch default --max-iterations 14->20 with best-conflict-pass restoration in src/router_negotiate.cpp and chunked penalised second-chance waves with interference-filtered retries in src/router_endgame.cpp: recovered +33 connections vs S5 (6,599/7,523 vs 6,566; demos 2,792/2,835 +12 with 7/8 at or above default: StickHub 224 recovered, interf_u 198 +1, coldfire 533 +2, video 1,420 +10; KRT 3,807/4,688 +21: glasgow_revC +10, ulx3s +8, fb_t2q_pairs2 +6; -105 vias vs default), 1t==8t==16t SHA-256 PASS, and signed 9-board remaining trade list recorded in bench/sweeps/2026-12-14_s7-wide-batch-drc-floors/README.md for S8. | 64 | S5 | — | done |
| S8 | **Decide the wide-batch default**<br>Approved by Lee on 2026-12-15 (ready to implement in Wave 1 — S5 #184, S6 #146, S7 #191, MC2 #190/#194, MC3 #193/#196 done): promote --wide-batch to default (video 4.40x / 64.43 s at default 2 GiB, 0/29 new KiCad 10.0.8 DRC, 100% 1t==8t==16t==32t determinism, 7/8 demos at/above default, accepting the signed 9-board trade list). Exit: --wide-batch enabled by default, BASELINES, FULL_BASELINES, golden hashes and both PC records updated, and item 64 closed. | 64 | S5, S6, S7 | MC2 | open |
| S9 | **Judge item 12 at eight threads**<br>Merged in #187 (7d131e35), refined by S7 (#191) and MC3 (#193/#196): exclusive-PC pinned scaling on video measured 3.43x negotiation capped at 2 GiB (4w), 5.01x uncapped at 8w (83.66->16.69 s, MET) and 5.86x at 16w with -36.57% expansions (MET); S7 cut video routed deficit from -19 to -9 (1,420/1,458, -26.53% exp) and hybrid MC3 unlocked 16w inside default 2 GiB. Item 12 closed 2026-12-15 with figures; remaining -9 trade handed to Lee in S8. | 12 | S5 | — | done |
| S10 | **Judge item 13 with batched late phases**<br>Merged in #187 (7d131e35) and re-scored after MC2 (#190) in #194 (842c6d68): full late phases 8t vs 1t rose from 1.29x coldfire / 1.69x video pre-MC2 to 2.54x coldfire (11.61->4.57 s) and 2.11x video (84.11->39.87 s) post-MC2 — closed short of 3.0x due to serial endgame (14.52 s on video) and narrow late tails. Item 13 closed short 2026-12-15; solo single-net A* scaling moves to MC5 (item 77). | 13 | S5, S6 | — | done |
| S11 | **Price the negotiation tail**<br>Merged in #171 (5785ea15): tools/tail_pricing.py marginal-yield curves and Decision 32 stop-rule menu on video and coldfire; M5 (#175) translated M=40M (0 lost) to 384.1 s (-28.0%) and M=20M (-2 lost) to 324.0 s (-39.3%) for Lee to pick in S12. | 39, 40 | M5 | — | done |
| S12 | **Apply the stop rule Lee picks**<br>Approved by Lee on 2026-12-15: apply the M = 40M sequential negotiation stop rule from S11 (#171) / M5 (#175) (0 lost connections on video). Output changes, so it lands alone with both records. Exit: M = 40M active for sequential negotiation, every protected floor held, zero new DRC on all 29 boards, baselines updated. | 40 | S11 | — | open |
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
| MC7 | **Parallel, AVX-512, and cached backward-heuristic rekey**<br>Attack the measured 29.9%–34.6% CoarseHeuristic (B=4) + FineBackwardHeuristic rekey wall left after MC5 via exact direction-free (bend_cost == 0) Q=8 parallel/dual-CCD backward build (Orionet stopping bound), destination-owned AVX-512 active-tile relaxation inside 32x32 tiles (including evaluating metalrouter's segmented (min,+) horizontal prefix scan on 16-lane Zen 5 AVX-512), and monotonic-tightening admissible field caching across rip-up retries. Exit: >= 2.0x faster backward-heuristic build (or >= 20% total solo >= 100K search reduction on top of MC5) on video and coldfire, 1t==8t==16t bit-identical, 0 new KiCad 10.0.8 DRC. | 79 | MC5 | — | open |
| MC8 | **Two-CCD spatial job ownership (ForkGraph) and AVX-512 neighbor generation**<br>Discover symmetric dual-96 MiB CCD masks via GetLogicalProcessorInformationEx(RelationCache), spatially partition --wide-batch and layer-change reroute waves into two CCD-local job domains (ForkGraph pattern) while keeping logical wave boundaries and canonical commits unchanged (29/29 SHA-256 bit-identical), plus screen single-pop 8/10-lane AVX-512 neighbor candidate generation inside the shipped inline-min RadixHeap. Exit: >= 8% resolved Step M2 interleaved speedup on video/ulx3s --wide-batch (and 4x tiled video), 29/29 SHA-256 bit-identical, 0 new DRC. | 80 | MC3 | — | open |
| MC9 | **Fixed-tree Region-Based Net Decomposition (RND) with exact-clearance portals**<br>Unblocked by S14 (PR #205) and prioritized ahead of GPU1: S14 16x telemetry exposed 60.8%–70.6% serial endgame+second_chance and 2 GiB scratch throttling workers 16->7 despite 701 MiB paged slabs (53K–81K slab_frees). Split long multi-terminal/board-spanning nets across a fixed thread-count-independent region tree (Kos/Stojilovic/Betz ICFPT 2024, RND FPGA 2026, ParaDRo) at exact-clearance portals, parallelize serial endgame/second_chance, and size worker cap against actual slab working set. Exit: >= 1.5x end-to-end speedup over --wide-batch on 4x/8x/16x tiled video, 0 new KiCad 10.0.8 DRC, <= 0 routed loss, 1t==8t==16t bit-identical. | 81 | S14 | MC8 | open |
| MC10 | **uProf IBS miss profile, conditional AMAC vs SMT, and CP-SAT conflict repair**<br>Profile L2/L3/DRAM stalls on Ryzen 9 9950X3D2 (video and 4x/8x tiled video) with AMD uProf IBS; if DRAM stalls > 25%, benchmark an allocation-free manual AMAC state machine (GastCoCo-style prefetch + 2–4 contexts/core) head-to-head against 32T SMT; separately evaluate minimal UNSAT-core (SATRoute) + deterministic interleave_search CP-SAT local conflict-zone repair (5–20 nets) certified by HyperRoute's exact continuous clearance verifier for Step C4/C5. Exit: AMAC beats sequential and 32T SMT with 29/29 bit-identity (or closes NO-GO if L3 absorbs misses); CP-SAT closes stubborn coupled opens with 0 new DRC and 1t==Nt determinism. | 82 | MC8 | S14 | open |

### GPU · Scoped GPU compute

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| GPU1 | **CPU-authoritative bulk GPU conflict-graph corridor/track MIS and candidate scoring**<br>Unblocked by S14 (PR #205: pass-1 concurrency crosses >= 2,048 at 8x [2,968] and 16x [5,936], 1,038–1,225 avg/batch), ordered after MC9 because 60.8%–70.6% of 16x time sits in serial endgame+second_chance. Strictly CPU-authoritative, GPU-advisory on RX 9070 XT (<= 2 s WDDM TDR chunks, fixed-point scoring, CPU canonical tie-break + exact clearance + KiCad DRC; never reviving item 19's 6 killed fine-grid families). Exit: < 49.5 s (>= 10% below 55 s 16C CPU wide-batch) on video OR >= 1.25x end-to-end speedup on 8x/16x tiled video (all sync + DRC included), 0 new DRC, 1t==16t identical; otherwise record NO-GO. | 83 | S14, M2 | MC9 | open |
| GPU2 | **Batched GPU dense BGA escape and multi-layer assignment macros**<br>CPU-authoritative, GPU-advisory batching on RX 9070 XT of dense multi-BGA escape candidates (CERT GLSVLSI 2026 pattern) and performance-driven multi-layer assignment (GAP-LA) for future 8–16-layer multi-BGA server/FPGA carrier boards (>= 5,000 nets). Exit: >= 1.5x end-to-end speedup over multi-threaded CPU escape/layer assignment on multi-BGA boards with >= escape completion, 0 new DRC, deterministic output; otherwise record NO-GO. | 84 | R6, W4 | — | open |

### C · Finish the demos

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| C1 | **Refresh the cause ledger for the 43 open demo connections**<br>Merged in #147 (ce3f3a72): refreshed cause ledger for all 43 open demo connections on pc/0015; reverse-only class confirmed empty. | 38, 41 | — | — | done |
| C2 | **Close item 40**<br>Merged in #161 (30798399): closed plan item 40 with post-pull-tight --explain-unrouted and 8-demo self_check (including video) with 0 failures. | 40 | C1 | S11 | done |
| C3 | **Close or re-scope item 39**<br>Merged in #164 (652045bc, plan item 39): clean-component retention and bounded exact-hard starved clear-path recovery with pc/0017 (2,798/2,835, +6 demos, +0.229% exp) and krt-boards/0010 (3,850/4,688, +17 KRT vs krt-boards/0009, +23 total across 29 boards), 0 new DRC on all 29 boards. | 39 | C1 | — | done |
| C4 | **Choose the next move on regional repair**<br>Settled by Lee on 2026-12-15: approved funding a third bounded regional-repair candidate (moving to C5 and bounded deterministic CP-SAT / UNSAT-core repair in MC10). Target bars remain interf_u 200/200 and StickHub 226/226 with 0 new DRC. | 14 | C1 | — | done |
| C5 | **Repair an open connection inside a witnessed neighbourhood**<br>Try a small fixed set of legal approaches around the affected pads before a whole-net search, with frozen copper as an obstacle during the search. Check the width floor on every moved or inserted segment: Waffle's shove gained 19 connections on OrangeCrab and added 23 width errors. Exit: the native-verified StickHub repair, its blocked companion rejected, and both arms compared on all 29 boards. | 53 | C4, E3 | — | open |
| C6 | **Explain the via rise after #112 and finish item 16**<br>Merged in #157 (73110c89, plan item 16): explained #112 +358 via rise, shipped 4-tier via reduction, 4-stage pull-tight and #144 final-copper audit with pc/0018 (2,798/2,835, 1,309 vias -114/-8.01% vs pc/0017, 324.1 s) and krt-boards/0011 (3,849/4,688, 1,575 vias -159/-9.17% vs krt-boards/0010, 506.5 s; -273 vias combined), 0 new DRC on all 29 boards. | 16 | — | — | done |
| C7 | **Re-measure the escape planner on both suites**<br>Merged in #186 (c818e5cb, items 15 and 29): pc/0020 (2,799/2,835, coldfire 534/534 PASS, video -2, 1,791 vias +36.82% FAIL, 0 demo DRC) and krt-boards/0013 (orangecrab/ulx3s fixed at 0 DRC, watchy 7 copper_edge_clearance DRC FAIL, haasoscope 1,200 s timeout FAIL); interleaved A/B video 2.60x slower FAIL; Step C8 pad_map.json saved. | 15, 29 | — | — | done |
| C8 | **Improve access to fine-pitch pads**<br>Merged in #192 (9476c0f0) and timed in #196 (2b50986d): selective 4-sided hollow QFP filter + gap <= w_def_ + dead-end 1-layer via omission gives coldfire 534/534 (354 vias), video 1,435/1,458 (+6 / -320 vias / -57.4% exp vs C7), 8-demo vias +10.92% <= +15%, haasoscope completes (318/544), 0 new DRC across 8 demos + 5 key KRT; #196 measured exclusive video M2 A/B 1.189x (+18.88%), delivering a 3/4 Step C9 scorecard for Lee. | 15 | C1, C7 | R4 | done |
| C9 | **Decide the planner default**<br>Approved by Lee on 2026-12-15 (decision 4, C8 #192 + M2 A/B #196 done): promote --escape-planner to default (coldfire 534/534, 8-demo vias +10.92% <= +15%, 0 new DRC / no timeout across 8 demos + 5 key KRT; video 1.189x accepted for +6 video / +9 demo connections). Lands one output-changing PR at a time after S8 / S12. Exit: --escape-planner enabled by default with updated baselines, golden hashes and both PC records, and item 15 planner promotion closed. | 15 | C7, C8 | C6 | open |
| C10 | **Account for every remaining demo gap**<br>Old step 29. At default settings compare KiCad's opens with the ledger. For each one left, add a reproducing fixture and a fix, or give the physical evidence and the board-specific bar Lee must set (decision 33). Exit: every open connection on the eight demos accounted for. | 41 | C2, C3, C4, C9 | C5 | open |
| C11 | **Raise the proven floors and re-run the full gate**<br>Old step 30. Set BASELINES and FULL_BASELINES from the new PC record: the targets are 200/200, 226/226, 160/160, 534/534 and 1458/1458, or the alternates Lee accepts. Exit: a green full gate on the result, and item 41 done. | 41 | C10 | — | open |
| C12 | **Soft high-via-cost renegotiation (2.5x/1.6x), unroutable pruning, and bad-pass rollback**<br>Clean-room enhancements audited from metalrouter and fastroute (item 87): post-negotiation multi-net soft renegotiation of via-bearing connections at 2.5x (fallback 1.6x) via cost (kept only if routed >= best, vias < best, 0 conflicts, 0 new DRC), plus solo-board unroutable early-skip after 2 failures, capped whole-net rip-up per failing connection, and per-pass explosion rollback. Exit: measured on all 29 boards on Lee's PC after S8 with 0 new KiCad 10.0.8 DRC, 1t==Nt determinism, and proven via reduction or expansion savings with no routed loss. | 87 | S8 | — | open |

### K · KRT boards

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| K1 | **Classify the 1,045 open connections on the KRT boards**<br>Merged in #154 (e03d5fbd): extended tools/gap_report.py to classify all 1,045 open KRT connections on krt-boards/0008 (666 boxed-in, 202 no-terminal, 80 fine-pitch, 68 congestion, 29 no-blocker, 0 indeterminate). | proposed | — | — | done |
| K2 | **Fix the leading KRT causes, one pull request per cause**<br>In progress: Cause #1 (boxed-in SMD/BGA pad access) merged in #168 (33ab055b) with pc/0016 and krt-boards/0009 (3,833/4,688, +190 KRT routed, boxed-in 666->247, 0 new DRC); Cause #2 (no-terminal off-grid access + wide-class neck-down) merged in #198 (ab7b391f) with pc/0021 (2,798/2,835, 1,309 vias, 388.73 s) and krt-boards/0014 (3,951/4,688, +102 vs krt-boards/0011, 10/21 complete including tigard 290/290, no-terminal 202->41 [-79.7%], 0 new DRC across all 29/29 boards). Remaining: fine-pitch and congestion, one PR per cause. | proposed | K1 | — | in progress |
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
| P5 | **Live browser routing viewer (--live)**<br>Clean-room local UX audited from fastroute (item 85): zero-dependency 127.0.0.1 HTTP/SSE canvas viewer streaming live traces, airlines, pass charts, layer toggles, net highlight, and interactive Stop (keep best result). Exit: working viewer with loopback tests, bit-identical .ses output with or without --live on all 8 demos, and 0 new KiCad 10.0.8 DRC. | 85 | — | — | open |
| P6 | **Best-so-far checkpoints, graceful Ctrl+C, watchdog, and --initial-session resume**<br>Clean-room resilience audited from fastroute (item 86): atomic temp+rename checkpoints after escape/fanout and every improving pass, signal-safe SIGINT/SIGTERM best-board flush, 30 s active stage/net watchdog, and --initial-session resume. Exit: unit + KiCad round-trip tests passing with 0 new KiCad 10.0.8 DRC, 1t==Nt determinism, and byte-identical default runs when unused. | 86 | — | — | open |

### W · Power and current

| Step | Action and exit evidence | Plan item | Needs | After | Status |
|---|---|---|---|---|---|
| W1 | **Settle the current contract's open choices**<br>Settled by Lee on 2026-12-15 in docs/POWER_CURRENT.md: opt-in --auto-planes + --plane NET:LAYER; whole-board + multi-net split inner planes + local pours; geometric/rail selection paired with IPC-2152 (10 C rise, native KiCadStackup thickness_um with flagged 1 oz / 0.5 oz fallback); native (zone ...) thermal reliefs / solid-connect, off-layer stubs + power vias (--plane-share R), and automated KiCad 10.0.8 refill + DRC. Unblocks W2, W3, and Wave 1 priority step W6. | 17 | — | — | done |
| W2 | **Estimate track width from current before routing**<br>Unblocked by W1: #120 plans a width estimate for a uniform track carrying a known continuous current, and #137 a comparison with FieldCraft. Exit: independent conductor measurements that say where the estimate applies and how far it can underestimate. | 17 | W1 | — | open |
| W3 | **Choose copper from design current**<br>Old step 32 (W1 settled; waits on W2). Width, via and pour decisions from supplied per-connection currents, with an explicit path for an unknown current. Exit: the per-connection report, and routes unchanged when no current is given. | 17 | W1, W2 | — | open |
| W4 | **Admit Lee's board corpus**<br>Old step 31. One private board has a trial record (#115). Lee supplies the rest, their rules, permission, and currents known from elsewhere. Exit: provenance and hashes recorded, each board round-tripped with zero new DRC, every gap mapped to an item. | 5 | — | — | waiting for Lee |
| W5 | **Verify power copper after refill on Lee's boards**<br>Old step 33. Refill in KiCad and check isolated pads, the narrowest routed copper, vias and pour bottlenecks against the given currents. Exit: zero new DRC, no connection narrower than its current needs, and item 17 done. | 17 | W3, W4 | — | open |
| W6 | **Automatic native power planes and split planes (--auto-planes / --plane-share)**<br>TOP WAVE 1 PRIORITY (unblocked by W1; item 68 + item 65 zone slice): opt-in --auto-planes + --plane NET:LAYER emitting native KiCad (zone ...) whole-board planes, multi-net split inner planes, and local power pours with thermal reliefs / solid-connect, off-layer stubs + power vias (including metalrouter's 3-level --plane-share R clustering respecting IPC-2152 ampacity), direct plane targeting, rippable plane vias, fixed zone-stitching equivalence, and --obstacle-zones=NET_OR_CLASS. Exit: automated KiCad 10.0.8 zone refill + DRC passing with 0 isolated/starved pads and 0 new DRC, and default 29-board DSN/SES baselines byte-identical. | 68 | W1 | — | open |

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
| 31 | S14, S15 | 79 to 82 | MC7 to MC10 |
| 32 | M4 | 83, 84 | GPU1, GPU2 |
| 39 | C3, S11 | 68 | W6 |
| 40 | C2, M5, S1, S11, S12 | 85 · 86 · 87 | P5 · P6 · C12 |
| No item yet | K1, K2, R1 to R5, S1 | 19 (closed) | R7 |

## Branches on 13 December

- **Deleted, because their tip is on `main` or inside the head of a merged pull request:** 123 local branches and six remote ones (`ci/coverage-parallel-tests`, `docs/physical-analogies-sources`, `evidence/pr104-full-gate-9b482fe`, `feature/dense-negotiation`, `feature/quality`, `test/segments-intersect-and-status`). Fourteen more merged local branches are checked out in worktrees and were left.
- **No branch earned a pull request.** The 36 `evidence/*` and nine `experiment/*` branches hold hosted-run scaffolding and rejected candidates whose findings are under `bench/sweeps`. `archive/item-30-integer-costs` and `wip/item-24-study-data` are archives kept on purpose. Seven are superseded: the four fixes of `item-7-ipc-plugin`'s last commit are on `main` in another form, `t3/gpu-accelerated-astar-research` (#129, closed) landed through #135, `item-34-large-pages` through #65, `feature/track-pcb-routing` through #23, and `docs/item12-archive-status`, `feature/split-router` and `wip/items-1-2` hold only status text and work that later pull requests replaced.
- **Two local branches were never pushed and stay local:** `item-5-mps-controller-trial` and its review, the first drafts of the private-board trial that #115 records.
- **Archived in #145 and cleaned up on `origin` (Step H3 closed 2026-12-15):** #145 gathered the 215 unique files (7.0 MB) of all 54 unmerged remote branches under `bench/sweeps/2026-12-13_unmerged-branches/` and preserved the 269 commits of the 51 shared-history branches in PR #145's head (`354670e`). Those 51 remote branches were deleted from `origin`, and on 15 December the remaining three separate-root branches were preserved as tags `archive/feature-split-router` (`52ae434e`), `archive/feature-track-pcb-routing` (`6ee752ed`), and `archive/wip-items-1-2` (`e10c8842`) and deleted from `origin` (closing decision 8 and Step `H3`).

Review scope: the repository at `c76daf1b` (originally reviewed at `c419703` in #143; reconciled through #204 and open PR #205 — 58 PRs merged in the 13–15 December sprint), its records, every pull request and issue, and every branch. No router was run, no board was routed and nothing was timed for this review.
