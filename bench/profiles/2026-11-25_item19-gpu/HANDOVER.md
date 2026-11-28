# HyperRoute item 19 handover · 28 November 2026

Continue on `item-19-gpu-investigation` in the existing worktree and draft PR. Lee's target is **the identical complete video route in 41.997 seconds or less on StudyPC**, with negotiation and second chance each taking at most half their reference time. At `2c6b783` the Radeon reproduced the backward heuristic across two handoffs. The fused implementation has since passed the native Radeon correctness check below. The whole-route and phase speed targets are open. [Draft PR #118](https://github.com/lfarrand/hyperroute/pull/118) · [StudyPC reference clocks and target](native-engines/phase-disk/studypc-window-clocks.md)

The [50-item investigation plan](WORK_PLAN.md) starts at `334d405`. Its execution record identifies active lanes. Check that record before starting another experiment.

The via-mask release comparison is complete on StudyPC. All 348 ordered trials, the original 132-row recovery prefix, every logical report and session, and all 29 same-export KiCad imports verified. The fastest HIP mask video took 136.528 s, 94.531 s over the process target. Both phase targets were missed in each round. The 444 process samples identify 17 trials with overlap and 222 with unknown host status. Of five board/engine comparisons with three observed clean pairs, four had overlapping whole-process ranges and ulx3s HIP was slower. [Trial ranges, phase sums and recovery evidence](native-engines/phase-disk/studypc-via-lanes-all-board-timings.md) · [Two-suite attribution](native-engines/phase-disk/via_release_attribution.md)

The resident-search selector requires 9.72–16.87× faster suffix execution on the six reference trials, assuming free handoffs and 2× block-grid speed. The new scalar capture and C++ replay reproduce 223,692 suffix expansions and all 667,483 offers at the large penalised second-chance crossing in window 19,903. Both rekeys and the 498-node exit path matched. [Selection](native-engines/phase-disk/seed_deep_selection.md) · [Adaptive capture](native-engines/phase-disk/seed_adaptive_crossing.md) · [Compiled replay](native-engines/phase-disk/seed_adaptive_resident.md)

## Native fused result and whole-route budget, 28 November

StudyPC completed the `native-fused-bound-v2` route. The original scalar session, full non-time report, 22,410 windows, 24 device prefixes and fresh KiCad import matched. Every upload exceeded its prefix allowance, before kernel execution and return. [Native route and host clocks](native-engines/phase-disk/live-patch-frontier.md#fused-forward-lookup-on-the-rx-9070-xt)

The 3× forward and 2× block-grid model, now applied across endgame and cleanup as well, projects 53.718 s [52.864–56.721] with free causal handoffs on the three HIP trials. At the measured fused host preparation costs the model requires much longer uninterrupted execution or cheaper entry. [All six per-trial calculations](native-engines/phase-disk/studypc-whole-window-budget.md)

The final via-mask journal and redacted survey are in the release archive. Recovery produced zero orphan files. The final SHA-256 is `93b63c1202c0d8fbed88097be2926034283790f9650e39357d887535ed65aab3`. The Windows wrapper exited after the final completion marker. The collector verified 377 clear pre-route guards and the attested 132-row prefix. [Full release archive](native-engines/phase-disk/studypc-via-lanes-all-board-timings.zip)

The queued native first-seed stage is `$w/native-seed-edge-demand`. Its `after-release.py` coordinator waits for the host, takes the existing lock, launches one diagnostic and fetches its closed capture. The Mac slot is reserved for its fresh import. The `after-fetch.py` coordinator then runs the import and packages the verified archive. Inspect both logs and actual host processes before any retry. The bounded adaptive replay is staged in `$w/adaptive-resident-pc`, with its coordinator gated on the verified native first-seed archive.

## First-seed forward entries, 28 November

The 81-tile and first-ring layouts both stopped on terminal geometry before the first committed expansion in all 24 sampled windows. The independent scalar oracle, both complete portable routes and three fresh imports are in the [cold-entry archive](native-engines/phase-disk/m5-cold-seed-tiles.zip). [Paired bytes, stops and trial clocks](native-engines/phase-disk/live-patch-frontier.md#starting-forward-search-at-the-first-seed)

The next portable diagnostic validated directed edge requests before retiring proposed pops. The 81-tile layout completed 7,471 expansions, including an entire 348-pop search, and discarded a 258-row suffix at a scalar-confirmed denial. [Three full correctness routes and source](native-engines/phase-disk/live-patch-frontier.md#validating-only-the-edges-requested-from-a-seed)

The fused Radeon search executes at most 480 pops per command. The earlier budget used its 1,024-row result allocation. Applying the executed limit to the original six trials raises the causal minimum command count to 1,275,287 and the modeled HIP floor at observed host costs to 260.100 s [259.679–261.995]. [Corrected trial model](native-engines/phase-disk/studypc-whole-window-budget.md)

The coupled policy gives the CPU adapter 128 seed keys and selects 81 tiles from the initial search direction. One complete Mac video route retired 8,722 scalar rows, reproduced all 22,410 ordered windows and passed a fresh KiCad 10.0.8 import. Held-out counts reached 4,656 of the 4,657-row ceiling. A subsequent complete M5 Max CPU route returned the 55-node scalar path at the goal on pop 270 in window 16,982. Every window path and the fresh import matched. [Goal handback](native-engines/phase-disk/seed_goal_handback.md) [Complete route](native-engines/phase-disk/seed_coupled_route.md) · [Compiled sparse returns](native-engines/phase-disk/seed_portable_return.md)

## Compact four-layer forward bounds, 28 November

The forward search now has a checked encoding that sends four base-layer square prices per tile and only the other layers’ exceptions. Across seven second-chance refills it cut combined input from 103,484 to 99,868 bytes. One complete portable CPU route reproduced all scalar work and passed fresh KiCad. An M5 Max Metal replay reproduced every requested square in the independent Radeon captures. [Full result, per-entry data and source](native-engines/phase-disk/live-patch-frontier.md#reading-four-layer-bounds-from-a-base-layer-and-exceptions)

The new diagnostic is archived in `m5-layer-bound-exceptions.zip`, with its local build in `$w/layer-bound-exceptions`. The native clocks above are for the preceding fused layout.

## Backward via scan checkpoint, 28 November

Three complete M5 Max Metal routes passed the scalar copper, full report, ordered windows and fresh KiCad checks. The aligned mask skipped 31.24% of second-chance via scan visits and preserved the entire ordered backward trace. [Per-phase counts and three diagnostic trials](native-engines/phase-disk/live-patch-frontier.md#skipping-rejected-via-cells-across-destination-layers)

The M5 release build also passed all 29 boards, including fresh KiCad imports and full report, copper and device checks. [Per-board trials and source archive](native-engines/phase-disk/m5-via-lanes-release-all29.md)

The completed local release run is in `$w/backward-via-lanes/release`. On StudyPC, `$w/backward-via-lanes/pc/launch.py` launched `D:/hr-gpu-item19-a6b3dc2/native-via-lanes-all29-v1`. Read `pc/queue.jsonl`, the actual host process ancestry and both stages’ journals before recovery. This stage verifies all 29 boards and runs 348 interleaved release trials. The first preflight found an independent CCD benchmark controller and router. Project timing remains open. [Release payload](native-engines/phase-disk/via-lanes-release-stage.zip)

## Fused lookup checkpoint, 28 November

The fused HIP forward-search candidate passed a complete portable CPU route on the M5 Max. The captured packets matched the original ordered expansions, offers, probes and scalar copper. [Full result and source archive](native-engines/phase-disk/live-patch-frontier.md#fusing-the-backward-bound-into-forward-expansion)

A paired portable transition test interrupted a 343-pop prefix after two commits and reproduced the scalar fine-stage continuation. [Forced rekey and full-route evidence](native-engines/phase-disk/live-patch-frontier.md#rekey-during-a-fused-prefix)

StudyPC stage `native-fused-bound-v2` holds that same pinned candidate. The Mac cache stage is `$w/radeon-fused-bound`. Its local `launch-when-free.py` starts one hidden Windows console after waiting for routers and parent harnesses to finish, including the independent CCD benchmark's `repeat.py`. Its `observe.py` records ancestry in `live-processes.jsonl`. Inspect the actual processes on both hosts, `preflight-hosts.jsonl`, `work.pid`, the checks journal, settings, source/image pins and partials before taking action. Stage v1 was superseded before build. Its local launcher was stopped. The pinned v2 payload is `candidate.tar.gz` in the Mac stage and the source archive above.

The completed native route was recovered using `$w/fetch-radeon-fused-bound.py`. The verification checked the reference report, session, ordered windows and AMD device, and ran a fresh KiCad import. It used `fused_bound_evidence.study` to the captured HIP files with log name `checks/video-0-hip.log`. The prepared `$w/package-radeon-fused-bound.py` checks the native packets against the portable run and records gather, packing, actual upload, command-through-header, return, snapshot audit and whole-route clocks. The CPU correctness run cannot answer whether the native command meets its integration budget.

## First five minutes

1. Read the top-level `AGENTS.md` and the project briefs in its specified order. Read the GPU literature and item 19's **Done when** before changing the router. Lee owns merges and releases. Keep substantive findings on this branch and draft. [Standing rules](../../../AGENTS.md) · [Status](../../../STATUS.md) · [Plan](../../../docs/PLAN.md) · [Architecture](../../../docs/ARCHITECTURE.md) · [Performance](../../../docs/PERFORMANCE.md) · [Literature](../../../docs/LITERATURE.md)
2. Run the commands below from the existing worktree. Compare local HEAD, the actual GitHub ref and the draft head. If any is newer than this handover, read those commits first. Preserve pending work and inspect its origin before recovery.
3. Read the final two sections of the live-frontier report and the latest per-entry CSV. Then consult the evidence index for the particular component you intend to change. The old scheduled prompt's progress counts and process IDs date from much earlier in the study. [Latest two experiments](native-engines/phase-disk/live-patch-frontier.md#reconstructing-the-forward-heuristic-from-the-goal-box-on-studypc) · [All 48 handoffs](native-engines/phase-disk/studypc-block-field-runs.csv) · [Evidence index](native-engines/phase-disk/README.md)
4. Inspect the host processes, their full commands and ancestry, plus journals and pins, before starting, resuming or recovering anything. The original block-field and M4 routes are complete. The fused run has its own host ownership check and journal. Recheck live state each time.

```sh
git branch --show-current
git status --short --branch
git log -6 --oneline --decorate
git ls-remote origin refs/heads/item-19-gpu-investigation
```

## What the evidence establishes

| Result | Interpretation and evidence |
|---|---|
| Whole video and phase budgets | Six StudyPC instrumented routes supply the phase clocks. In the causal prior-net model, 3× faster eligible forward search leaves a median 3.613 s for negotiation integration. Second chance leaves 0.612 s only with a separate 2× improvement to block-grid backward search. The two specialised modes alone miss by 5.270 s and 1.049 s. Keep open-grid modes in scope. These are conditional budgets. [Handoff model](native-engines/phase-disk/frontier-handoff.md) · [Mode budgets](native-engines/phase-disk/frontier-mode-budget.md) |
| Earlier whole-route candidates | The combined flags moved the HIP video median from 123.468 to 117.164 s. The terminal-box 348-trial, 29-board study and corner-via 36-trial screen are published, including release checks and imports. Independent host activity overlapped recorded trials. Consult each table's host-use notes before interpreting its ranges. The old 144/312 fetch checkpoint is obsolete. [Combined flags](native-engines/phase-disk/studypc-combined-flags-all-board-timings.md) · [Terminal-box](native-engines/phase-disk/studypc-terminal-box-all-board-timings.md) · [Corner-via](native-engines/phase-disk/studypc-corner-via-offers-timings.md) · [Specialised search](native-engines/phase-disk/studypc-search-modes-timings.md) |
| Exact forward expansion | M4 reproduced ordered expansions, planar and via pricing, parent traversal, labels, generation-cache effects, pathmax, queue priorities and scalar handback. Extending the 14 formerly capped prefixes to 1,024 ended at genuine queue, geometry, parent or missing-input boundaries. Increasing the cap alone exhausted its opportunity. Subsequent work covered tile selection, refills, directory and dictionary encodings, parent links, border relaxation, pending keys and Radeon return packing. [Live-frontier studies](native-engines/phase-disk/live-patch-frontier.md) · [Sparse frontier](native-engines/phase-disk/sparse-frontier.md) |
| Cost of transferring fields | At `b83571b` the Radeon first upload and decode took 8.253 ms over 12 negotiation entries and 10.032 ms over 12 second-chance entries, already beyond the conditional budgets. Two HIP event intervals were negative. Use the recorded host monotonic boundaries. At `d49461c` exact resident occupancy accounted for only 3.61% of the compressed core input in each phase. [Upload and occupancy evidence](native-engines/phase-disk/live-patch-frontier.md#uploading-and-decoding-the-live-entry-on-studypc) |
| Separate backward cost | At `9e8875f`, revalidating a previously successful cell would avoid 8,594,814 second-chance track-square scan visits, 9.95% after charging failed and successful probes. The audit executed each original scan and compared all 1,182 builds. Negotiation had no block-grid builds. Via pricing and ordered settlements still need work. Earlier studies already covered backward price batching, resident queues, sparse refills and wave proposals. [Witness audit](native-engines/phase-disk/live-patch-frontier.md#reusing-a-track-cell-across-backward-builds) |
| Goal-box reconstruction | At `12da865`, the Radeon reproduced 497,664 core heuristic values. The goal-box formula would save 9.49% of compressed core input in negotiation. In second chance, the backward field changed 226,591 of 248,832 values and a per-cell correction packet added 809,900 bytes. [Result and raw data](native-engines/phase-disk/live-patch-frontier.md#reconstructing-the-forward-heuristic-from-the-goal-box-on-studypc) |
| Retaining 4×4 bounds | At `2c6b783`, on the 12 paired second-chance entries the new packets cost 66,864 bytes versus 893,156 for per-cell corrections. The existing dictionary already shared most of those values, so the saving against the compressed core was only 16,392 bytes (0.94%). At the second handoff on six held-out second-chance windows, retaining 337/486 requested tiles cut uploads from 33,432 to 11,864 bytes. The live host used 157,543 checked GPU answers and all 995,328 returned words matched. All 48 standalone commands exceeded every conditional allowance before audit download. [Report](native-engines/phase-disk/live-patch-frontier.md#keeping-the-coarse-backward-bounds-through-a-second-forward-handoff) · [Complete build, packets, sessions, logs and import](native-engines/phase-disk/studypc-block-field.zip) |

## Next experiment

Finish the StudyPC backward via-mask release comparison. Reopen the complete non-time report and scalar copper for every trial, verify the candidate’s same-export imports and device evidence, and account for host overlap. The next forward experiment should measure a longer uninterrupted device-owned search or a cheaper entry path against the whole-process budget. Another standalone change to the field encoding would address only a small part of the measured cost.

## Machines, locations and recovery

| Location | Use |
|---|---|
| Existing T3 worktree on the Mac | `~/.t3/worktrees/hyperroute/t3-48f80a2e-151ffcc196cc8ed9`. Keep `item-19-gpu-investigation` checked out here and publish to PR #118. |
| Mac cache | `c=~/Library/Caches/hyperroute-item19`, `w=$c/retained-pivot.S7RnKU`. Latest stage `$w/radeon-block-field`; earlier `radeon-goal-box`, `radeon-border-decode`, `radeon-span-refill`, `radeon-span-return`, and `radeon-live-prefix`. The source bundle in each published archive is the recovery point. |
| StudyPC | Real Windows host, Ryzen 9 9950X3D2, 32 logical processors, RX 9070 XT (gfx1201). From the Mac worktree run `python3 -P "$c/remote.py"` with PowerShell on stdin. `python3 -P "$c/copy.py" REMOTE_RELATIVE_PATH LOCAL_DEST` fetches from `D:/hr-gpu-item19-a6b3dc2`. Latest completed directory `native-block-field-v1`. Nightly install `C:/TheRock/HyperRoute/20261126-gfx1201`. Use app-local HIP module and runtime hashes. |
| M4 mini / M5 Max | M4 Pro mini for correctness and independent ordered traces. Prior M4 stages live under `/tmp/hr19-retained-pivot.inBsxW` on that host. M5 Max for explicitly labelled hardware comparisons. Only complete StudyPC routes determine project speed. |
| Inputs and scalar answers | `$c/inputs/input-manifest.json`, `$c/inputs/ab/dsns`, `$c/via-owners-v1/reference`, and same-export projects in `$c/via-owners-v1/imports`. For video, the DSN SHA-256 is `24b73ce27ab69e0894a2ab4c74e01bb54c53807b32fe9ed79a9e58d475647471`. Canonical scalar session hash is `4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7`. |

Before side effects or recovery, inspect actual router **and parent harness** commands/PIDs across the whole host, `work.pid`, logs/errors, durable journals, partial files, run settings, source/image/SDK/runtime pins, immutable DSNs and project rule files. A PID may have been recycled. Check its command and ancestry. A gap between two trials does not free a host while another harness owns the sequence. Archive genuine orphans before recovery. Reuse completed rows only after reopening and verifying them. For the most recent run, `fetch-radeon-block-field.py` and `package-radeon-block-field.py` in `$w` show the verification path. Use them as references for a new stage. Their original run is complete.

## Acceptance and operating rules

- For each verification route reopen the original scalar SES and the new SES, compare the complete non-time `logical_report` including all phases and work, confirm the actual GPU from its log, verify DSN and project pins, and run a fresh KiCad 10.0.8 import against the same-export project. For video the reference has 37,011 searches, 715,034,267 expansions, 1,347/1,458 connections, 5,371 tracks, 707 vias and zero new violations. Recheck all 22,410 ordered digests and modes when auditing search. [Report comparison](native-engines/via-owners/all_boards.py) · [Window check](native-engines/phase-disk/mode_coverage.py)
- The latest diagnostic used one worker and large pages. Report every trial's negotiation, second chance, their sum **within that trial**, and whole process time. Give per-board medians and full ranges. Use at least three interleaved runs per timing arm with identical inputs and options. Label single diagnostic trials and hardware-specific screens. Qualify promising candidates across all 8 demos and 21 KRT boards on StudyPC. Preserve any overlap evidence and withhold isolated speed verdicts where interference occurred.
- Push substantive results and raw evidence early to the same draft, signed with the repository's configured identity. Verify the GitHub head. Lee merges. Preserve the single existing five-minute schedule named **Continue HyperRoute GPU experiments on StudyPC**. On Lee's stop or pause request disable only that schedule and stop only confirmed owned jobs. After a provider error wait five minutes from the failure and retry until success or Lee stops the work. Notify Lee promptly if the PC is needed and unreachable. Exclude third-party routers.
- At the block-field commit, all 220 phase-disk tests and all 40 project brief tests passed locally. The new whole StudyPC route, KiCad import and offline packet replay are recorded in the evidence archive. Re-read live PR checks and branch state when resuming.

## Starter prompt

> Continue HyperRoute plan item 19 on the existing `item-19-gpu-investigation` worktree and draft PR #118. Read actual HEAD, `AGENTS.md` and `bench/profiles/2026-11-25_item19-gpu/HANDOVER.md` first. Treat published work as complete. Inspect current host ownership and journals, then pursue fused forward expansion using the goal box and resident coarse bounds. Preserve exact routing, measure project speed on StudyPC, and push substantive evidence to the same draft.
