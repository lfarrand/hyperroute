# HyperRoute roadmap

The [implementation plan](PLAN.md#4-the-items) sets priorities and dependencies.
This page records what the project has built and where measurements changed
the next steps. The early “Next” lists below describe decisions at the time.

## Merge Train 31 at 31 December 2026

Merge Train 31 completes 26 items across Phase CF (**739**, **742**, **744**,
**746**, **747**), Phase CN (**792**, **793**, **794**, **795**, **796**,
**797**, **798**, **799**, **800**, **801**, **803**, **804**, **805**, **806**,
**807**, **808**, **809**), Phase CS (**845**, **848**), and Phase DU (**1043**,
**1044**), bringing the plan to **1,047 items** with **764 done**.

- **Native exchange, backdrills, rigid-flex, `.hyp` export, physical DRC, in-memory zone refill, cross-platform I/O, and project symbols.**
  Boards now preserve native net chains with named paths (739), keep both top
  and bottom via backdrill cuts through editing and verification (742; importer
  follow-up tracked under item 1047), enforce regional rigid-flex layer stacks
  during search and verification (744), qualify assisted copper edits before
  approval (746), and export checked routed `.hyp` files via `--export-hyp`
  (747). Benchmark, CI, and packaged KiCad plugin DRC tools now compare
  physical findings across rebuilt UUIDs and fail closed on incomplete or
  cap-saturated reports (845). An integer-nanometre KiCad-10-parity in-memory
  copper zone refiller accelerates internal trial refills and supports opt-in
  `--protect-thermal-spokes` spoke reservation while keeping `kicad-cli`
  authoritative for sign-off (848). Cross-platform file publication, symlink checks,
  and Windows rename retries are hardened in the GUI runner, Prompt Studio, and
  design-block publisher (1043). The CLI and schematic editor can generate
  `HyperRoute.kicad_sym` with all 30 built-in symbols and register it in
  `sym-lib-table` without clobbering user entries (1044).
- **Electrical, protection, EMC, thermal, and high-speed audits.** New verified
  checks cover cross-domain back-powering and POR hold (792), 2D shunt spreading
  and PWM sampling (793), mains MOV runaway and fuse clearing (794), connector
  shell ESD bonding and return corridors (795), 2D surface flux/humidity
  leakage (796), bootstrap UVLO and ZVS boundaries (797), inductor stray-field
  pickup, ferrite bias, spiral cutouts, and near-field scans (798), electrolytic
  seal-life caps and Day-1/Year-N aged rail verification via `--aging-years`
  (799), three-terminal feedthrough ESL (800), xSignal high-speed reach,
  repeater topology, ESD capacitance, snapback, and choke mode conversion (801),
  RF antenna tees, coaxial switch contacts, and U.FL jumper crossover (803),
  broadband two-ended PoC choke-ladder isolation, anti-resonance holes, and
  DC bias saturation (804),
  SAC305 soldering liquidus envelopes, via thermal-relief penalties, and
  isolated AlN thermal-jumper rankings (805), coupled MIPI C-PHY 3-wire trios
  and combo pinouts (806), nonuniform SSC receiver and tracking-CDR eye replay
  (807), I2C/I3C buses, aged optocouplers, rated zero-ohm jumpers, and bench
  FIFO capture integrity (808), and isolated battery, SIMO, thermoelectric, and
  UHF RFID calculators (809).
- **Open-item foundations (defaults unchanged).** Opt-in `KR_APPLE_CPU_TRIAL`
  stays `OFF` by default while item 831 awaits exclusive M5 Max and M4 Pro
  timing runs. Read-only `--audit-cuts` and `--cut-max-gap-mm` check planar
  cut capacity and advisory board crossing slack while item 847 awaits an
  exclusive `< 1 s` StudyPC timing check. Track C1 adds board-grounded local
  copilot checks and the **HyperRoute: Open Copilot** KiCad 10 IPC action while
  items 1021 and 1022 await installed worker packaging and live qualification.
  Track C3 adds the offline `tools/ai_rlvr_distill.py` harness and M4 Pro sweep
  while item 968 awaits real-tier qualification.

## Merge Train 30 at 31 December 2026

At `42e19c128` the default router is deterministic, multi-core and CPU based.
The KiCad 10 IPC plugin runs the round trip in the editor. The standalone
desktop app can launch jobs and inspect boards. [Native formats](CROSS_FORMAT.md)
include supported KiCad, Altium and Allegro inputs. Session checks still need
confirmation inside the licensed destination editors.

- **Desktop distribution.** Commit `8dd447f21` added [GUI ZIPs](USER_GUIDE.md#standalone-desktop-archives)
  for Windows x86-64, Linux x86-64 and macOS arm64. The workflow collects
  them separately. Tag publication still selects the nine CLI and plugin ZIPs.
  Verify publication and the Python helpers for prompt generation before release.
- **Qualification.** The [four StudyPC slots](BENCHMARKS.md#four-overnight-slots)
  recorded 6,729/7,523 connections, 15 complete boards, 465.71 s in one default
  pass and no new errors on the 29 development boards. The [six larger boards](PERFORMANCE.md#slot-4-large-boards-and-interactive-work)
  exposed the `polarfire-som` drill floor. The [sealed decisions](BENCHMARKS.md#sealed-evaluation-log)
  keep the variant portfolio optional and retain current defaults.
- **Hardware.** Zen 5 vector operations, RX 9070 XT HIP and Vulkan kernels,
  Studio ray tracing and [Mac field solvers](BENCHMARKS.md#apple-silicon-on-30-december-2026)
  have measured workloads. The CPU verifier remains authoritative. The
  [tiled Linux study](PERFORMANCE.md#tiled-video-scaling) reached 46,656
  connections and identified clean-up as the fastest-growing phase.
- **Build checks.** The item 146 Linux x86-64 record (`948cfc4ab`) checked
  hardened libstdc++, 12 golden hashes, GUI analysis with clang-tidy-18 and
  eight AVX2 mutations. Tests caught all eight. AVX-512 was outside the audit.
  Full CTest still reported two failures in the hardened build and one in the
  ordinary build. This record alone cannot clear release checks.

## Work ahead

The [plan](PLAN.md#4-the-items) covers **1,047 items across Phases A–DU**, with 764 done.

First correct the drill minimum and repeat the failing round trip. Investigate
corridor profiling overhead, clean-up growth and the cost of the last open
connections. Keep changes to defaults subject to all-board DRC and connectivity
checks. Some Merge Train 30 engines have library tests but still need editor
integration. See the [architecture notes](ARCHITECTURE.md#integration-at-merge-train-30).

| Phase | Items | Remaining work |
|---|---|---|
| DA | 920–925 | Connect streaming, cancellation, change previews, missing-input prompts and pack setup to one desktop workflow. |
| DB and DC | 926–950 | Integrate and validate field solvers, meshing, packaging reliability and multiphysics results against independent references. |
| DD | 951–958 | Bring spatial questions, fast local queries, progressive checks, review, citations and session recovery into the editor. |
| DS | 1021–1028 | Verify Local AI in the installed GUI and KiCad 10 plugin, then add offline evidence replay and privacy controls. |
| DT | 1029–1042 | Test the [Parallel CLI proposals](research/hyperroute-parallel-cli-blindspots-2026-12-31/NOTES.md) in three waves. See the [planning horizons](#three-planning-horizons). |
| DU | 1045–1047 | Fix remaining verified placement preview, HIP portability, and two-face backdrill importer follow-ups from PRs `#486` to `#504` (items 1043 and 1044 done). |

### Local AI from Round 5 to Round 6

The [Local AI audit](research/hyperroute-local-ai-ux-audit-2026-12-31/NOTES.md)
maps 15 actions to Phase DS and items 813 and 968.

- **Wave 67 (1021–1025).** Inspect the selected object before setup, show
  which checks ran and share one worker. Verify interruption, source jumps,
  review and one-step Undo in installed hosts. Test the first 60 seconds
  with 12 new designers.
- **Wave 68 (1026–1028).** Replay an answer across revisions, offer a
  RAM-only consultation and reproduce a verified error with synthetic data.
  Keep confidential sessions out of history and export.

The [M5 Max Round 5 record](../bench/sweeps/2026-12-30_v8-optionb-r5-m5max/README.md)
shows more correct answers overall for each export. Lite, Fast and MoE lost
answers their parents got right. Pro guessed missing facts and failed Auto-Fix.
**None qualified.** The [RX 7900 XTX release check](../bench/sweeps/2026-12-30_ai-live-qual-ub5-rx7900xtx/README.md)
also failed its policy check. The desktop worker and a release-approved model
are separate deliverables.

Round 6 needs new independent evaluation material, no regressions, grounded
citations, safe refusal and verified edit, undo and rollback behaviour. Do not
reuse the retired evaluation set. Hardware checks and offline signing still
apply. Item 968 proposes training smaller models on verifier-checked examples
from other tiers and using reinforcement learning with verifiable rewards
(RLVR). This work is planned. It does not activate learning on a user's board.

## HyperRoute 2030+

These five proposed phases follow the [vision study](research/hyperroute-2030-vision-2026-12-30/NOTES.md).
The item ranges identify scope and carry no release date.

| Phase | Items | Planned outcome |
|---|---|---|
| DE | 959–964 | Check power sequencing, firmware and FPGA pin ownership and sampling windows. Carry fabrication proofs with reusable designs and merge board changes by meaning. |
| DF | 965–968 | Connect local instruments, calibrate simulations from measurements, select test coupons and train models against verified results. |
| DG | 969–971 | Explore curved routing, integrated passives and redundant channels with physical separation guarantees. |
| DH | 972–976 | Design test fixtures and boundary-scan vectors, qualify replacements, model solder yield and support repair. |
| DI | 977–980 | Extend routing to chiplet interposers, photonics, conformal structures and extreme environments. |

## Three planning horizons

On 31 December 2026 eight reviews added [40 open items](PLAN.md#three-planning-horizons-31-december-2026).
The [proposal index](research/hyperroute-vision-2026-12-31/NOTES.md)
maps 107 suggestions to Phases DJ–DR. Two Parallel CLI sweeps added 14 more
items in Phase DT. The 24 suggested changes to existing tests have no new
item numbers. The horizons guide research and development. Release dates remain open.

| Horizon | Phase | Wave | Items | Planned outcome |
|---|---|---:|---|---|
| Short term (2 weeks to 3 months, v0.2–v0.4) | DJ | 58 | 981–984 | Route choices in the editor. Show the cost of a choice before committing copper. Keep the routing evidence separate from the interactive preview. |
| Short term (2 weeks to 3 months, v0.2–v0.4) | DK | 59 | 985–990 | Assembly and fabrication checks before ordering. Find a concrete failure on the selected build, price the correction and check whether the workshop can reuse existing tools. |
| Short term (2 weeks to 3 months, v0.2–v0.4) | DL | 60 | 991–996 | First power, repair and review. Use the same revision and variant for bench predictions, repair drawings, offline handoff and change review. |
| Medium term (3 to 18 months) | DM | 61 | 997–1000 | Route bounds and signal integrity. Test a bound against exact small instances before using it to guide search or reduce the number of field solves. |
| Medium term (3 to 18 months) | DN | 62 | 1001–1005 | Drive electronics, field failures and production. Trace a measured failure to a design choice or a production step. Keep the conditions under which that conclusion holds. |
| Medium term (3 to 18 months) | DO | 63 | 1006–1008 | Safety cases and hardware assurance. Connect claims to evidence, expose missing coverage and limit what leaves the project. |
| Longer term (18 months to 5+ years) | DP | 64 | 1009–1013 | Patterned surfaces and package interfaces. Design copper, cooling and signal paths together, then check the manufactured geometry against independent measurements. |
| Longer term (18 months to 5+ years) | DQ | 65 | 1014–1017 | Moving circuits and specialized devices. Model the path between operating states. Verify the delivered electrical or field response over the full sequence. |
| Longer term (18 months to 5+ years) | DR | 66 | 1018–1020 | Manufacture, recovery and product service. Compile a product promise into manufacturing, operating and recovery steps that a second team can replay. |
| Short term (2 weeks to 3 months) | DT | 69 | 1029–1033 | Check sensor handling, cumulative X-ray dose and sleep current. Constrain Local AI tokens and test compiled rules against the interpreter. |
| Medium term (3 to 18 months) | DT | 70 | 1034–1038 | Trace light-induced faults, correct measured die shift, check isolation and precision inputs, and confirm layout intent before adapting repeated rooms. |
| Longer term (18 months to 5+ years) | DT | 71 | 1039–1042 | Check access before bonding and film deposition on cold optics. Test dense GPU products and ultrasonic links through sealed metal walls. |

## Track width and clearance (item 499, 26 December 2026)

A [route stage](USER_GUIDE.md#track-widths-and-clearances) can use a nominal value above each minimum.
This lets a track cross a narrow channel and return to its nominal width.
The plan report identifies each section below target.

## Topology lock (item 500, 26 December 2026)

The [native board API](USER_GUIDE.md#move-one-bend-with-a-topology-lock) can move one bend to increase clearance.
It keeps the path on the same side of each obstacle. KiCad locks stay rigid.

## Mask and paste openings (item 446, 26 December 2026)

The [aperture check](USER_GUIDE.md#check-mask-and-paste-openings) compares each face of the board with the actual KiCad plots.
It can find a change in shape when the pad center stays in the same position.

## Differential pair names (item 447, 26 December 2026)

The [pair check](USER_GUIDE.md#check-differential-pair-names) reports differences between HyperRoute and KiCad.
KiCad can omit the gap check for a pair that HyperRoute accepts. The check preserves the original names and pair intent.

## Schematic viewer (item 419, 26 December 2026)

The [desktop viewer](USER_GUIDE.md#edit-a-schematic) shows each use of a child sheet in the tree.
The full sheet path identifies the instance. The viewer keeps a separate view for each path.

## Local PCB workspace (items 415 and 416, 26 December 2026)

The [desktop workspace](USER_GUIDE.md#edit-a-local-board) shows the board and its layers beside the document tools.
The inspector and the board property controls use the same undo history. Item 417 will supply the upper 3D view.

## Copper density and layer symmetry (item 269, 25 December 2026)

The [board audit](USER_GUIDE.md#review-copper-density-and-layer-symmetry) shows each copper layer after a zone refill.
It compares opposite cells, layer totals and dielectric gaps. Use these results for review only.

## KiCad 10 custom rules (item 374)

The placement loop and cross-format router use the native rule engine. The engine
recognizes board layer names, separates via kinds and checks the minimum via drill.
See [the user guide](USER_GUIDE.md#custom-rules-in-a-native-job) for unsupported conditions
and checks that still need KiCad.

## Done: v0.1, correct CPU baseline
- Clean-room DSN reader and SES writer; KiCad 10 round trip verified.
- Grid router with negotiated congestion, through vias and exact clearance enforcement.
- Exact verifier; zero new KiCad DRC violations on the demo set.
- KiCad harness and benchmark runner; about 95% unit-test line coverage.

## Floorplan signals

Item 349 added pin groups and bus counts to the input floorplan.
The report keeps the groups that do not fit in the picture.
The placer does not use the angles or crossings to move parts.

Item 464 added [row guides](USER_GUIDE.md#check-a-row-of-parts) to the floorplan.
The check measures the body of each part against its slot. A named vacancy keeps its pitch.

## Connector placement

Item 103 added edge selection from block regions and outward rotation from the
footprint body and pad bounds. The floorplan can override both decisions.
The placement report records the selected edge and the reason for the turn.

## Compare board revisions

Item 109 added `--board-facts FILE` for Git. It groups copper by net name.
A change to the order of board items leaves the summary unchanged.

## Layout reuse for board revisions

Item 101 added an optional placement command for board revisions.
It keeps legal poses or moves the new placement toward the old layout.
Items 46 and 61 still use reference-free placement for evaluation.

## Next: quality
1. ~~Neck-down at pads~~ (done: `--neckdown-um`).
2. ~~Planes and pours~~ (done: `--skip-net`, `--keep-pours` in the harness, and plane fan-out
   for pads off the pour layer). Next: keep room for thermal spokes around pour-net pads on
   the pour layer, and route pads that tracks cut off from the pour.
3. ~~Per-connection rip-up instead of whole nets in the endgame~~ (done).
4. ~~Wire keepouts that still allow vias~~ (done, and the harness now writes track-only and
   via-only rule areas as `wire_keepout`/`via_keepout` instead of KiCad's full `keepout`).
5. ~~Post-route clean-up~~ (done: a via-removing reroute pass, and pull-tight with 45° doglegs).

## Next: speed (the goal of the project)
1. ~~Profile and tighten the A* inner loop~~ (done: via-legality cache, single-cell fast
   paths, reused heap; interf_u 42 s → 26 s with byte-identical output).
2. ~~Route independent nets in parallel~~ (done: deterministic batches of disjoint windows).
   Next: run the endgame in parallel too, and choose batches by congestion rather than order.
3. ~~Profile the 4-layer boards~~ (done: about 88% of video's time was A*, in a few dozen
   searches that flood large windows) and ~~coarse-grid corridors~~ (done: video's first pass
   2.5x faster). Next: run the endgame in parallel, and order and batch nets by congestion.
4. Then GPU: the CPU router is the reference to beat. Candidate first kernel is wavefront
   expansion within a window (see `docs/research/grok-handover`), on Vulkan or wgpu so one
   kernel covers the AMD card on Windows and Apple Silicon.
5. ~~Benchmark against other autorouters~~ (done: Freerouting, fastroute, AutoRoute and KiCad
   Routing Tools, each at its latest version, recorded as the baseline in
   [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md); see [BENCHMARKS.md](BENCHMARKS.md)).
   hyperroute is the only one with zero new DRC violations, and the fastest to finish
   coldfire, but Freerouting and fastroute complete interf_u cleanly (200 vs 188), and
   fastroute routes more of video (1458 vs 1351, with track-width violations). Next: close those gaps without giving up DRC-clean output,
   and benchmark each routing change against the latest of the others
   (2026-11-19, record 0013: pcb-routing joined the comparison, and it too leaves no new DRC
   violation on the six boards it finishes, routing interf_u 200/200; "the only one" above is
   as found on 2026-11-17)
   (`tools/other_routers.py update` + `bench.py --others` + `tools/bench_history.py record`).

## Next: close the gaps to the other routers (planned 2026-11-17)
1. ~~Failure diagnostics~~ (done: `--explain-unrouted` names, per unrouted pad, the nets on its
   least-conflicting path, the congestion there and the stage that lost it). Used on interf_u,
   it found two things: a legal 84 mm detour the no-sharing second chance couldn't see (now a
   penalised whole-board pass), and our 10 µm margin between our own tracks, which Freerouting's
   clean route undercuts 142 times (now `--routed-margin-um`, 1 µm). Rip-up repair moves the nets
   in the way. interf_u 188 → 193 and StickHub 215 → 224 (of 226), still DRC-clean; video
   1351 → 1343 and coldfire 2x slower are the costs.
   **Not reached:** interf_u 200/200. The 7 left are on the PGA (U9) and the bus connector;
   each needs 2-7 nets moved at once, and deeper repair (depth 3, 6 blockers) found nothing.
   That points at negotiation quality around the PGA rather than the endgame.
2. ~~Benchmark regression gate in CI~~ (done: five demo boards on every push and PR, failing
   on fewer routed connections, any new DRC violation, A* expansions over 5% above the
   baseline, wall time over 1.5x, or any difference between runs and thread counts; see
   [BENCHMARKS.md](BENCHMARKS.md#the-regression-gate)). The `--explain-unrouted` blocker
   search now also allows for the diagnosed net's own clearance zone.
3. ~~Escape planner for fine-pitch parts~~ (done, opt-in: `--escape-planner`). Every pin of a
   fine-pitch part gets a reserved stub and via (straight or dog-leg, alternately outward and
   inward, most constrained pins first), kept only where a connection uses it. KiCad's count,
   0 new DRC: coldfire 514 → 529/534, video 1343 → 1362/1458; StickHub, interf_u and the rest
   unchanged (StickHub's QFN takes too few escapes to be planned). The cost is vias (coldfire
   273 → 406, video 705 → 1005) and, on video, time (913 → 1872 s; coldfire gets faster,
   300 → 207 s), so it is off by default.
   **Not reached:** coldfire 534/534 (5 left). The pins left are ones whose escape exists but whose way
   out on the inner layers is taken: at 0.5 mm pitch a 0.6 mm via every other pin leaves no
   room for a track between vias. Smaller vias (where the fab allows) or negotiation that knows
   about escapes (item 4) are the next levers. interf_u's PGA is 0.1-inch pitch, so the planner
   doesn't apply there.
4. Endgame and repair in parallel, nets batched by congestion: video under 300 s.
5. video to full completion. 6. Post-route via minimisation. 7. Own boards and rule fidelity
   (re-planned as the next item after the gate; part 1 done: custom `.kicad_dru` clearance and
   width minimums reach the router as floors, a rule-fidelity corpus of demo variants with
   POWER-width and 1.5 mm HV-clearance rules is in the CI gate, and the gate fails a net routed
   without its class width. Still to do: Lee's own boards as a second corpus).
8. Incremental routing and the plugin in the GUI. 9. GPU spike with a go/no-go. 10. v0.2.

## Done under the 20-item plan
- **Item 1, the dense-negotiation branch (2026-11-18).** A penalised whole-board search can
  find a path clean by its own vertices that still sits inside a wider net's clearance; the
  cells near that net's conflicting vertices are barred and the search runs again (at most 6
  times). Incomplete nets get the penalised passes once more after clean-up. interf_u 193 → 194
  (/PROG-), 15% more expansions there; the other boards route the same. `--explain-unrouted`
  now checks that direction too and names such a net (`reverse_cells`). The negotiation
  tuning flags (`--pres-growth`, `--hist-increment`, `--astar-weight`) are documented; the
  sweep found no better setting for any of them.
- **Item 2, checks that nothing performed (2026-11-18).** The options are checked against the usage
  text and the README, the version is written once and a release tag must match it, three golden
  sessions must hash the same on Linux, Windows and macOS (they do), the plugin's live flow and a
  Python coverage floor run in the KiCad job, coldfire with the escape planner is gated weekly, and
  MSVC warnings are errors. Each check was seen to fail on a deliberately broken build.
- **Item 4, `router.cpp` split (2026-11-18).** The 3,700-line router is one class declared in
  `src/router_internal.hpp`, with its threading rules, and defined over eight files by stage: the
  run and diagnostics, grid, search, negotiation, endgame, repair, escape planner and clean-up.
  Sessions and work counts are byte-identical on all 8 demos, and the time is unchanged.
- **Item 6, incremental routing (2026-11-19).** Existing copper joins the pads it touches: those
  connections count as routed, a new connection may end on an existing track part-way, and
  `--only-nets`, `--only-parts`, `--reroute-nets` and `--drop-dangling` choose what is routed and
  removed. Moving one part on coldfire and re-routing takes 0.8 s instead of 380 s, with no new
  DRC violation and nothing else changed. Boards without tracks route exactly as before.
- **Item 8, A* memory layout and open list (2026-11-19).** A radix-heap open list on 64-bit keys,
  each node's search state in one 32-byte record, and division-free decoding. Output is
  byte-identical; single-threaded interf_u is 1.31x faster and video 1.25x, short of the plan's
  1.8x (why is in the plan). With two threads the 8 demos take 887 s instead of 1468 s.
- **Item 21, checks that nothing performed, second round (2026-11-19).** The libFuzzer harness is
  built and run in CI, and on its first run found that one existing track far from the board made
  the pull-tight index ask for gigabytes; every bucket table is now bounded by one function. The
  release build can be tried without publishing, and each of its six zips is checked for its own
  contents and a working binary. The weekly gates also run on pull requests that touch their
  source. The one test that waited for the clock no longer does (`cancel_poll_ms`). The briefs
  test checks the required checks, the architecture page's file list and the research archive's
  table against the repository.
- **Item 26, a gate on all 8 demos (2026-11-19).** `full-gate.yml` routes every KiCad demo at
  default settings and holds it to `FULL_BASELINES`: weekly, by hand, and on a pull request that
  edits the baselines. 13 to 17 minutes on a GitHub runner. Until now nothing gated default
  coldfire, video or multichannel. A release needs a green run at the commit being tagged.
- **Item 7, a plugin on KiCad's IPC API (2026-11-19, in progress).** `kicad_plugin/hyperroute_ipc`,
  beside the SWIG plugin: Route unrouted, Route selected nets, Re-route selected parts, Explain
  unrouted. The result is one commit (one undo), read from the session without `pcbnew`
  (`tools/session_copper.py`); the DSN export still goes through `pcbnew`, in a helper process,
  because KiCad 10's API cannot export. Run against a real KiCad 10.0.8 PCB editor with no
  screen, in CI (`tools/ipc_headless_check.py`). Not yet used in KiCad's window by a person, nor
  on Windows: that check on the PC is what keeps the item open.
- **Item 25, corpus tooling and a synthetic stand-in (2026-11-19).** `tools/bench.py --boards`
  routes a folder of KiCad projects with their own rules, `tools/corpus.py` writes its manifest,
  and `tools/bench_history.py record --series` keeps it apart from the demos. The rule corpus
  no longer puts its high-voltage class on fine-pitch pins, which did not make StickHub-rules
  fast (193 s against 248 s). A synthetic stand-in made from the demos is recorded
  as the series `synthetic-hv`: 0 new DRC on all of them. It is not evidence about real boards.
  Since 2026-11-20 it has 19 boards: an HV clearance step is made only where a net has that much
  copper gap, its sources are pinned by hash, and `bench.py` can explain what is left unrouted
  and reads each result against the board's own routing.

- **Item 38, benchmark gap reporting (2026-11-23).** Explained runs classify KiCad open connections,
  retain unmatched evidence from both KiCad and the router, and record the per-board counts.
  PC record `pc/0007` accounts for all eight demos.

## Checked, nothing to do
- Per-layer widths and clearances: KiCad 10's DSN export writes none (only class width and
  clearance, plus `smd_smd` pad-to-pad clearances, which the reader already handles), so
  supporting Specctra `layer_rule`s would not help KiCad users. Custom `.kicad_dru` rules
  aren't exported either: the harness and plugin now translate the clearance and track-width
  minimums they can into rule floors (item 7 below).

## Next: escape routing
coldfire's 24 remaining misses are all on one LQFP-100 (0.5 mm pitch). Negotiation plateaus
at about 74 nets in conflict around it: 80 passes reach 520 of 542 against 516 with 40, and a
cheaper via (`--via-cost 4`) reaches 517. That points at an escape planner: reserved fan-out
stubs (and vias on 4-layer boards) from fine-pitch pads, which other nets can't take, routed
before negotiation.

## Later
Blind, buried and micro vias (partial-span padstacks); differential pairs; length matching;
~~a KiCad plugin that runs the round trip from inside the PCB editor~~ (done:
`kicad_plugin/`, with progress and cancel).
