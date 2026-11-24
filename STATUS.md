# HyperRoute: status

**Describes `main` at `d765692` (#79, plan item 36, merged) with the pull request for plan item 24 (#81) on top of it, read on 2026-11-23.** Everything on this page is
dated and goes stale. **Two entries were added on 2026-11-23 against `main` at `94b14aa` (TopoR,
under "Still needs Lee" and "Findings to keep") without the rest of the page being re-read.**
Where it disagrees with the repository (the code, the pull-request list,
the CI runs, [docs/PLAN.md](docs/PLAN.md)), the repository is right and this page is fixed in
the same pull request. The standing rules are in [AGENTS.md](AGENTS.md) and are not repeated
here.

**Added on 2026-11-23 against `main` at `94b14aa`:** the placement entries under "What is
open" and "Still needs Lee", and step 8 of the order of work (plan items 42 to 49). The rest
of the page was not read again for that, and still describes the commit named above.

The pull request that completes a plan item, or that changes what is open, brings this page up to
date: the header, "Order of work" and whichever list the change touches.
`tests/python/test_briefs.py` fails unless the order below names exactly the plan's items that
are not done.

## What is merged

- Pull requests #1 to #58 are merged, except #41, which was closed. Since this page was first
  written: #54 (this page and its test), #55 (the plan revision: speed on the PC, item 35), #56
  (the A* hot path), #57 (a flaky test on macOS) and #58 (the grid and serial hot path). #61
  (plan item 35, the #58 A/B below, and `ctest --parallel 8` in every CI job and in the build
  instructions) merged on 2026-11-22 as `a5507d8`. #59 and #60 were closed, their content in #58.
  #63 (item 27) merged on 2026-11-22 as `2e0fb79`, #62 (the claim on item 9) as `cf4e3f9`,
  #64 (item 34's code and tests) as `0f5a64a`, #65 (item 34's PC measurement and plan result)
  as `fb846e3`, #67 (plan item 9: the obstacle-aware heuristic, with PC record `pc/0002`) as
  `354b529`, #66 (plan item 10: remember the class nets' static tests, with PC record
  `pc/0003`) as `ea758fa`, #68 (plan item 33: counts 2 and 3, both ruled out) as `a29d38c`, and
  #70 (plan item 11: opt-in `--global-route`, with PC record `pc/0004`) as `9ecbdb9`. Plan item 30
  (integer/fixed-point search costs, measured on Lee's PC and recorded as not kept) arrives in PR
  #74.
- **#59's and #60's content came in with #58.** #59 is the `segments_intersect` tests and this
  page's refresh; #60 runs the coverage job's tests with `ctest --parallel 8` (its test step took
  3m39 on #60's own run against 15m01 serial on `main`'s run of the same commit, with the same 193
  tests and the same 97% of lines covered). #60's branch was merged into #59's and #59's into
  #58's, on Lee's instruction, so that one merge lands all three; #59 and #60 were then closed.
- **#56 and #58 are speed-ups from another agent, outside the plan's items.** The plan's section
  1, "2026-11-21, night", says what each changed and in whose files, and items 9, 10, 13, 14, 27
  and 34 open with a note on what changed under them.
- `main`'s own CI on `c3f0c0a`: all eight required checks green (read from the API, 2026-11-21).
- **The three weekly gates have not run on `main` since #56 changed the router.** They last ran,
  by hand, at `ad5cfd7` on 2026-11-21 and passed (runs 44917389070, 44917391665, 44917393882).
  #56's sessions were compared with `main`'s on all 8 demos (below), which is not the gates.
- Done plan items: 1, 2, 3, 4, 6, 8, 9, 10, 21, 22, 23, 24, 25, 26, 27, 30, 33, 34, 35. Item 7 is `in progress` (below); item 11's opt-in `--global-route` landed in PR #70 and remains `open` for Lee to close or redirect.
- The newest default-settings benchmark record is `pc/0003` (2026-11-22, `f2f00cc`, plan item 10 on top of item 9,
  the first taken with `--large-pages`: 2702/2875 routed, 0 new DRC, the routes and expansions
  of `pc/0002`; 244.2 s total on a busy PC, which is not a comparison with `pc/0002`'s 209.2 s).
  `pc/0004` (`e469a9f`, plan item 11, opt-in `--global-route --large-pages`) records the 8-demo
  global-routing run (2687/2875 routed, 0 new DRC, 671.8M expansions, -31.6% vs `pc/0003`) while
  leaving default routing and `FULL_BASELINES` unchanged at `pc/0003`.
  `pc/0002` (`624332c`, plan item 9) has +4 on `interf_u` and expansions down 34.45% on
  `coldfire` and 36.25% on `video` against `pc/0001`. Cloud VM records
  stop at 0015 and are not compared with PC times (plan decision 29).

## Order of work

The plan's section 4 has the list with its reasons, the dependency graph and the lanes. Since
the revision of 2026-11-21, evening, the priority is **speed on the PC** (Lee; plan decision 27).
In short:

1. Wave 1, start at once: **32**, and of the completeness items **37**, then **38** (36 is done);
   after them **29** (24 is done).
2. Wave 2: **12** and **13**; **39** and **40**; then **14**.
3. Wave 3: **11**, **16**.
4. Wave 4: **15**.
5. Wave 5: **41**.
6. After the gap is closed: **17**, **31**, and **5** when Lee's boards arrive.
7. Then: **18**, **19**, **20**.
8. A later phase, placement with thermals (Lee, 2026-11-23; plan decision 40): **42**; then
   **43**, **45** and **46**; **44**; **47** and **48**; and **49**.

The completeness items (Lee, 2026-11-22), in the order to take them once the speed items in
flight have their pull requests raised: 36 and 37 side by side, 38, 39, 40, 14, 29 then 15, 41.

Beside any of it: **7**, in progress until its check in KiCad's window on the PC.

## What is open, and what each waits for

- **Lee's requirement of 2026-11-23: every feature KiCad Routing Tools has.** The list, feature
  by feature against HyperRoute, is [docs/KRT_PARITY.md](docs/KRT_PARITY.md); plan decision 34
  holds it. Nothing of it is built. His four answers the same day: it becomes plan items
  **after** the speed and completeness items; what a DSN cannot carry comes through **a
  `.kicad_pcb` reader and writer** beside the DSN path, the first step when the time comes;
  placement, agent skills and renders are for a future phase.
- **The benchmark is 29 boards since 2026-11-23** (Lee: "add all of the new boards to the
  benchmark"): the 8 demos, and 21 boards copied from KiCad Routing Tools at `61565f3` into
  [bench/corpus/krt](bench/corpus/krt/README.md) (series `krt-boards`), each with its origin,
  licence and sha256. `AGENTS.md`, "The benchmark's boards", has the rule; the comparison on
  `main` routes both suites with every router. The gates and `FULL_BASELINES` are still of the 8
  demos. **Open on the new suite: no record on the PC and so no baseline.** The comparison's
  first run with both suites (run 45143482009, on pull request #83, shared 2-core runners, a
  1200 s cap a board) finished in under three hours, its slowest job fastroute's. On the 21
  boards: fastroute 3876 of 4688 with 1682 new violations, **HyperRoute 2922 with 32**,
  AutoRoute 2596 with 2110, KRT 1464 with 5436, Freerouting 1331 with 640, pcb-routing 1090
  with none. tscircuit has no result: its runner was shut down on `fb_t2q_human`, cause not
  known (not reproduced as memory: 1.95 GB at most on a cloud machine). Five of the 21 have no
  licence stated (the four `fb_t2q_*` of the Allwinner H3 to DDR3 bus bench, and
  `rp2350_fpga_eensy_prePlane`): copied on Lee's instruction, to be taken out before the
  repository is ever public.
  **A first look on a cloud machine (a screen:
  [bench/sweeps/2026-11-23_krt-boards-first-look](bench/sweeps/2026-11-23_krt-boards-first-look/README.md))
  found new DRC violations on three of them**, which the 8 demos have never shown: esp_prog (2
  shorts, 4 clearance), watchy (3 shorts, 3 clearance) and ulx3s (6 solder-mask bridges, 5
  clearance, 1 hole clearance). glasgow_revC routes 44 of 811 with 967 pads reported as having
  no legal grid terminal. Neither cause is looked into; no item holds them. In all, 2572 of
  4688 connections and 10 of 21 boards complete; the bus bench routes 111 to 115 of 139. (The
  first look stopped ulx3s at 170 s; without that limit CI's run has it at 609 of 827 with 20
  new violations, which is the difference between 2572 and 2922.)

- **Item 36 (pads off the board are not routed and not counted) is in PR #79, 2026-11-23:**
  a pad not wholly inside the outline (outside it, across it, or in a cut-out) gets no terminal
  and its connections are in neither count; the summary, the report, the benchmark's table and
  totals, the history page and the plugins' summary say what was left out, and the gate fails a
  run where the router and KiCad name different pads. multichannel_mixer reads 160/160 (40
  off-board not counted) and the 8 demos 2703/2835; the other 7 boards' counts and expansions
  are unchanged, and multichannel's session is byte-identical with 611,743 fewer expansions
  (the second chance no longer runs on a complete board). PC record `pc/0006`. Done.
- **Placement, with thermals (2026-11-23): eight plan items, nothing built.** Lee asked for an
  option to place components automatically, taking heat and signal integrity into account,
  with thermal modelling of parts and traces, and asked whether the finite element method can
  be used. The plan's section 1, "2026-11-23: placement, with thermals", has his words, the
  answer (yes for the physics, by superposition inside the placement loop and a full solve to
  correct it) and what is not known; items 42 to 49 and decisions 35 to 40 are the plan. They
  are the last step of the order of work: after the gap is closed and after the release
  (decision 40, settled by Lee: placement waits until everything else in the plan is
  finished). Item 42 waited for item 36, done since 2026-11-23; item 49 also waits for item 17. No source was
  changed, nothing was routed, placed or simulated, and the four sources behind it were seen
  by abstract only ([docs/LITERATURE.md](docs/LITERATURE.md), "Placement and board
  thermals"). The same morning, in pull request #83 (open), Lee chose a `.kicad_pcb` reader
  and writer for what a DSN cannot carry and called placement "a future phase": item 42
  builds on that reader and does not write a second one.
- **The plan to close the completeness gaps (2026-11-22)** is the plan's section 1,
  "2026-11-22: the completeness gaps, cause by cause", with items 36 to 41. Items 36 and 37
  are built (below); the others are not. Each of the 173 open connections has a cause: 40 are pads off the board
  (multichannel_mixer: complete by Lee's rule, decision 30; item 36), 1 is lost by the DSN
  reader (coldfire; item 37), 11 have a clear path that the last passes had no budget for
  (item 39), 35 are refused only by the reverse conflict count (item 40), 81 are fine-pitch
  pads blocked by copper (items 29 and 15) and 5 are congestion beside a dense part (item 14).
  The evidence is in
  [bench/sweeps/2026-11-22_completeness-gaps](bench/sweeps/2026-11-22_completeness-gaps/README.md).
  Item 14 now waits for item 39 and not for item 24; item 15 for items 14, 29, 37 and 40.
  With `--escape-planner`, coldfire is 532/534 and video 1365/1458, 0 new DRC on both; on
  video 59 of the 93 pads then open are refused only by the reverse conflict count.

- **Item 37** (the DSN reader lost a pin whose part reference is quoted) is in PR #78, read
  2026-11-22: the tokenizer now reads `"TA-101"-1`, `P1-"A-1"` and `"R 7"-"A-1"` as one pin
  reference each, a pin that is not found is counted, printed, written to the report and exits
  2, and the harness names the nets KiCad counts open that the router's report omits. coldfire:
  526/543 by the router's count (525/542), KiCad 517/534 (516), 0 new DRC, +1,806 expansions;
  with `--escape-planner` 542/543, KiCad 533/534 (532), `PLANNER_BASELINES` updated. Six other
  demos byte-identical; video not routed in the cloud. **It waits for a PC benchmark record**
  (`FULL_BASELINES` is tied to the newest one, so coldfire's line there is unchanged and still
  passes). Its plan text is reconciled with the gap plan (#76, merged): item 37's section is
  that plan's, with this result under it.
- **Item 11** (`--global-route`, opt-in) landed in PR #70 with PC record `pc/0004` (`bench/sweeps/2026-11-22_item11-global-routing/`): 0 new DRC on all 8 demos, `-40.9%` expansions / `1.36x` faster on `video` (`1342/1458`, `-5`), `-39.6%` / `1.39x` on `pic_programmer` (`125/125`), `-31.6%` total expansions (`1.23x` sum of medians), default routing unchanged. Left `open` for Lee to close as done or redirect because no tested variant met every **Done when** clause simultaneously (`interf_u` lost 3–9 connections across all 8 variants; `video` lost 5 connections at `-40.9%`).
- **Items 12, 13 and 28 were parked** (Lee, 2026-11-22, 08:40 UTC) **and asked for again at
  18:15 UTC**, each in a session of its own (items 13 and 28 have bullets of their own). Item 12's experiment was run with item 27 and ended
  in a no-go against its bar of 5x. **Item 12 is `in progress` (pull request #75):**
  `--first-pass-at-once` (off by default) routes the first negotiation pass's nets in one run of
  the pool with `main`'s sessions and expansions on ten boards at 1 and 2 threads; in expansions
  it allows at most 1.04x on video's negotiation and 1.38x on `interf_u-rules`' (synthetic
  rules). Timed on the PC at `96f711b` (three interleaved rounds, 32 threads): nothing
  resolved on any of the 8 demos, with the scratch budget raised or with the pass at once on
  top; video's processor time is about its wall time, so workers are not what limits it. Its review (three points: a partly routed batch
  after a cancel, the repeats of a net routed again alone, the batch size capping the workers)
  is answered in `8fdec3e`, each with a test. The same pull request found that the scratch budget
  caps video at 4 workers and coldfire at 9 whatever `--threads` says, and adds
  `--max-scratch-mb` and the report's `workers`
  ([bench/sweeps/2026-11-22_item12-first-pass-at-once](bench/sweeps/2026-11-22_item12-first-pass-at-once/README.md)).
  Measured again after the review's fixes (`93b0080`): the same, no gain. Gemini's profile of
  video (2026-11-22, `bench/profiles/2026-11-22_video-single-thread/`) gives the reason: batches
  of nets with disjoint windows allow at most 1.08x on video's negotiation whatever the workers.
  **Lee decided on 2026-11-23 to keep item 12 open for a different deterministic experiment**
  (`bench/sweeps/2026-11-23_item12-conflict-coloring-design/`): `--first-pass-at-once` stays opt-in
  and the canonical 5x/8-thread and +10% expansion bars stay unchanged. Fixed-profile evaluations
  on `video_prof.json` put the evaluated serial-equivalent / box-based schedules and fixed-DAG
  critical-path bounds at `1.08x–1.55x` (with a verified improved proper coloring witness of the
  164,140 `route_old` 2D-box overlap edges at `1.613069x`, `video-coloring-witness.json`), while
  small balanced `K`-class macro-batches paired with lagged previous-pass LPT dispatch reach
  `6.69x–7.89x` (`K = 1..4`) under an 8-worker list-scheduling proxy (`5.21x–6.54x` same-candidate
  8w-vs-1w scaling at illustrative `s = 3%–5%` Amdahl sensitivity). An opt-in exact cell-level
  stamp-overlap `K`-coloring + lagged-LPT prototype (`--conflict-color N`, work limit
  with explicit `conflict_graph.fallback`) and regression tests are in PR #99. Hosted Stage 1
  (`run 45281795689`, commit `3679536a`, `.github/workflows/item12-stage1-screen.yml`, required CI
  `45281795756` 8/8 green) completed with valid evidence (`SCREEN_NO_ADVANCE`, `0` evidence errors,
  `0` new DRC across all 30 runs, 1-vs-8 determinism PASS on all 6 arms, `default` matching
  `FULL_BASELINES` on all 5 boards), and **0 of 5 candidate arms (`cc0`–`cc4`) qualified** (every
  arm failed routed floors on `StickHub` `-3..-7` and `interf_u` `-6..-10`, lost 12–21 nets on
  `coldfire`, and hit the `20M` conflict-graph budget fallback on `video` passes 2–15; archived in
  `bench/sweeps/2026-11-23_item12-conflict-coloring-design/stage1-45281795689/stage1-summary.md`).
  No Stage 2 PC qualification is staged behind #90; `--conflict-color` stays opt-in (`-1`) pending
  Lee's disposition of item 12 (recommended: close as a recorded negative across PRs #63, #75, #99).
- **Item 28 is done (2026-11-23, PR #77): no candidate kept.** The per-pass conflict record
  (`--profile-nets`), `tools/convergence.py` and the candidates behind `--converge` (all off
  unless named; default sessions byte-identical) are its tools. The screen of 24 variants on the
  8 demos (counts, Lee's PC;
  [bench/sweeps/2026-11-23_item28-screen](bench/sweeps/2026-11-23_item28-screen/README.md)):
  every variant that halves pic_programmer loses StickHub connections; the best that loses
  nothing, `tail-partial=8`, is 0.611x of its expansions. `soft-margin` routes 11 more on
  coldfire and 34 more on video but loses 5 on StickHub and interf_u: a lead for items 39 and 14.
- **Item 13 is in progress** (un-parked by Lee, 2026-11-22, 18:15 UTC): the second chance and
  repair run their attempts ahead on replicas of the router (`--speculate N`, **opt-in since
  2026-11-23 at Lee's word**: off unless asked for, `--speculate 0` for the automatic width), with the same sessions and expansions as `main` on the nine boards
  routed on the cloud machine (the 8 demos' DSNs and interf_u-rules). Measured on the PC (2026-11-23): the 3x bar is not met; the phases after negotiation are 1.27x faster at 8 threads on coldfire and 1.20x on video, the second chance alone 1.88x and 1.46x, the whole run 39.66 s against `main`'s 44.02 s and 126.20 s against 132.56 s. The endgame
  and clean-up are not built. The plan's item has the figures and the measurement to run.
- **Lee's queue from 2026-11-22**, one pull request each, in this order: 34, 10, 32, 24, 14, 16.
  **34 is done (#64, and its measurement in the pull request after it):** `--large-pages`, off by default; on the PC video 1.07x, coldfire 1.05x,
  multichannel_mixer 1.10x, the other five demos not resolved, every session identical
  ([bench/sweeps/2026-11-22_item34-large-pages](bench/sweeps/2026-11-22_item34-large-pages/README.md)).
  The PC's benchmark records are taken with the option from 2026-11-22 (Lee).
  **10 is done (#66):** the class nets' three static tests are remembered, with the same
  routes. On the merged router (after item 9), PC, five rounds: StickHub-rules-sealed 1.76x,
  StickHub-rules 1.74x, interf_u-rules about 1.3x (synthetic boards;
  [bench/sweeps/2026-11-22_item10-class-tests](bench/sweeps/2026-11-22_item10-class-tests/README.md)).
  interf_u-rules is 0.86x interf_u against a bar of 1.25x (1.07x on `main` after item 9, which
  did part of it); the sealed layout is 5.4 s against 30 s. Two further ideas Lee asked for are
  in (a zone per class; no exact check where the padded disks are free at both ends, which is
  searched and tested but not proved): 3x fewer exact checks, no time gained on the PC.
  **32 is in progress (#69):** its two experiments are measured on the PC and neither is kept
  as a default. mimalloc: no gain (video 0.98x). Link-time optimisation alone: nothing. The
  profile-guided build: 1.05x on coldfire (five rounds, resolved), about 1% on video. Sessions
  are identical across Clang, MSVC and every variant
  ([bench/sweeps/2026-11-22_item32-build-experiments](bench/sweeps/2026-11-22_item32-build-experiments/README.md)).
  Three re-measurements remain (instruction sets, the hoisting patch, #42's `norm()`).
- **Lee, 2026-11-22, 18:15 to 18:35 UTC:** work on items 12, 13, 28, 29 and 15 next, in parallel
  (drafts #75, #73, #72 so far; 28 follows 12, 15 follows 29); and write a plan to close the
  completeness gaps on interf_u, StickHub, multichannel_mixer, coldfire and video, then work
  through it once every performance item has a pull request. His rule for it: a pad not wholly
  inside the board outline is off the board (a straddling pad is not manufacturable); its
  connections are not attempted, and a board with every on-board connection routed is recorded
  as 100% routed.

- **Item 29** (the escape planner measured again) is `in progress` in #72 (Lee asked for it on
  2026-11-22, 18:15 UTC). **The counts and the PC seconds are in; the PC record waits.** On the PC (`main` `54edc04`,
  three interleaved rounds, 32 threads, large pages) the planner takes 1.86x the time on video
  (286.16 s against 153.89 s) and 1.22x on coldfire (62.60 s against 51.48 s); the six smaller
  boards are within noise. Item 15's bar "video not slower" is not met. On
  `main` `a29d38c`, all 8 demos, counted on a cloud machine (which changes none of these):
  2736/2875 with `--escape-planner` against 2702 without, 0 new DRC on all 8; coldfire 516 to
  532 of 534, 297 to 416 vias, 1.50x the expansions; video 1347 to 1365 of 1458, 707 to 1044
  vias, 2.01x the expansions; the six smaller boards' sessions identical. Since item 9 the
  planner no longer saves work on coldfire (it took 0.81x the default's expansions before).
  Outstanding: the PC benchmark record with the planner on. The planner gate's workflow ran on
  `main` `54edc04` at 22:02 UTC and passed (run 45075426554). Determinism with the planner on passes on all 8 (2 threads
  and 1). A screen with `--global-route` added (item 11) loses the planner's gain: coldfire
  516/534, video 1308/1458. For item 15: not ready to be the default (coldfire 2 short, vias +38.3% against decision
  4's +15%, video's expansions doubled).
  [bench/sweeps/2026-11-22_item29-planner-retest](bench/sweeps/2026-11-22_item29-planner-retest/README.md).
- **Item 7** (IPC plugin): merged as #31 and #34. Outstanding is the check in KiCad's window on
  the PC; the steps are in the item's section of the plan.
- **Item 24** (differential study): **done 2026-11-23** (PR #81; `tools/compare_routes.py`,
  [bench/sweeps/2026-11-23_item24-differential-study](bench/sweeps/2026-11-23_item24-differential-study/README.md),
  [docs/BENCHMARKS.md](docs/BENCHMARKS.md)). Compared HyperRoute (`e5ae357`) against
  `pcb-routing` (`21650e7`, approved under decision 28) and `fastroute` (`368a815`) on all six
  gap/via demos (`interf_u`, `StickHub`, `coldfire`, `pic_programmer`, `video`,
  `multichannel_mixer-unrouted`), amended **Do** of items 14, 15, and 16 (and noted item 28), and
  unblocked item 16. Prior branch `wip/item-24-study-data` (`0688e30`) was reviewed and superseded.
- **Item 10**: not taken. #40 and #52 added notes to it; #42 (merged) is a small part of it
  (`norm()` by `sqrt`).
- **Item 17**: not taken. Lee's requirement of 2026-11-21 (the current each connection needs
  decides width or pour before routing) is in its section (#49).
- **Item 5**: blocked on Lee's boards. The tooling is ready (item 25).
- **Item 32** now also holds four re-measurements on the PC, each on all 8 demos: the
  instruction-set test (`/arch:AVX2`, `/arch:AVX512`), clang-cl against MSVC, the hoisting patch
  of #44, and the gain of #42's `norm()` change.
- **Output-changing pull requests are unblocked** now that item 35 filed `pc/0001` and moved
  `FULL_BASELINES` tracking to `bench/history/pc/`.

## Still needs Lee

Each has a working assumption in the plan's section 3 unless it says otherwise here.

- Placement (plan decisions 35 to 40, of 2026-11-23). Settled: which parts are placed (35),
  per region and per net (36), weighted wirelength with hard constraints (37), and that it
  waits until everything else in the plan is finished (40). 39 is his statement that there is
  no measured board. 38 has his answers on the lookup: inside the run, from pcbparts.dev and
  Zenode, cached; he has a Zenode subscription and a run may use as much of it as it needs.
  He has said that pcbparts.dev's terms allow a router anyone can run to call it. Open:
  Zenode's terms on the same point and both services' limits (not read yet; plan item 43
  reads them first); where the cache lives and what a run does when a
  service cannot be reached (38 has working assumptions); the weights, and which rules are
  hard (37); and a rule for assembly and rework access, which no input holds today (37). Item
  44 cannot be judged without boards whose currents are known from elsewhere: none is in the
  repository.
- Completeness (plan decisions 31 to 33; decision 30, parts off the board, is settled): whether
  coldfire and video stay measured with their pours stripped (31); what completion may cost in
  expansions (32: 25% in total is assumed; the one measured price is 12 connections on video
  for 38.6% more); and the bar for a board that cannot be shown completable, which today means
  video and the last connection of StickHub (33).
- The new suite of boards: its first record on the PC; a plan item for the new DRC violations
  on esp_prog, watchy and ulx3s and for glasgow_revC's terminals; and, before the repository is
  ever made public, the boards with a reciprocal or share-alike licence or none.
- Access to the PC from the implementing session. (The "Lock pages in memory" right item 34
  needed was already held by his account; nothing was changed.)
- How the other routers are run on the PC: as they are, as reviewed and pinned commits, or in a
  sandbox (plan decision 28). `AGENTS.md` says to ask him before the first build or run of one
  there. Until he answers, `pc/0001` holds HyperRoute's rows only.
- Whether the order of work should lean towards speed as the revision of 2026-11-21, evening,
  has it (decision 27): it moves the completion items (24, 29, 14, 15, 16) behind the speed
  items, where he had asked for speed and completeness together. His to confirm by merging.
- How a PC benchmark record is filed (decision 29: implemented in item 35 as `pc` under
  `bench/history/pc/`, with `FULL_BASELINES` following it via `ci_regression.baseline_record`;
  Lee to confirm by merging).
- The plan's bars on the PC: item 35 proposed PC figures in decisions 3, 18 and 19 against
  `pc/0001` (268.0 s total; video 196.7 s, coldfire 58.3 s, interf_u 8.3 s) and the 1-thread
  spread (video 202.7 s, coldfire 57.9 s); Lee to set his own figures. Each
  proposal stands beside the bar he set, which is in force until he sets another.
- Item 17: where a connection's current comes from (a file beside the board, a net-class
  convention, a user field), and whether the Tests and Done-when lines #49 added stay.
- Decision 23: the content-keyed memo is not built, and stands unless he accepts a hash.
- Item 31: where boards well above 1,458 connections come from.
- Item 5: which of his boards form the second corpus, and whether they may be committed.
- Decision 15: real widths and clearances for the stand-in. Whether the ordinary rule corpus's
  high-voltage nets move to nets with the copper gap (it moves the gate's baselines).
- Decision 4: how many more vias the escape planner may cost to be on by default. Today's figure
  (item 29): +38.3% on the 8 demos (1192 to 1648) for 34 more connections; the working limit is +15%.
- The stray remote branches (decision 8): `item-7-ipc-plugin`, docs/physical-analogies-sources
  (a branch, not a folder) and `feature/quality` are deletable once compared with their squash commits;
  `item-24-differential-study` (PR #81) and `wip/item-24-study-data` (reviewed and superseded by
  PR #81) can be deleted once PR #81 merges;
  `feature/split-router`, `feature/dense-negotiation`, `feature/track-pcb-routing` and
  `wip/items-1-2` are kept until compared or he decides. A cloud session cannot delete a branch.
- The "Claude VM" deploy key: remove it when it is no longer needed.
- On the PC: the folder `D:\hr-sweep` (keep or delete; its `boards` folder holds the DSN files
  of all 8 demos, which a session without KiCad measures on), and the clone at
  `D:\github\hyperroute`: looked at on 2026-11-21 at 17:45 UTC, on `main` at `170c3ee`, level
  with the remote, nothing modified, no untracked or ignored Markdown file, one worktree, no
  lock file under `.git`. Nothing there needs him.
- FCRoute's paper (IEEE TCAD 42(3), 2023) is behind a paywall he has no access to; the
  literature page holds what its abstract and a later paper say.
- TopoR (2026-11-23, [docs/TOPOR_COMPARISON.md](docs/TOPOR_COMPARISON.md)): whether any of its
  15 numbered gaps becomes a plan item (none has, and the order of work is unchanged), and
  whether TopoR is to be run on the PC for the comparison: it reads a KiCad DSN, but needs a
  registered download of its Lite version, whose limits are not confirmed, and a person to
  stop the run and pick a result.

## Findings to keep

Each is on a page of its own; this list says where to look. A figure timed on a cloud machine is
a screen, not a verdict (AGENTS.md, "Speed is measured on Lee's PC").

- On video, rip-up repair and the second chance after clean-up run no search at all: the
  second chance before them spends the whole work budget (93.8M expansions against 65M). Plan
  item 39.
- The DSN reader splits `"TA-101"-1` (a quoted part reference followed by the pin) into two
  pins and finds neither; the net is then dropped without being reported as unrouted, so the
  router's count of open connections is one short of KiCad's on coldfire. Plan item 37.
- The router can leave solder-mask bridges: with +1V8 routed first on StickHub (an experiment),
  KiCad reports 13 `solder_mask_bridge` violations where tracks pass under the logo on the
  mask layer. The default routing of the 8 demos has none. No item holds this; it is a rule the
  router does not know.
- About three quarters of the A* loop's legality tests are on neighbours the search then
  discards, on all 8 demos and two synthetic rule boards (#50; [docs/PERFORMANCE.md](docs/PERFORMANCE.md),
  "Legality tests a cost test placed first would skip"). A count, not a timing.
- Huge pages gave 1.14x on coldfire on the Linux cloud machine with identical output (#44,
  `bench/sweeps/2026-11-20_micro-ab/`). On Windows it takes code: item 34's `--large-pages`, measured on the PC at 1.05x to 1.10x on three demos (above).
- On the synthetic StickHub-rules-sealed, 46% of the time was the C library's `hypot`; #42 took
  it out of `norm()` for 1.38x to 1.52x on that board on the cloud machine
  (`bench/profiles/2026-11-20_stickhub-rules-sealed/`, `bench/profiles/2026-11-20_hypot-ab/`).
- Repeated searches are rare and exact (item 23, #39): a memo across the run has nothing exact
  to find.
- A weighted A* does not pay, and Jump Point Search does not fit
  (`bench/sweeps/2026-11-20_vm-hypot-avx2-weight/`; [docs/LITERATURE.md](docs/LITERATURE.md), "Third round").
- Threads exist only inside one batch of a negotiation pass, and a batch averages 1.43 nets on
  video (plan finding H2). On the PC the thread count changes nothing that one run per count
  can show (H8, H9; `bench/sweeps/2026-11-20_pc-first-sweep/`).
- The report is one struct, one JSON writer and one reader; every item that adds a counter
  touches all three (plan section 4, under the lane table).
- `segments_intersect` changed with #56: it rejects two segments whose bounding boxes are more
  than 1e-9 apart before it looks at orientations. Before that, two segments on one line could be
  reported as intersecting while far apart (a pair 38 mm apart is in `tests/test_geometry.cpp`).
  The new answer is the right one; no demo's session moved.
- `segments_intersect` can give a different answer when the ends of a segment are named in the
  other order, at the edge of `orient`'s tolerance (the tolerance is scaled from the first
  point). Found on 2026-11-21 by a test's walk: 1 pair in 200,000. Not fixed, and older than #56.
- Lee's PC reports its processor as "AMD Ryzen 9 9950X3D2 16-Core Processor" (read from the
  machine on 2026-11-21). Pages written before then call it a 9950X3D, among them
  `bench/sweeps/2026-11-20_pc-first-sweep/` and [docs/PERFORMANCE.md](docs/PERFORMANCE.md), "On Lee's PC"; those
  dated records are left as they were written.
- On macOS `os.killpg` raises `PermissionError` for a process group that is dead and not yet
  reaped; that failed a test twice on 2026-11-21 and is fixed (#57; AGENTS.md, "Traps").
- A far-off track is no longer fatal but is still slow: the tables it reaches are bounded at
  96 MB each. Sizing them by item count is kept for later in the plan's section 5, not an item.
- `tests/python/test_briefs.py` allows a dependency inside one step of the order of work, and
  does not check the order inside a lane (left as it is by #38).
- The DSN export runs in the IPC plugin's one thread (recorded as known in #34).
- For record 0014, KiCad Routing Tools was killed by signal 9 on video after 1022 s; the cause
  is not known.
- **TopoR, read on 2026-11-23** (Lee's request; nothing built, TopoR not run):
  [docs/TOPOR_COMPARISON.md](docs/TOPOR_COMPARISON.md) holds how it works (topology on a
  triangulation first, geometry as a taut string afterwards; a complete but illegal board in
  seconds, then optimisation; several results kept as a convex hull over length and vias), its
  features against HyperRoute's, 15 numbered gaps and six ideas to test. Its speed and quality
  figures are the vendor's: no independent benchmark was found.

## Latest measurements, and where each came from

- **Item 24, differential study against `pcb-routing` (`21650e7`) and `fastroute` (`368a815`), 2026-11-23** (Lee's PC, KiCad 10.0.8, `main` `e5ae357`, not a timing benchmark; `bench/sweeps/2026-11-23_item24-differential-study/`, [docs/BENCHMARKS.md](docs/BENCHMARKS.md)):
  - `interf_u` (`198/200` vs `200/200` clean in both): both `/DONE` and `/MA10` pass fixed-grid `158.75 µm` `T1` (`2/2`, 0 existing violations) in both reference boards; ripping up `/DONE` + 2 explain blockers on our own board completes `/DONE` (`199/200`, 0 DRC), while `/MA10` needs multi-order re-negotiation so `/OE-`/`/MA0`/`/CS1-` flip to `bottom_copper` (item 14). Vias (`77` vs `45` `fastroute`): `42` vs `9` `th_only` (item 16).
  - `StickHub` (`224/226` vs `225/226`): HyperRoute misses `+1V8`, `pcb-routing` routes `+1V8` cleanly and misses `/U1D+`, `fastroute` routes `+1V8` (with 9 illegal `0.1124 mm` segments) and misses `/U5D-`; every connection is routed cleanly by at least one clean router, and fixed-grid `T1` (`71.43 µm`) routes both missed `+1V8` corner links (`5/7`, with 4 `+10 µm` pad hits at `0.1537–0.1593 mm`).
  - `coldfire` (`517/534` vs `pcb-routing --coarse-first --max-states 60000000` `527/534` clean): `pcb-routing` routes all 16 fine-pitch QFP misses cleanly (14/16 using `<= 1` via onto one inner layer; 13/16 pass fixed-grid `84.67 µm` `T1` in at least one reference board); both leave `GND` `C115-2` (item 39). Via gap (`297` vs `146`, `+151`): `signal | mid_route` `167` vs `71` (`+96`, 63.6%), `plane` `81` vs `32` (`+49`, 32.5%), `signal | escape` `48` vs `43` (`+5`, 3.3%).
  - `pic_programmer` (`125/125`): `8` of `9` vias are `th_only` (vs `0` `fastroute`, `3` `pcb-routing`), and `93.2%` of expansions (`4.95M` / `5.31M`) oscillate across 17 negotiation passes (item 28).
  - `video` (`1347/1458` vs `fastroute` `1458/1458`, `199+` `track_width` + `1` `clearance`): auditing `fastroute`'s paths for our 111 misses shows **40 (`36%`)** rely on illegal `< 0.20 mm` widths and **71 (`64%`: 62 fine-pitch, 5 no-blocker, 4 congestion)** use legal `>= 0.20 mm` widths throughout; vias (`707` vs `729`): HR has `+107` `signal | mid_route` (`462` vs `355`) and `+62` `plane` (`157` vs `95`), while `fastroute` uses `279` vs `87` `signal | escape`.
  - `multichannel_mixer-unrouted`: exact 40-connection agreement with `pcb-routing` (all 40 off board, decision 30), `34` vs `16` vias (`signal | mid_route` `16` vs `4`).

- **Item 30, integer (fixed-point) search costs and bucket queues (not kept), 2026-11-22** (`bench/profiles/2026-11-22_item30-search-costs/`, `bench/sweeps/2026-11-22_item30-integer-costs/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)):
  - Step 0 function profile across all 8 demos on Lee's PC (`main` `9ecbdb9`, Clang 23.1.6, `--large-pages`, PC in use): `open_list + via_walk` is `14.49%` on `coldfire` (`13.88% + 0.61%`), `19.79%` on `interf_u` (`18.47% + 1.32%`), `18.14%` on `video`, `15.99%` on `pic_programmer`, `15.70%` on `complex_hierarchy`, `15.33%` on `multichannel_mixer`, `11.16%` on `StickHub`, `11.36%` in-exe on `ecc83-pp` (`21.39%` on synthetic `interf_u-rules`). The `1e-4f` stale check in `search_window` was already replaced by `kFlagExpanded` in item 9, and `recent_via_near` was already cut to `0.00%–1.32%` by `#56`'s `since_via`.
  - Step 1 (`128/181` fixed-point `uint32_t`, `uint16_t hist_` `1/16`, `pres_` `1/256`, `RadixHeap`) and Step 2 (`FRadixHeap` and `DialRadixHeap<4096>`, both byte-identical to Step 1 across all 8 demos) in a 3-round interleaved PC A/B (`tools/ab_bench.py`, `--large-pages`): lost 14 routed connections across 4 demos (`interf_u` 198->193, `StickHub` 231->228, `coldfire` 525->523, `video` 1360->1356), took more passes on `complex_hierarchy` (9->10) and `multichannel_mixer` (10->11), and failed the 15% ns/exp bar (`interf_u` -6.5% / `coldfire` -12.4% unresolved / `video` +2.3% median; quiet-round `coldfire` -2.3%). Neither Step 2 queue beat `RadixHeap` (`FRadixHeap` +2.0% `coldfire`, +2.4% `video`; `DialRadixHeap<4096>` slower on 8/8 demos). Recorded as not kept and added to `AGENTS.md`'s ruled-out list; router code on `main` is unchanged.

- **Item 11, `--global-route` (opt-in), 2026-11-22** (`bench/sweeps/2026-11-22_item11-global-routing/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)):
  - All 8 demos on Lee's PC (Clang 23.1.6, KiCad 10.0.8, 32 threads, `--large-pages`, PC in use, 0 new DRC on all 8, 32t/1t deterministic, default routing unchanged): total expansions down **31.6%** (`982.7M` to `671.8M`), sum of 3-round interleaved medians **1.23x** (`210.12 s` to `171.41 s`, `-38.71 s`).
  - `video`: **-40.9%** expansions (`715.0M` to `422.8M`), **1.36x** faster (`149.09 s` to `109.35 s` median, `135,648` coarse nodes, `0.51 s` coarse stage), `1342/1458` (`-5`). `pic_programmer` **-39.6%** exp / **1.39x** (`125/125`); `multichannel_mixer` **-23.5%** exp / **1.14x** (`160/200`); `coldfire` **-10.8%** exp / 0.99x unresolved (`515/534`, `-1`); `complex_hierarchy` +33.6% exp / 0.70x (`112/112`); `interf_u` +8.9% exp / 0.91x unresolved (`189/200`, `-9`); `ecc83-pp` and `StickHub` skipped (`< 250k` cells/layer). Stays opt-in because no tested variant kept `interf_u` (`-3` to `-9` across all 8 variants) or hit `>= 1347` on `video` simultaneously with `-40%` expansions.

- **Item 33, counts 2 and 3, 2026-11-22** (`bench/sweeps/2026-11-22_item33-counts-2-and-3/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)):
  - Count 2 (`--count-target-failures`, 8/8 byte-identical `.ses`, equal at 1 and 4 threads, after item 9):
    failed-search share is down to **0.98%** on `coldfire` (`<=1k` 0.40%, `<=100k` 0.78%) and
    **2.91%** on `video` (`<=1k` 1.14%, `<=100k` 2.00%), because item 9's post-negotiation backward
    A* already exits early on boxed-in failures. Only `interf_u` keeps a large share (26.20% failed,
    13.83% `<=10k`, 23.37% `<=100k`, ~1.4% of the 8-demo expansion sum). Verdict: do not build a
    separate target-end probe.
  - Count 3 (`--pin-order prim|farthest|dsn`, 0 new KiCad DRC in all 24 runs): `prim` (2702/2875,
    982.7M exp) beats both `dsn` (2676/2875, 1.28x exp, worse on 7/8 boards) and `farthest`
    (2641/2875, 1.85x exp, worse on 8/8 boards). Verdict: keep Prim.

- **Item 27, 2026-11-22** (`bench/sweeps/2026-11-22_item27-pool-step1/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)):
  - Creating threads was never the cost: at most 1301 threads in a run of video at about 80
    microseconds each on the PC, 0.10 s of 196.6 s. What 32 threads cost was their search state,
    sized at the start for all of them: 0.05 s to 0.23 s a board, all that the small boards lost.
  - From one sequential run replayed in expansions (the same on every machine): today's batches
    give at most 1.07x on video's negotiation with any number of workers; item 27's step 2
    (scheduling by dependence) at most 1.15x, a no-go; routing 32 nets side by side whatever
    their windows (item 12's ceiling) 5.17x at 8 workers, if it costs no extra pass.
  - 44% of video's expansions, 48% of coldfire's and 71% of interf_u's are outside negotiation.
  - On the PC (three interleaved runs, sessions identical): the pool is 1.15x to 1.24x faster at 32
    threads on three small boards, resolved; nothing else resolved. video at 1 thread measured 9%
    slower in three rounds and 2% faster in five more with the same binary: the machine.
  - Item 12's experiment (`bench/sweeps/2026-11-22_item12-snapshot-experiment/`): a no-go against
    its 5x bar. No schedule that keeps the routing allows more than about 1.4x on negotiation.
    Found on the way, in the router's own counts and unchecked by KiCad: one net at a time routes
    coldfire with 0.66x the expansions; keeping contending nets apart routes it with 0.80x and 3
    more connections.

- **Record 0013** (2026-11-19, 2-core cloud machine, every router re-run): HyperRoute 2698 of
  2875 routed, no new DRC violation on all 8 demos, 991 s; fastroute 2818 with 4 boards clean,
  2630 s; AutoRoute 2459 with 1 board clean, 622 s. [docs/BENCHMARKS.md](docs/BENCHMARKS.md) has the table.
- **Unrouted, 173 (since `pc/0002`, item 9):** video 111, multichannel 40, coldfire 18, interf_u 2, StickHub 2.
  Confirmed by KiCad's count on a cloud machine on 2026-11-22 (`a29d38c`), and classified by cause
  (`bench/sweeps/2026-11-22_completeness-gaps/`): multichannel's 40 all have a pad off the board
  (44 pads wholly outside the outline, none straddling; no other demo has one), so by decision 30
  it is 160/160 and the total 2702/2835.
- **Three experiments of the same day, none a change to the router** (same folder): coldfire with
  `--escape-planner` 532/534, 0 new DRC, 416 vias against 297, and video 1365/1458, 0 new DRC,
  1044 vias against 707 and 100.5% more routing expansions (1,433.8M against 715.0M; 97.7%
  more counting `--explain-unrouted`'s searches after routing); the work budget's floor raised
  from 65M to 400M in a local build routes 1 more on coldfire (517/534, 3.4% more expansions) and
  12 more on video (1359/1458, 38.6% more), 0 new DRC on both; with the pours kept, coldfire
  444/478, StickHub 97/128, interf_u 141/164 with 4 new violations.
- **Record `pc/0002` and 3-round PC A/B (item 9, 2026-11-22, Lee's PC, `624332c` merged with `main`
  `fb846e3`, Clang 23.1.6 `-O3 -ffp-contract=off`, KiCad 10.0.8, PC in use, HyperRoute only per
  decision 28):** 2702 of 2875 routed (`+4` on `interf_u`, `198/200`), 0 new DRC on all 8 demos,
  209.2 s total; total expansions down 34.45% (`coldfire` -34.45% to 192,474,031, `video` -36.25%
  to 715,031,871, all 8 boards down). Interleaved 3-round A/B vs `main` `fb846e3`
  (`bench/sweeps/2026-11-22_item-9-heuristic-ab/`): sum of medians 253.68 s to 202.79 s (1.25x,
  -50.89 s); `video` 1.31x (186.49 to 141.98 s), `coldfire` 1.15x (55.44 to 48.18 s),
  `complex_hierarchy` 1.10x (0.28 to 0.26 s); `interf_u` 0.90x (7.60 to 8.49 s while routing +4);
  the other four unresolved. `coldfire --escape-planner`: 532/534 by KiCad (+2), 0 new DRC,
  287,853,392 exp. All 8 demos deterministic across 32t/1t (`tools/determinism.py`).
- **Records 0014 and 0015** (cloud machine): the same routed counts; video 4.84% fewer
  expansions since item 23. [docs/BENCHMARK_HISTORY.md](docs/BENCHMARK_HISTORY.md) has every record.
- **The first sweep on Lee's PC** (2026-11-20, one run per thread count, the PC in use):
  interf_u 14.2 s to 19.5 s, coldfire 126.7 s to 156.1 s, video 420.2 s at 1 thread and 338.1 s
  at 8. One run per count resolves nothing under about 20%. [docs/PERFORMANCE.md](docs/PERFORMANCE.md), "On Lee's PC".
- **#56 on Lee's PC** (2026-11-21, measured by the session that wrote it: three interleaved
  rounds, all 8 demos, the PC in use, Clang 23.1.6 and not MSVC, `170c3ee` against `889d84c`):
  1.26x on video to 3.34x on StickHub, 1.41x on the sum of the medians, every session identical.
  `bench/sweeps/2026-11-21_astar-hot-path-ab/`. Not a benchmark record: item 35 is still to do.
- **#56 checked again on a cloud machine** (2026-11-21, GCC, `97149ec` against `f50f141`, one run
  each): the sessions and the expansion counts are the same on all 8 demos and on the synthetic
  interf_u-rules and StickHub-rules. Its seconds there are a screen and are not quoted.
- **#58 on Lee's PC** (2026-11-21, measured by the agent that wrote it: three interleaved
  rounds, all 8 demos, the PC in use, Clang 23.1.6, `4710c3d` against `9290c53`): 1.16x on video
  to 1.41x on ecc83-pp, 1.18x on the sum of the medians, every session identical.
  `bench/sweeps/2026-11-21_grid-via-stamp-ab/`. That is of the pull request before its review
  fixes. **A second A/B on the PC measured them after the fixes** (2026-11-21, 21:53 to 22:24 UTC,
  three interleaved rounds, all 8 demos, the PC in use, the build of `9290c53` against `8dab11c`):
  every session and expansion count identical, and no speed difference resolved on any board
  (ratios of medians 0.94x to 1.13x, all ranges overlapping). The same folder holds it
  (`review-fixes_runs.jsonl`, `review-fixes_summary.json`, and a section of its README).
- **#58 checked on a cloud machine** (2026-11-21, GCC, against `4710c3d`): the sessions and the
  expansion counts are the same on all 8 demos and the two synthetic rule boards, with
  `--escape-planner` on coldfire and at one thread; and `RouterOptions::self_check` finds no
  difference on any of them (917 comparisons on video).
- **Tests with #58** (cloud machine with KiCad 10.0.8, 2026-11-21, GCC, warnings as errors):
  `ctest` 198 of 198; the Python tests, 335 passed and 20 skipped.
- **Record `pc/0001` (item 35, 2026-11-21, Lee's PC, `0acc613`, Clang 23.1.6, KiCad 10.0.8, default
  settings, all 32 threads, HyperRoute only per decision 28):** 2698 of 2875 routed, 0 new DRC on
  all 8 demos, 268.0 s total (`ecc83-pp` 0.06 s, `complex_hierarchy` 0.35 s, `multichannel_mixer`
  1.12 s, `pic_programmer` 1.27 s, `StickHub` 1.94 s, `interf_u` 8.28 s, `coldfire` 58.27 s,
  `video` 196.67 s). Every board matches cloud record `0015` identically on routed counts, vias,
  track_mm, expansions and 0 new DRC. Filed in `bench/history/pc/`.
- **1t vs 32t spread and `video` determinism on Lee's PC (item 35, 2026-11-21, `tools/ab_bench.py`,
  3 interleaved rounds, all 8 demos, PC in use, `0acc613`, Clang 23.1.6):** sum of medians 273.00 s
  at 1 thread vs 267.70 s at 32 threads (1.02x; `video` 202.72 `[201.61..204.34]` vs 196.73
  `[193.74..205.44]`, `coldfire` 57.92 `[57.64..58.73]` vs 58.10 `[57.75..59.01]`, both not
  resolved; the 4 smallest boards are 1.07x–1.24x slower at 32t; at 32 threads the router's processor time
  equals its wall time, so the extra threads get almost no work; 8 threads were not measured). All
  8 demos (including all 6 runs of `video`) produced identical session hashes and expansions.
  `bench/sweeps/2026-11-21_pc-spread-1t-vs-32t/` and [docs/PERFORMANCE.md](docs/PERFORMANCE.md).
