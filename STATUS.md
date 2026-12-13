# HyperRoute: status

**Status at 15:33 UTC on 13 December 2026.** Main at `c419703` includes the search and conflict-check agreement (#112), the via clean-up (#113), the affinity and page-backing study (#134), the gridless and whole-board speed research (#135), the coldfire planner floor (#140) and the faster coverage job (#142). The queue of work is now [the next steps](docs/NEXT_STEPS.md), drawn as [a dependency graph](docs/NEXT_STEPS.html): 77 steps in 12 lanes, 19 that can start now and 10 that wait for Lee. It replaces the 50-step roadmap and the speed queue, which stay as history. Records `pc/0015` and `krt-boards/0008` have 2,792 of 2,835 connections on the demos and 3,643 of 4,688 on the KRT boards, with no new DRC violation on any of the 29 boards. Router time on the demos went from 179.6 s to 638.1 s across #112, with the PC in use; step M5 measures it. The entries below predate these merges, and step H1 brings them up to date.

**Status at 07:13 UTC on 13 December 2026.** Main at `48148a8` includes the DSN length and grid fixes (#138), the Vulkan clearance study (#133), the functional-block placement plan (#127) and the TraceMaker benchmark integration (#131). The 50-step roadmap still has 15 complete, seven in progress, seven below target and 21 unstarted. [Roadmap update](docs/NEXT_50.md#state-at-0713-utc-on-13-december) · [#138 follow-ups](https://github.com/lfarrand/hyperroute/issues/139)

**Status at 11:05 UTC on 1 December 2026.** Main had moved to `6c31837`. Eighteen pull requests merged after 25 November, the last #137 (a plan for FieldCraft comparisons, documents only). Fifteen of the 50 roadmap steps are complete, seven are in progress and seven missed their bar; step 37 is now a measured no-go (#118). Lee accepted #112 at 197 of 200 on interf_u on 30 November. Times in PC records since 25 November are not speed evidence. [Roadmap update](docs/NEXT_50.md#state-at-1105-utc-on-1-december).

**Item 19 closeout, 2026-11-28 (PR #118, no-go).** Plan item 19 (GPU backend spike) is **done 2026-11-28** as a **no-go** on today's 29-board corpus against StudyPC's 16-core Ryzen 9 9950X3D2 CPU across exact bit-identical v0.1 (7 mechanisms), relaxed wide-batch RX 9070 XT wavefront A* and GAMER sweeps, non-maze-search GPU congestion warm-start / rasterization / embedded geometry / joint conflict-set oracles, and an independent Parallel Deep Research literature review ([docs/GPU_SPIKE.md](docs/GPU_SPIKE.md), [wide-batch/README.md](bench/profiles/2026-11-25_item19-gpu/wide-batch/README.md)). Relaxing bit-identical ordering instead proved a **wide-batch CPU** win (`34.35 s [33.65–36.75]` = `3.77×` on `video`, `165.14 s` vs `554.85 s` = `3.36×` across all 29 boards, `+81` net connections, 100% deterministic across 87 StudyPC trials, `0` new StudyPC Windows KiCad 10.0.8 DRC violations on all 29/29 boards), tracked in a separate CPU follow-up item and PR.

**Plan update, 2026-11-28, against main at `159c384`.** Functional-block floorplanning research
from `@yashiro_ld`'s EasyNMR rev8 post and KRT's `floorplan-intent` schema is folded into the
queued placement items without changing wave order (decision 40): item 42 also reads KiCad
groups and schematic sheet paths, item 46 adds an optional declarative block-floorplan input
with soft regions, `keep_away` and pre-placement feasibility checks, item 47 generalizes
regions to named functional blocks with a deterministic SVG floorplan preview, and item 61 adds
a reference-free block-guided against flat placement A/B scored by full routing.
[Placement plan items](docs/PLAN.md#phase-l-added-on-2026-11-23-placement-with-thermals)

**Plan update, 2026-11-28, against main at `cbd8f73`.** The first HeyPCB follow-up is a KiCad
route preview with Apply and Discard. Item 63 uses item 52's changed pad groups to show which
connections a reroute gains or loses. Item 62 follows with selected-pad explanations and
shareable finding locations. The placement and power work gains an LED rotation test (61) and
a way to locate the limiting copper between a source and load (45).
[Route preview acceptance criteria](docs/PLAN.md#63-preview-a-route-in-kicad-before-applying-it)

**Status at 21:59 UTC on 25 November 2026.** Main at `d17de01` includes #116’s [raw routing speed graph](docs/RAW_SPEED.html). Cloudflare published the dashboard for this commit. [Cloudflare deployment](https://github.com/lfarrand/hyperroute/actions/runs/45708262111) · [Roadmap update](docs/NEXT_50.md#state-at-2159-utc-on-25-november).

**Raw speed review, 25 November 2026.** Start with repeatable PC timings. The [speed graph](docs/RAW_SPEED.html) shows the dependencies. The [review](docs/NEXT_50.md) accounts for all 50 earlier steps, including the Windows records since filed on #98.

**Status at 17:34 UTC on 25 November 2026.** Main at `eda4c9d` includes the StickHub ground-connectivity check after zone refill (#117). Glasgow retains the filed #98 result of 657/811 native connections. The nested pad alias found in review is a separate follow-up. #112 remains a draft after its [KiCad gate failed](https://github.com/lfarrand/hyperroute/actions/runs/45639094662/job/139292440608). The [roadmap update](docs/NEXT_50.md#state-at-1734-utc-on-25-november) records the refill evidence. The [dependency graph](docs/NEXT_50.html) and [numbered plan](docs/PLAN.md) give the prerequisites and acceptance criteria under the [standing rules](AGENTS.md).

**Dashboard update at 19:59 UTC on 25 November 2026.** Main at `af8e792` includes the roadmap and dashboard (#89). The Actions budget blocked Cloudflare publication. [Deployment run](https://github.com/lfarrand/hyperroute/actions/runs/45689886971) · [Roadmap update](docs/NEXT_50.md#state-at-1959-utc-on-25-november).

**Item 38 update, 2026-11-23, against main at `5e8046b`.** PC record `pc/0007` accounts
for 132 open on-board connections on the eight demos. KiCad excludes another 40 on
multichannel. All eight sessions match the plain run, with zero new DRC violations.
[Saved evidence](bench/sweeps/2026-11-23_item38-gap-report/README.md).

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
  (integer/fixed-point search costs, measured on Lee's PC and recorded as not kept) landed in #74 at `54edc04`.
- **#59's and #60's content came in with #58.** #59 is the `segments_intersect` tests and this
  page's refresh; #60 runs the coverage job's tests with `ctest --parallel 8` (its test step took
  3m39 on #60's own run against 15m01 serial on `main`'s run of the same commit, with the same 193
  tests and the same 97% of lines covered). #60's branch was merged into #59's and #59's into
  #58's, on Lee's instruction, so that one merge lands all three; #59 and #60 were then closed.
- **#56 and #58 are speed-ups from another agent, outside the plan's items.** The plan's section
  1, "2026-11-21, night", says what each changed and in whose files, and items 9, 10, 13, 14, 27
  and 34 open with a note on what changed under them.
- PRs #69 and #72–86 have merged. These include the quoted-pin reader fix, the PC build experiments, the planner re-test, the first-pass and speculative repair options, the convergence screen, off-board accounting, the differential study, the expanded corpus and the placement plan. #73 delivered second chance and repair; endgame and clean-up remain open.
- All eight required [CI jobs](https://github.com/lfarrand/hyperroute/actions/runs/45213133376) passed on `9557422`. At that review the most recent successful [full gate](https://github.com/lfarrand/hyperroute/actions/runs/45196127641), [incremental gate](https://github.com/lfarrand/hyperroute/actions/runs/45186592547) and [planner gate](https://github.com/lfarrand/hyperroute/actions/runs/45176429223) ran at `ffc7c38`, `d765692` and `00c7c6f` respectively.
- **Item 37** closed in #88 (`5e8046b`). The reader fix merged in #78 (`e5ae357`). The recovered coldfire net brings KiCad to 517/534
  by default and 533/534 with the planner, with zero new violations in both runs. All seven
  other sessions match byte for byte. Router and KiCad open counts agree on all eight demos.
  The default and planner gates carry the new floors.
  [Evidence](bench/sweeps/2026-11-22_item37-quoted-pin/closeout/README.md).
- At `d9d00429` the plan has 22 done items (1, 2, 3, 4, 6, 8, 9, 10, 21–28, 30, 33–37), five in progress, 21 open and one blocked. Merging an experiment leaves its acceptance work open where the item says so.
- The latest default demo record is [pc/0006](bench/history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json), measured on the PC at `8873c92` with large pages. KiCad counted 2703/2835, with zero new DRC violations and 40 off-board connections excluded. Video has 111 opens, coldfire 17, interf_u two and StickHub two. The other four demos are complete. The opt-in global-routing record `pc/0004` uses the older denominator and its own contemporary default comparator, `pc/0003`.
- **Merged after 25 November, in order:** #116, #119, #99, #120, #121, #122, #124, #125, #93, #97, #94, #123, #126, #118, #128, #130, #132 and #137. Main is at `6c31837`. Steps 04 and 05 stay in progress (#97, #94), steps 06 and 07 keep their missed bars with the evidence on main (#99, #93), and step 37 is a measured no-go (#118).
- Lee's decisions following that review (2026-11-23): keep item 12 open for a different experiment and redirect item 11 toward recovering the lost connections.

## Order of work

The plan's section 4 has the list with its reasons, the dependency graph and the lanes. Since
the revision of 2026-11-21, evening, the priority is **speed on the PC** (Lee; plan decision 27).
In short:

1. Wave 1, start at once: **32**, **64**; alongside it **50** and **51** on saved evidence (24, 29, 36, 37 and 38 are done).
2. Wave 2: **12** and **13**; **39** and **40**; then **14**. Evidence tools **52** and **54** can proceed once item 50 lands.
   Start the KiCad route preview, **63**, once item 52 identifies changed pad groups.
3. Wave 3: **11**, **16**.
4. Wave 4: **15**.
5. Wave 5: **41** and the bounded local repair experiment **53**.
6. After the gap is closed: **17**, **31**, and **5** when Lee's boards arrive.
7. Then: **18**, **20**.
8. After the current speed and completion work, test directional lanes and ordered fan-outs in **55**.
   For differential pairs, take **57**, **58**, **59** and **60** (item 56 done 2026-12-13). Item **62** verifies board explanations and lets designers open and share a finding at its pad.
9. A later phase, placement with thermals (Lee, 2026-11-23; plan decision 40): **42**; then
   **43**, **45** and **46**; **44**; **47** and **48**; and **49**. Evaluate placement alternatives in **61**.

The completeness items (Lee, 2026-11-22), in the order to take them once the speed items in
flight have their pull requests raised: 36, 37 and 38 are done. Next are 39, 40, 14, 15 and 41.

Beside any of it: **7**, in progress until its check in KiCad's window on the PC.

## What is open, and what each waits for

- **13 December 2026.** #112 conflicts with main and #113 stays out of the merge queue. Both last failed `kicad-roundtrip`. #134 and #135 are drafts. [Issue #139](https://github.com/lfarrand/hyperroute/issues/139) tracks stamp and per-net disk memory, exact-limit tests and the padstack name in drill errors. [#140](https://github.com/lfarrand/hyperroute/pull/140) addresses the stale coldfire planner floor. The [TraceMaker demo comparison](https://github.com/lfarrand/hyperroute/actions/runs/47512932333/job/145692846701) stopped when the runner received a shutdown signal.
- **State at 11:05 UTC on 2026-12-01:** roadmap steps 01 to 03, 08 to 17, 19 and 21 are complete on `main`. #112 (step 20) next needs a merge with `main`, the hosted checks, PC records on that base, then the steward. #113 stays out of the merge queue, and #127 conflicts with `main`. Waiting for Lee: the `exp1b-clangcl-isa` and `exp3c-norm-krt` timing repeats and item 7's visible check. On 25 November the PC slept during a timed run and ran the same router at two speed levels about 1.28x apart; the cause is not known. The [roadmap](docs/NEXT_50.md#state-at-1105-utc-on-1-december) lists each step.
- **State at 04:15 UTC on 2026-11-25:** thirteen pull requests have merged since the review;
  roadmap steps 02, 03, 08 to 15, 17, 19 and 21 are complete on `main`, the first two KRT fixes of
  steps 15 and 16 (#100 and #103) are on `main`, and the first private board of step 31 is
  recorded. Lee accepted the trades on #100 and #112 on 2026-11-24 and on #104 on 2026-11-25. The
  [roadmap](docs/NEXT_50.md#state-at-1315-utc-on-25-november) lists the results, the landing
  order and what waits for Lee.
- **Review of 2026-11-24, earlier that day: 21 pull requests were open and none had merged since #92.** The
  [roadmap's review](docs/NEXT_50.md#review-of-24-november) lists each step's state, what the
  work found and a landing order. Ready for review: #89, #96, #101 and #102. Waiting for Lee:
  item 13 after its missed 3x (late phases 1.264x on coldfire and 0.867x on video at eight
  threads, #90), item 39's reserve (video 1352/1458, five short, and over the 5% ceiling, #106)
  and item 14 after two candidates rolled back (#110). Waiting for the PC: item 32's timing
  (#97), item 7's visible check (#94) and a 29-board record each for #98, #100, #103 and #104.
- **Hosted CI assigned no runner from about 08:14 UTC on 2026-11-24 until some time before
  17:37 UTC.** The run on #89 at 08:32 ended in three seconds with eight jobs, no runner
  assigned and no step executed; #90 and #93 report the same. The cause is not known. A red
  check from that window says nothing about the pull request it is on: re-run it.
- **Lee's requirement of 2026-11-23: every feature KiCad Routing Tools has.** The list, feature
  by feature against HyperRoute, is [docs/KRT_PARITY.md](docs/KRT_PARITY.md); plan decision 34
  holds it. [Plan items 55–60](docs/PLAN.md#phase-m-routing-research-and-validation) schedule the researched package-escape and pair work. The wider parity sequence comes
  **after** the speed and completeness items; what a DSN cannot carry comes through **a
  `.kicad_pcb` reader and writer** beside the DSN path, the first step when the time comes;
  placement, agent skills and renders are for a future phase.
- **The benchmark is 29 boards since 2026-11-23** (Lee: "add all of the new boards to the
  benchmark"): the 8 demos, and 21 boards copied from KiCad Routing Tools at `61565f3` into
  [bench/corpus/krt](bench/corpus/krt/README.md) (series `krt-boards`), each with its origin,
  licence and sha256. `AGENTS.md`, "The benchmark's boards", has the rule; the comparison on
  `main` routes both suites with every router. The gates and `FULL_BASELINES` are still of the 8
  demos. PR #87 filed the Windows baseline in `main` at `07d9e03`. On Lee's PC, the [first KRT record](bench/history/krt-boards/0001_2026-11-23_first-krt-baseline-on-windows_9557422.json)
  at `9557422` scored **2916/4688, with 32 new violations**, and all 21 runs finished within
  the 1200 s cap. The same executable reproduced all eight demo sessions and scores from `pc/0006`.
  The [benchmark notes](docs/BENCHMARKS.md) give the RP2350 pad discrepancy. The comparison's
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
  no legal grid terminal. The first look left their causes open. In all, 2572 of
  4688 connections and 10 of 21 boards complete; the bus bench routes 111 to 115 of 139. (The
  first look stopped ulx3s at 170 s; without that limit CI's run has it at 609 of 827 with 20
  new violations, which is the difference between 2572 and 2922.)

- **Step 13 completed in #92.** Four KiCad fixtures distinguish the missing footprint copper and local clearance on esp_prog and watchy, including the case where a pad lies inside a copper graphic. The two boards each have six new entries in the saved Windows reports. [Reproductions and fault ownership](bench/sweeps/2026-11-23_krt-drc-reproduction/README.md#step-13-culprit-geometry-and-fault-ownership)
- **Step 08 is partial.** #92 inventories the original, stripped and routed DRC for all three boards and saves all 32 new entries. On re-import, all six entries on each of esp_prog and watchy and all 11 copper or hole entries on ulx3s match by geometry. One ulx3s mask entry disappears and another appears in the saved comparison. The aperture-and-net comparison and further re-imports for ulx3s are under review in [#96](https://github.com/lfarrand/hyperroute/pull/96), along with the step 14 reductions. [Merged identity evidence](bench/sweeps/2026-11-23_krt-drc-reproduction/README.md#step-08-original-vs-stripped-vs-routed-inventory-and-re-import-stability)
- Item 38 remains open. Its classifier and eight-demo explanation record are proposed in [#101](https://github.com/lfarrand/hyperroute/pull/101).

- **Item 36 (pads off the board are not routed and not counted) merged in #79 on 2026-11-23:**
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
  thermals"). The same morning, in merged pull request #83, Lee chose a `.kicad_pcb` reader
  and writer for what a DSN cannot carry and called placement "a future phase": item 42
  builds on that reader and does not write a second one.
- **The plan to close the completeness gaps (2026-11-22)** is the plan's section 1,
  "2026-11-22: the completeness gaps, cause by cause", with items 36 to 41. Items 36 and 37
  are built. The pre-fix study assigned a cause to each of its 173 open connections: 40 were pads off the board
  (multichannel_mixer: complete by Lee's rule, decision 30; item 36), 1 is lost by the DSN
  reader (coldfire; item 37), 11 have a clear path that the last passes had no budget for
  (item 39), 35 are refused only by the reverse conflict count (item 40), 81 are fine-pitch
  pads blocked by copper (items 29 and 15) and 5 are congestion beside a dense part (item 14).
  The evidence is in
  [bench/sweeps/2026-11-22_completeness-gaps](bench/sweeps/2026-11-22_completeness-gaps/README.md).
  The [step 24 hosted trials](bench/sweeps/2026-11-23_item14-region-screen/step24.md)
  left the four interf_u and StickHub edges open under the original budget.
  Item 14 waits for item 39; of item 15’s dependencies, items 14 and 40 remain open.
  In that study, with `--escape-planner`, coldfire was 532/534 and video 1365/1458, 0 new DRC on both; on
  video 59 of the 93 pads then open are refused only by the reverse conflict count.

- **Item 11** (`--global-route`, opt-in) landed in PR #70 with PC record `pc/0004` (`bench/sweeps/2026-11-22_item11-global-routing/`): 0 new DRC on all 8 demos, `-40.9%` expansions / `1.36x` faster on `video` (`1342/1458`, `-5`), `-39.6%` / `1.39x` on `pic_programmer` (`125/125`), `-31.6%` total expansions (`1.23x` sum of medians), default routing unchanged. Lee chose connection recovery on 2026-11-23 after every tested variant missed at least one **Done when** clause (`interf_u` lost 3–9 connections across all 8 variants; `video` lost 5 connections at `-40.9%`). Three hosted recovery screens on 2026-11-23 were rejected on routing. The ordinary-first-pass screen was judged after its profile fixture was repaired offline. The congested-pad fallback, ordinary pass one and ordinary pass two each fell short on `interf_u`, coldfire and `video`. The last was run 45264515461 at `026205a`: `interf_u` `191/200`, coldfire `507/534`, `video` `1341/1458` at 614,832,195 expansions. All three screens had 0 new DRC. Both early-pass variants returned to the guided conflict plateau after the pass-three replan ([evidence](bench/sweeps/2026-11-23_item11-recovery/README.md)). On 2026-11-24 Lee kept roadmap step 07 / item 11 open for one [bounded retry of repeatedly conflicted nets](bench/sweeps/2026-11-23_item11-recovery/selective-release.md).
  Run 45357847830 rejected that retry on interf_u, coldfire and video. Guidance stays opt-in.
- **Items 12, 13 and 28 were parked** (Lee, 2026-11-22, 08:40 UTC) **and asked for again at
  18:15 UTC**, each in a session of its own (items 13 and 28 have bullets of their own). Item 12's experiment was run with item 27 and ended
  in a no-go against its bar of 5x. **Item 12 is `in progress` (pull request #75):**
  On 2026-11-25 Lee chose to remove the #99 conflict-colouring prototype and retain its results. All five candidates lost connections on StickHub and interf_u. The [screen archive](bench/sweeps/2026-11-23_item12-conflict-coloring-design/README.md) includes the control, the five candidates and their source revision.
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
  The 5x bar was missed. On 2026-11-23 Lee kept item 12 open for a different experiment.
  On 2026-11-24 `--profile-corridors` (`src/corridor_profile.hpp`,
  [bench/sweeps/2026-11-24_item12-corridors](bench/sweeps/2026-11-24_item12-corridors/README.md))
  recorded all eight demos at `d9d00429`. The stop rule applies when each search reserves its whole recorded, clearance-padded 2D domain for all its expansions. With eight workers the ceilings are 4.19x on coldfire and 4.89x on video. Reserving only padded expanded cells gives 4.77x and 5.63x. On video the unordered LPT simulation gives 4.74x for expanded cells. The 5.63x ceiling leaves 5x open with another schedule. The fixed-order DAG figures also describe one list schedule. Determinism alone does not require the original commit order. Item 12 stays in progress.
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

- **Item 29** (PR #91, 2026-11-23) completed the PC measurement. At `9557422` the planner routed 2737/2835 demo connections against 2703/2835 by default, with zero new DRC violations. Vias rose from 1192 to 1648 (+38.3%). On KRT it routed 2901/4688 against 2916/4688. OrangeCrab exceeded its DRC ceiling (4 versus 0), as did ulx3s (26 versus 20). At one and 32 threads all 29 boards reproduced their scored sessions. The planner remains opt-in. [PC measurement and gate results](bench/sweeps/2026-11-23_item29-pc/README.md).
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
- **Item 17**: the [design draft](docs/POWER_CURRENT.md) covers supplied and unknown currents,
  shared copper, and evidence after refill. Width and pour policy, implementation and board
  qualification remain open.
- **Item 5**: the first private board has a trial record. The remaining boards and corpus permission still wait for Lee. The tooling is ready (item 25).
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
- The new suite of boards still needs a plan item for the new DRC violations
  on esp_prog, watchy and ulx3s and for glasgow_revC's terminals. Before the repository is
  made public, review the boards with a reciprocal or share-alike licence or none.
- Decision 28 records Lee's approval (2026-11-22) to install and run the other routers on the PC, so a comparative run there is not blocked: it names each router's commit and does not run during a HyperRoute timing run. `AGENTS.md`, "Speed is measured on Lee's PC", still words this as an open question and should say it is settled. The first KRT baseline uses HyperRoute alone. Decisions 27 and 29 are already reflected in the order of work and PC record series.
- The plan's bars on the PC: item 35 proposed PC figures in decisions 3, 18 and 19 against
  `pc/0001` (268.0 s total; video 196.7 s, coldfire 58.3 s, interf_u 8.3 s) and the 1-thread
  spread (video 202.7 s, coldfire 57.9 s); Lee to set his own figures. Each
  proposal stands beside the bar he set, which is in force until he sets another.
- Item 17: agree the operating cases, width and via rules, pour choice and filled-copper
  checks, and confirm the qualification criteria added in #49. Decision 38 covers the
  production source of current; item 44 needs board evidence to qualify its inference.
- Decision 23: the content-keyed memo is not built, and stands unless he accepts a hash.
- Item 31: where boards well above 1,458 connections come from.
- Item 5 still needs independently known currents to qualify inference on private designs. The 21 third-party KRT boards and two generated rule fixtures retain their separate provenance.
- Decision 15: real widths and clearances for the stand-in. Whether the ordinary rule corpus's
  high-voltage nets move to nets with the copper gap (it moves the gate's baselines).
- Decision 4: how many more vias the escape planner may cost to be on by default. Today's figure
  (item 29): +38.3% on the 8 demos (1192 to 1648) for 34 more connections; the working limit is +15%.
- The stray remote branches (decision 8): `item-7-ipc-plugin`, docs/physical-analogies-sources
  (a branch, not a folder) and `feature/quality` are deletable once compared with their squash commits;
  `wip/item-24-study-data` was reviewed and superseded by the merged PR #81;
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
- Before item 37 the reader split `"TA-101"-1` into two missing pins. With #78 merged, the
  session contains that net and KiCad and the router agree on coldfire’s open connections.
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

- **GCC 16.2.0 with libstdc++ against Clang 23.1.6, 2026-11-28** (Lee's PC, `main` `111d29b`, 3 interleaved rounds, all 8 demos, `--threads 32 --large-pages`, PC in use; `bench/sweeps/2026-11-28_gcc-vs-clang/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)): sum of medians 176.07 s against 176.09 s, no board resolved, every session and expansion count identical. The MinGW-w64 GCC build passes 353 of 353 tests with warnings as errors. Not kept as a change: the build stays Clang and C++20.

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
