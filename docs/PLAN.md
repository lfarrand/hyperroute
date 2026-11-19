# HyperRoute: implementation plan, next 20 items

Written 2026-11-18 against `main` = `ad2ffbd` (pull requests #1 to #10 merged) and
`feature/dense-negotiation` = `49930b0`. It replaces the plan of the same morning, which had not
been checked against the repository's CI, tests and settings, and the numbered lists in
[ROADMAP.md](ROADMAP.md). It is written for the model that implements it (Opus 5.5; see decision 6).

**The pull request that completes an item updates this file**: the status in the table of section 4
and in the item's own section, with the date. `tests/python/test_briefs.py` fails if the two
disagree.

Numeric targets are proposals for Lee to adjust. Where a line says "hypothesis", it has not been
measured: measure before building on it.

## 1. Reassessment

### What the recent work established

The project's goal is fast design iteration: routing a board must not be the slow step. Since pull
request #3 the work has mostly bought completion and paid for it in time. (#3's video run was cut
at a 600 s limit, so its total flatters it; coldfire shows the direction.)

| measure (2-core VM, default settings) | #3 | now (`ad2ffbd`) |
|---|---|---|
| all 8 demos, router time | 779 s | 1267 s |
| coldfire | 139 s | 300 s |
| video | 605 s (hit the limit) | 913 s |
| routed, KiCad's count | 2658/2875 | 2691/2875 |

1. **Speed has gone backwards while completion gained 1.2 points.** The largest demo takes 15
   minutes, and 31 with the escape planner. CPU speed moves ahead of the remaining completion work.
2. **Completion by tuning is exhausted.** The sweep (seven settings, three finer grids) ruled out
   every single knob. The open branch gains one connection on interf_u for 9% more expansions. The
   six left need several nets moved at once, which is new algorithm work (item 14).
3. **Incremental routing is the shortest way to re-routes in seconds.** Existing tracks are
   obstacles only (`fixed_wires` in `src/obstacles.cpp`; the router uses them only for escapes, in
   `src/router_escape.cpp` since item 4). The router does not know that pads joined by existing copper are connected, so it
   routes every connection again.
4. **The benchmark set does not look like Lee's boards.** The demos are logic boards. Lee's are
   high-voltage and high-current: wide classes, clearances in millimetres, pours. The one
   high-clearance data point is bad: StickHub with a 1.5 mm rule takes 311 s against 9 s.
5. **The plugin and the harness use an interface KiCad is removing.** Four files import the SWIG
   `pcbnew` module: `kicad_plugin/hyperroute/action.py`, `tools/kicad_roundtrip.py`,
   `tools/rule_corpus.py` and `tests/python/test_plugin.py`.

### New findings from this reassessment

Each is labelled with how it was obtained. "Run" means executed in the planning session of
2026-11-18; "read" means read in the code or settings and not executed.

| # | finding | how obtained | goes to |
|---|---|---|---|
| F1 | KiCad's IPC API in versions 9 and 10 cannot export files; export and headless use arrive in KiCad 11 (KiCad developer documentation, "For Add-on Developers"). An IPC plugin on KiCad 10 therefore cannot ask KiCad for the DSN. | read, on the web | items 7, 18 |
| F2 | SWIG support was removed from KiCad's nightlies; the documentation now says only "a future version" for the release. | read, on the web | items 7, 18 |
| F3 | Withdrawn in review. A stale history page already fails `ctest`: `test_committed_page_is_up_to_date` in `tests/python/test_tools.py` compares the page with a fresh render. The first pass searched for the command-line `check` and missed the test. | read, after a reviewer pointed to it | nothing to do |
| F4 | The plugin's two live-flow tests skip wherever `pcbnew` is missing, and the only CI job with KiCad builds without tests. They run nowhere. | run (2 of 7 skipped); CI read | item 2 |
| F5 | Python coverage is not gated. Measured: 80% overall, `tools/kicad_roundtrip.py` 65%, `kicad_plugin/hyperroute/action.py` 48%. The gap is the code that needs KiCad. | run | item 2 |
| F6 | The escape planner has no gate board. coldfire and video, the boards it changes, are outside the gate. Item 15 wants it on by default. | read | item 2 |
| F7 | "The same output on every platform" is checked on Linux only. No test compares a session across Linux, Windows and macOS. Lee's PC is Windows. | read | item 2 |
| F8 | The version is written three times (`CMakeLists.txt`, twice in `src/cli.cpp`), and the release workflow does not compare the tag with it. | read | item 2 |
| F9 | Every command-line option is in `README.md` today, but nothing checks it. The open branch adds three flags and no README rows. | run (script over `src/cli.cpp` and the README); branch diff read | items 1, 2 |
| F10 | The open branch adds a full-grid `forbid` array to the search context. `allocate()`'s per-context byte count, which sizes the thread pool against `max_scratch_mb`, is unchanged. It is allocated on first use, so only contexts that run penalised passes pay. | read | item 1 |
| F11 | `README.md` ships in the command-line zip with links into `docs/`, which is not in the zip. | read (`release.yml`) | item 20 |
| F12 | `main` is protected: seven required checks, the branch must be up to date, linear history, conversations resolved, administrators included. A documentation-only pull request still runs all seven. | read (GitHub API) | `AGENTS.md` |
| F13 | MSVC warnings are advisory in CI (`KR_WERROR=OFF` on Windows only). | read | item 2 |

Checked and found sound: the branch's `bar_reverse_conflicts` builds its `hits` and `reach` lists
in step (`conflicts()` appends), and `main` and the branch both build and pass their tests here.

### What that does to the order

- **A guard item comes second.** F4 to F9 are checks nothing performs. They are cheap, they touch
  CI and tests and not the router, and every later item leans on them. They go in before the speed
  work changes output on purpose.
- **The escape planner gets a gate board before anything depends on it** (F6).
- **Item 7 must decide how the board reaches the router on KiCad 10** before building the plugin
  (F1). That decision is shared with item 18, so item 7 makes it and item 18 reuses it.
- **Expensive steps, and how the order protects them:**
  - The full benchmark (all 8 demos, then the other routers at a 1200 s cap each) is the costly
    gate. Items whose output must stay byte-identical (4 and 8) prove that with the determinism
    tool and a session comparison, and reuse the last record's comparison with other routers.
  - Anything that needs Lee's PC is collected: the thread sweep (item 3), the GUI check (item 7),
    the 8-thread measurements (items 12, 13) and the GPU decision (item 19). One linked session can
    do the first two together.
  - The release (item 20) is last, after everything that can change output.
- Phases B and C are independent after item 4. Two sessions can run them side by side.

Combined speed target after phase C, default settings, 2-core VM, routed counts not below today's:
**video 300 s or less, coldfire 100 s or less, interf_u 15 s or less.**

## 2. Rules for the implementer

The standing rules are in [AGENTS.md](../AGENTS.md) at the root of the repository, and only there.

## 3. Decisions for Lee

None of these blocks the implementer: each has a working assumption.

| # | decision | working assumption | why | what reverses it |
|---|---|---|---|---|
| 1 | Which of Lee's boards form the second corpus, and may they be committed? | Yes to committing, since the repository is private. Item 5 waits for the boards themselves. | The repository is private. | Lee says no: the corpus lives outside the repository and only result tables are committed. |
| 2 | Where thread scaling is measured. | On Lee's PC through a linked session when one is available; until then the 2-core VM, with the 8-thread targets recorded as not yet measured. | CI and the VM have too few cores. | Lee names another machine. |
| 3 | Are video 300 s and coldfire 100 s on the 2-core VM the right bar? | Yes. | They are the only machine every record so far shares. | Lee sets the bar on the PC after item 3 measures it there. |
| 4 | How many more vias are acceptable for the escape planner to be on by default (item 15)? | At most 15% more than with it off, on the 8 demos in total. This is a target, not today's figure: measured today, coldfire goes from 273 to 406 (49% more) and video from 705 to 1005 (43% more), for 15 and 19 more connections. | Vias are what a designer sees first; the item must cut them, not accept them. | Lee gives another limit; the item's target changes. |
| 5 | Incremental routing (phase B) before raw speed (phase C)? | Yes. | It assumes most waiting is on re-routes after small changes. | First-time full routes matter more: swap the phases. |
| 6 | The implementing model. | Opus 5.5, as named for the earlier plan. It was not named again for this one. | Carried forward. | Lee names another. Nothing in the plan depends on it. |
| 7 | Add coldfire with `--escape-planner` to the CI gate (item 2)? | Yes, if the `kicad-roundtrip` job stays under 25 minutes; otherwise a weekly scheduled job. | F6. It costs CI minutes on a private repository. | Lee prefers the minutes. |
| 8 | Delete the remote branches `feature/quality` and `wip/items-1-2`? | Keep both until Lee says. `feature/quality` has nothing `main` lacks. `wip/items-1-2` has one commit of its own: early versions of tools merged in #8 and #9, and a `wip-runs/` folder of run outputs found nowhere else. | Deleting cannot be undone from the cloud session. | Lee says delete. |
| 9 | Python coverage floor in CI (item 2). | 80% over `tools` and `kicad_plugin`, measured in the job that has KiCad. | It is Lee's stated minimum, and today's figure without KiCad. | Lee wants 90%: the item raises it once the KiCad paths are covered. |

Assumption 6 differs from nothing Lee has decided. Assumption 8 differs from the earlier note "delete
the stray branches": that note did not record that `wip/items-1-2` holds files found nowhere else.

## 4. The items

Status is one of `open`, `in progress`, `blocked` or `done YYYY-MM-DD`.

"Runs" says where the work can be done: **CI** (build, tests and the gate are enough), **VM** (a
cloud machine with KiCad 10, for the full benchmark), **PC** (Lee's machine), **Lee** (needs an
answer or an action from him).

| # | item | runs | touches | depends on | status |
|---|---|---|---|---|---|
| 1 | Land the dense-negotiation branch | VM | router, CLI, gate baselines | | done 2026-11-18 |
| 2 | Checks that nothing performs today | CI | CI, tests, tools, version | | done 2026-11-18 |
| 3 | Per-phase profile, round-trip timing, thread sweep | VM, PC | router report, bench tools | 1 | done 2026-11-18 |
| 4 | Split `router.cpp` (pure move) | CI | router | 3 | done 2026-11-18 |
| 5 | Lee's boards as the second corpus | VM, Lee | bench tools, corpus | Lee | blocked |
| 6 | Incremental routing in the engine | VM | router, reader, writer, CLI | 4 | done 2026-11-19 |
| 7 | Plugin on the IPC API, with incremental modes | VM, PC | plugin, exporter | 6 | open |
| 8 | A* memory layout and heap, identical output | VM | router search | 3, 4 | done 2026-11-19 |
| 9 | Obstacle-aware heuristic | VM | router search | 8 | open |
| 10 | Constant-time clearance for wide and high-clearance classes | VM | router grid, corpus | 3, 4 | open |
| 11 | Congestion-aware global routing | VM | router | 9 | open |
| 12 | Snapshot batches: negotiation that scales with cores | VM, PC | router negotiation | 3, 4 | open |
| 13 | Endgame, second chance, repair and clean-up in parallel | VM, PC | router endgame, repair | 12 | open |
| 14 | Region rip-up and re-negotiation | VM | router repair | 6, 13 | open |
| 15 | Escape planner by default; video to full completion | VM | router escape | 11, 14 | open |
| 16 | Post-route optimisation | VM | router clean-up | 13 | open |
| 17 | Pours and power nets | VM | router, harness | 5 | open |
| 18 | KiCad 11 readiness: the harness without SWIG | VM | tools, CI | 7 | open |
| 19 | GPU backend spike, with a go/no-go | PC | new backend | 13 | open |
| 20 | v0.2 release | CI, PC, Lee | release, docs | 19 | open |

**Can start at once:** items 1 and 2 (they share no files), and item 5's tooling
(`tools/bench.py --boards`) ahead of the boards.

Done before this plan: pull requests #1 to #10 (see [ROADMAP.md](ROADMAP.md) and
[BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md)), and on 2026-11-18 the handover itself: `AGENTS.md`,
this file and `tests/python/test_briefs.py`.

### Phase A: close out, guard, measure, prepare

### 1. Land the dense-negotiation branch

**Status:** done 2026-11-18

**Why.** `feature/dense-negotiation` holds a finished, measured gain (interf_u 193 to 194/200, 0 new
DRC, PROG- now routes) and the tuning flags. Its own diff against `main` is three files. It builds
and its 107 C++ cases pass (run 2026-11-18).

**Do.**
- A unit test in `tests/test_router.cpp` that reproduces a reverse-only conflict: a path whose own
  vertices are clean but which lies inside a wider net's padded disk. A plain corridor beside a wide
  net does not reproduce it, because negotiation moves the wide net. Make the wide net immovable:
  give it as fixed copper, or pin it between obstacles so it has one legal route.
- Tests for `bar_reverse_conflicts` edge cases: the barred cell is one of the net's own terminals
  (must stay open), the hit is a via on another layer, six rounds exhausted, nothing barred, and the
  generation counter wrapping to zero.
- `--explain-unrouted`: add the reverse check, so a path rejected by it is reported as blocked, with
  the wider net named.
- F10: add the `forbid` array to the per-context byte count in `allocate()`, or state next to it why
  it is left out.
- F9: rows in `README.md`'s option table for `--pres-growth`, `--hist-increment` and
  `--astar-weight`, marked as tuning flags that the sweep found no better setting for.
- The interf_u line in `BASELINES` (`tools/ci_regression.py`): routed floors and expansions.
- History record 0008 with `tools/bench_history.py record`.

**Tests.** As listed; `copper_connected()` on every new router test.

**Done when.** Merged, gate green, interf_u 194/200 by KiCad's count on `main`, other gate boards
unchanged.

**Result (2026-11-18).** The gate run on the 2-core VM with KiCad 10.0.8: interf_u 194/200 by
KiCad's count (/PROG- now routes), 0 new DRC on all seven gate boards, determinism green. Every
gate board's session is byte-identical to `main`'s except interf_u's. interf_u takes 14.6% more
expansions (56.2M to 64.4M), more than the 9% first measured; StickHub's routing is unchanged
but its expansions rose 0.1% (the extra re-searches). Both `BASELINES` lines are updated. The
branch's barring and round loop moved into `src/reverse_bar.hpp`, unchanged in output (sessions
compared with the branch tip on StickHub and interf_u), so their edge cases are unit-tested
directly; the generation wrap now reallocates instead of `std::fill`, which GCC 13 flagged with
a false `-Wstringop-overflow`. The router-level test needed a pinned wide net with more
connections than the thin one, one or two negotiation passes and no repair: with more passes,
negotiation leaves the thin net hugging the wide one, the wide net is the only one with
conflicting vertices, and the endgame removes it instead. F10: only `ctx_[0]` runs penalised
searches, so `forbid` is reserved once from `max_scratch_mb`, not per context. The penalised
passes after clean-up now count towards the "whole-board detour" note, which used to be written
before them. Record 0008 holds the 8 demos.

### 2. Checks that nothing performs today

**Status:** done 2026-11-18

**Why.** Findings F4 to F9 and F13. Each is something the project states and no machine verifies.
The speed items change output on purpose; these checks are what tells an intended change from an
accident.

**Do.**
- F9: a test that every option `src/cli.cpp` parses appears in the usage text and in `README.md`'s
  option table, and the reverse.
- F8: one source for the version. Generate a header from `CMakeLists.txt`'s `project(VERSION)` and
  use it for the usage text and `--version`. In `.github/workflows/release.yml`, fail when the tag
  is not `v` plus that version.
- F7: a cross-platform golden test. Route two or three synthetic boards from `tests/fixtures.hpp`
  and compare a hash of the session text with a stored value. It runs in all three `build-test`
  jobs, so a difference between Linux, Windows and macOS fails. Write the hash without a library
  (FNV-1a is enough) and print the new value on failure.
- F4 and F5: in the `kicad-roundtrip` job, run `tests/python/test_plugin.py` and
  `tests/python/test_tools.py` under `coverage`, with `KR_ROUTER` set, so the live-flow cases run
  where `pcbnew` exists. Fail under the floor of decision 9. Fail if a live-flow case is skipped in
  that job.
- F6: a gate entry for coldfire with `--escape-planner` (decision 7): routed floors by both counts,
  expansions, determinism.
- F13: clean the MSVC `/W4` warnings and turn `KR_WERROR` on for Windows. If that is more than a
  small diff, record the count and leave it advisory.

**Tests.** Each check is shown to fail: break the thing it guards on a scratch commit, record the
failure text in the pull request, and remove the break. Unit tests for the option and version
parsers.

**Done when.** All six are in CI and green, each has been seen red once, and the `kicad-roundtrip`
job finishes inside its 45-minute limit.

**Result (2026-11-18).** All six are in CI and green, and each was seen red on one scratch commit
(reverted in the same pull request, which quotes every failure):
- F9: `tools/check_options.py`, run by `ctest`. It found seven options missing from the README
  table on its first run (`--input`, `--output`, `-h`/`--help`, `--version`, `--verbose`,
  `--no-escape-planner`), so the finding's "every option is in the README" was wrong; they are added.
- F8: `kr/version.hpp` is generated from `project(VERSION)`. `tools/check_version.py --sources`
  found a fourth copy the finding missed, in the session header (`src/ses_writer.cpp`). The release
  workflow's tag check was seen red through a CI step with a wrong tag: a tag can't be pushed from
  a pull request.
- F7: `tests/test_golden.cpp`, three boards. Linux GCC, Windows MSVC and macOS Clang give the same
  three hashes; a macOS-only extra space in the session turned macOS alone red. Review asked for
  the verifier and `copper_connected()` on these boards too, which found a bug in the helper: it
  counted each layer's shape of a through-hole pad as separate copper, so a net routed on one
  layer failed it. A plated pad is now one conductor; the helper moved to `tests/route_checks.hpp`
  with its own regression test.
- F4 and F5: the live flow runs in `kicad-roundtrip` (`KR_REQUIRE_LIVE=1`); Python coverage is 89%
  there against the 80% floor of decision 9. The rest of the way to Lee's 90% is the wx dialog in
  the plugin's `Run()`, which no headless job reaches; item 7 replaces that plugin. The step runs
  last with `if: always()`: the red round showed that, placed first, its failure skipped the gate.
- F6: coldfire with `--escape-planner`, `PLANNER_BASELINES` in `tools/ci_regression.py` (539/542,
  KiCad 530/534, 236,854,861 expansions) and a determinism run. In the `kicad-roundtrip` job it
  took that job from about 10 minutes to 16 min 54 s on one run and 25 min 7 s on the next (runner
  speed: KiCad's install alone took 4.5 and 7.0 minutes), so by decision 7 it moved to a weekly
  workflow of its own, `.github/workflows/planner-gate.yml`, which also runs by hand and on a pull
  request that edits it. It was seen red in `kicad-roundtrip` before the move.
- F13: the Windows `/W4` build had no warnings, so `KR_WERROR` is on for all three platforms.

### 3. Per-phase profile, round-trip timing and a thread sweep

**Status:** done 2026-11-18

**Why.** Every speed item needs a number to move. The report has totals only. We cannot say where
video's 913 s go beyond "about 85% is A*".

**Do.**
- In `RouteResult` and the JSON report, per phase (setup and static build, escape planning, each
  negotiation pass, endgame, second chance, repair, clean-up, verify, smoothing): wall seconds,
  expansions, searches, coarse expansions. Seconds inform; expansions stay the gated measure.
- `--profile-searches N`: the N most expensive searches with net, phase, window size, expansions,
  path length, and whether a corridor was used.
- Counters for where time outside A* goes: stamping, conflict counting, exact edge checks, via
  checks.
- Parallel accounting per pass: batches, mean batch size, nets rerouted alone after clipping, and
  the share of expansions that ran inside multi-net batches.
- `tools/bench.py`: record the round-trip stages separately (DSN export, route, SES import, DRC),
  and `--threads 1,2,4,8,16` to sweep one board.
- `tools/bench_history.py`: carry the phase table into records and the page; old records still
  render (schema 2, with schema 1 still parsed).
- A new page `docs/PERFORMANCE.md`: the baseline profile for all 8 demos, StickHub-rules and
  interf_u-rules.

**Tests.** Phase sums equal the totals; counts identical for 1 and N threads; old history records
still render; the report schema is covered by a CLI test.

**Done when.** The baseline is recorded and the page answers three questions with numbers: which
phase dominates on coldfire and on video, what fraction of negotiation ran in parallel, and what
share of an end-to-end run on a small board is KiCad export, import and DRC. The thread sweep on
Lee's PC is recorded, or recorded as not yet run (decision 2).

**Result (2026-11-18).** The profile is in the report (`phases`, `work`, `top_searches`, and the
grid's `grid_nx`/`grid_ny`), `-v` prints it, and `--profile-searches N` lists the costliest
searches. `tools/bench.py` times export, route, import and DRC apart and sweeps `--threads`;
`tools/bench_history.py` writes schema 2 (record 0009 is the first) and still renders schema 1.
Routing is unchanged: every count matches record 0008 and the gate. The answers, in
[PERFORMANCE.md](PERFORMANCE.md):
- Negotiation is the largest phase on coldfire and video, at 52% and 53% of the expansions; the
  rest is mostly second chance (28%) on coldfire, and the endgame (21%) and second chance (17%)
  on video.
- Only 24% of video's negotiation expansions ran in batches of two or more nets (coldfire 5%):
  batches average 1.43 and 1.26 nets. That caps negotiation's thread speed-up at 1.3x on video
  with today's grouping, so item 12's 5x at 8 threads needs batching changed first. The VM sweep
  on interf_u gave 1.0x at 2 threads.
- KiCad's export, import and DRC are 94% of an end-to-end run on ecc83-pp, 50% on
  complex_hierarchy and 12 to 26% on the other small demos.
- Also found: the costliest searches are whole-board searches after negotiation, and 12 of the
  20 listed fail, some identically more than once (input for item 13); on the rules boards exact
  edge checks make an expansion about 12x dearer (StickHub-rules: 250 s).

The thread sweep on Lee's PC is not yet run (decision 2): this session reached the PC but had no
folder connected to it. The command is in PERFORMANCE.md; it can share a linked session with
item 7's GUI check.

### 4. Split `router.cpp`

**Status:** done 2026-11-18

**Why.** One class of 3,356 lines in one file. Items 6 to 16 all change it. Splitting first keeps
their diffs reviewable and lets two sessions work without colliding.

**Do.** A pure move: `router_grid` (grid choice, static stamping, via classes, terminals),
`router_search` (A*, corridors, connection routing), `router_negotiate`, `router_endgame`,
`router_repair`, `router_escape`, `router_cleanup`, with shared state in an internal header. Keep
`Ctx` and the shared maps in one place with their threading rules written next to them. Update
`docs/ARCHITECTURE.md`.

**Tests.** None changed except includes.

**Done when.** Sessions byte-identical and expansions equal on all 8 demos before and after; item
2's golden test unchanged; coverage not lower.

**Result (2026-11-18).** `GridRouter` is defined once in `src/router_internal.hpp`, with the
threading rules at its top (what a worker may write, what is frozen while a batch runs, and the
atomic exceptions). Its member functions are split over `router.cpp` (the run, its phases, the
profile, export and `--explain-unrouted`), `router_grid`, `router_search`, `router_negotiate`,
`router_endgame`, `router_repair`, `router_escape` and `router_cleanup`. Bodies moved verbatim;
helpers of a few lines stay in the class. Two decisions:
- The endgame was inline in `negotiate()`. Its conflict-settling loop and the second-chance lambda
  became the members `settle_conflicts` and `second_chance`, with their counters in an
  `EndgameTally`, so that `router_endgame.cpp` exists. That is the only change that is not a move.
- The A* helpers that `search_window` calls (`edge_blocker`, `exact_ok`, `via_check`, the
  occupancy tests) sit in `router_search.cpp` with it, so they can still be inlined there.

Checked: on all 8 demos the sessions are byte-identical to `main` (`d51f4a7`), with the same
expansions, searches, per-phase work and counters, and 0 new DRC violations (record 0010). The
golden test and all 133 `ctest` cases pass; `tools/ci_regression.py` and `tools/determinism.py`
pass on the CI gate's boards, rules boards included. Time is unchanged within noise: an
interleaved A/B, four runs each, gave interf_u a median of 41.5 s against 42.4 s and pic_programmer
5.76 s against 5.83 s. Line coverage of `src` and `include`: see the pull request.

**Follow-up review (2026-11-19).** A second review of #16 found the move and the two new members
faithful to the code they replaced, and the threading rules true of the code. Three things were
fixed. No test reached the endgame's third step: keep a net's clean connections and drop the rest
(`seed_state`). That step runs when a time limit or a cancel cuts the endgame short;
`router_endgame.cpp` was the router's least-covered file in CI (88% of lines). A test now cancels
a run as the endgame starts and checks that the conflicting nets are trimmed, legal and
connected. The header's file map and `README.md`'s layout row now name `router_incremental.cpp`
(item 6). The header's list of state frozen during a batch now includes `batch_seeds_`, which
workers read. No routing change, so no benchmark record.

### 5. Lee's boards as the second corpus

**Status:** blocked

**Why.** Finding 4 of the reassessment. Its results may reorder items 10, 15 and 17.

**Do.**
- `tools/bench.py --boards <dir>`: route any folder of `.kicad_pcb` projects with their own rules,
  scored as the demos are. This part can be built before the boards arrive.
- A corpus manifest (board, layers, classes, largest clearance, pours) and a history series separate
  from the demos.
- Per board: routed count, time, new DRC, `--explain-unrouted` output, the rule notes (custom rules
  the router could not apply), and a comparison with Lee's own routing (vias, track length) where
  the board is already routed.
- A findings section in `docs/BENCHMARKS.md`: what failed and which item covers it.

**Tests.** The `--boards` path with a synthetic folder; manifest parsing.

**Done when.** Every board round-trips with 0 new DRC, results are recorded, and each gap is mapped
to an item or added as a new one. Blocked on decision 1.

### Phase B: iteration workflow

### 6. Incremental routing in the engine

**Status:** done 2026-11-19

**Why.** Finding 3. This is the item that makes a re-route take seconds.

**Do.**
- **Connectivity from existing copper.** At start, build each net's connected groups from
  `fixed_wires`, `fixed_vias` and pads (union-find with exact geometry). Connections already made
  count as routed and are reported as `connections_existing`.
- **Existing copper as tree.** The grid cells on a net's fixed copper become terminals of their
  group, as `add_escape_terms` does for escape stubs, so a new connection may join an existing track
  part-way. Generalise that code; do not write it twice.
- **Modes.** `--incremental` (the default when the DSN has wiring), `--only-nets <list|@file>`,
  `--only-parts <refs>`, `--reroute-nets <list>`.
- **Stale copper.** `--drop-dangling` removes a net's existing segments that no longer reach a pad,
  walking back from the dangling end to the first junction. The SES writer omits what was dropped
  and the report lists it.
- **Cost that scales with the change.** Use item 3's numbers. If static build dominates a small
  re-route on a large board, build the grid over the bounding region of the nets to route plus a
  margin, widening on failure.
- Fixed nets never move in this item. Moving neighbours on request is item 14's machinery.

**Tests.** Connectivity through tracks, vias, T-junctions and pad overlaps; a half-routed net gets
only its missing connection; joining part-way along a fixed track; dangling removal stops at
junctions; an existing track that violates clearance is reported, not kept silently. Round trip:
route coldfire fully, move one part, re-route.

**Done when.** After moving one part on coldfire, the re-route finishes in under 10 s on the 2-core
VM with 0 new DRC, untouched nets byte-identical in the session, and no more unrouted connections
than the full route had. A gate entry holds this.

**Result (2026-11-19).** Met. On the 2-core VM, coldfire routed by this branch, C105 moved 1.5 mm
and re-routed with `--only-parts C105 --drop-dangling`: 0.78 s (1,760 expansions), 0 new DRC
violations, 18 unrouted connections as after the full route (20 on the moved board), every net
without a pad on C105 the same numbers in the session as in the DSN, and in KiCad the same
tracks to within 0.3 µm (KiCad's DSN rounding, below). Before this item the same re-route took
380 s and left more unrouted than the full route. Three harder moves on coldfire (C110 by 4 mm,
the 16-pin U202 by 3 mm, Q101 by 2.8 mm) took 0.6, 2.9 and 1.2 s and also passed every check;
U202 ended one connection better than the full route.
- What was built: `src/existing.cpp` (which pads existing copper joins, by exact geometry;
  `--reroute-nets` and `--drop-dangling` removal) and `src/router_incremental.cpp` (a group's
  pads join the tree together; its copper's grid cells are terminals, so a connection may join a
  track part-way; the routed count is pads less parts). Options `--incremental` (on when the DSN
  has wiring), `--no-incremental`, `--only-nets`, `--only-parts`, `--reroute-nets`,
  `--drop-dangling`; report fields `connections_existing`, `nets_not_selected`,
  `removed_copper`, `existing_violations`. Not done as the plan asked: the escape stub code was
  not generalised. The rule is the same (a cell whose centre is on the copper, where the net's
  track fits), but an escape adds the cells of its planned path, not every cell on its copper,
  so moving it onto the new loop would change the planner's routes (and its gate baseline).
- Cost scaling: not needed. The static build is 1.2 s on coldfire, and the whole re-route of
  every incomplete net (no `--only-parts`) 3.9 s.
- Gate: `tools/incremental_check.py` (route, move a part, re-route, check with KiCad) runs on
  pic_programmer (Q1 moved 3 mm, 0.19 s) in the `kicad-roundtrip` job, and on coldfire weekly in
  `incremental-gate.yml`. It compares DRC violations by place, not by item UUID: importing a
  session gives every track a new UUID.
- Unchanged where there is no wiring: the 8 demos route byte-identically to `main` with equal
  expansions (record 0011), the golden test is unchanged, and the gate and determinism pass.
  Incremental runs are deterministic too (coldfire moved, with and without `--only-parts`).
- Found: KiCad's DSN export writes about six significant digits, so existing copper more than
  100 mm from the origin moves by up to 0.5 µm in any DSN round trip. That is KiCad's; the session
  repeats the DSN exactly.
- Not done: existing copper is never moved (item 14), so a part moved onto another net's track
  leaves that short, reported in `existing_violations`. The plugin's modes are item 7.

### 7. Plugin on the IPC API, with incremental modes

**Status:** open

**Why.** Finding 5, F1 and F2. The plugin is how Lee uses the router, and it has never been checked
in the GUI.

**Do.**
- **First, decide how the board reaches the router on KiCad 10** (F1: its IPC API cannot export).
  Try in this order and record the result in `docs/USER_GUIDE.md`:
  1. the IPC plugin's own process imports KiCad 10's `pcbnew` to export the saved board, as
     `tools/kicad_roundtrip.py` does now (check that the plugin's interpreter can import it);
  2. the plugin builds the DSN from the board objects the IPC API returns (pads, outlines, rules);
  3. a native `.kicad_pcb` reader (large; only if 1 and 2 fail).
  Whatever is chosen is a module shared with item 18.
- A new IPC plugin (`plugin.json` manifest, `kicad-python`) beside the SWIG one, which stays until
  KiCad 10 support ends.
- Actions: **Route unrouted**, **Route selected nets**, **Re-route selected parts** (drops their
  dangling tracks, then routes), **Explain unrouted** (a table; choosing a row selects the pad).
- Results arrive as one undo step. Cancel keeps what is routed. Progress shows the phase and the
  nets in conflict.

**Tests.** The `tests/python/test_plugin.py` pattern with the API mocked; a headless IPC test in CI
if KiCad's API server runs there (verify before relying on it).

**Done when.** On KiCad 10 on Lee's PC: moving a part on one of his boards and choosing "Re-route
selected parts" finishes in under 10 s and is undone in one step. Needs Lee, or a session with
computer use on the PC, for the GUI check. Until then the item is merged with the GUI check recorded
as outstanding and stays `in progress`.

### Phase C: CPU speed

Each item says whether output must stay identical. Where it may change, the pull request updates the
gate baselines and item 2's golden hashes, and shows before and after per board.

### 8. A* memory layout and heap, with identical output

**Status:** done 2026-11-19

**Why.** About 1.7M expansions per second per thread. Each neighbour visit reads roughly ten
separate full-grid arrays, each a likely cache miss, and each pop derives x, y and layer by integer
division.

**Do (candidates; item 3's profile chooses the order).**
- Pack per-search node state into one 16-byte record (g, parent, generation, direction).
- Pack the read-only per-node data the inner loop needs into one record, and the negotiated data
  (count, margin count, history) into another.
- Carry x, y and layer in the heap item, or decode with precomputed reciprocals.
- A 4-ary heap with the same total order (f, then node index), so the pop sequence is unchanged.
- Fold the `goal`, `term` and `neck` generation tests into one flag byte per node per net.
- Prefetch neighbour records on pop.
- Measure `-O3` against `-O2`, link-time and profile-guided optimisation for the release build.

**Output.** Identical. Anything that changes rounding is out of scope.

**Tests.** Existing suite; the golden test; the determinism tool.

**Done when.** At least 1.8x expansions per second, single thread, on interf_u and video; sessions
byte-identical and expansions equal on all 8 demos; both sanitizer jobs green.

**Result (2026-11-19).** The 1.8x was not reached. Output is identical; the speed-up is 1.31x
on interf_u and 1.25x on video, single-threaded:
- interf_u, the whole route: 30.2 s to 23.1 s (interleaved A/B against `main`, 3 runs each).
- video, a fixed deterministic slice (one negotiation pass, no repair, no clean-up): 622 s to
  497 s; 1.36x in negotiation (1.84 to 2.49 M expansions/s), 1.24x in the endgame and second
  chance. Not interleaved: the VM drifts by about 10% between runs.
- With two threads the gain is larger: all 8 demos 1468 s to 887 s (record 0012; interf_u
  1.79x, coldfire 1.62x, video 1.67x), presumably because the packed records cut the memory
  traffic two threads compete for. Not interleaved either.
- Identical: sessions byte-identical and expansions and searches equal on all 8 demos, the
  golden test unchanged, the gate and determinism pass, and the video slice's session matches
  byte for byte.

What was built, each measured on its own on interf_u (single runs, so each figure is approximate):
- The open list as one 64-bit key per entry (f's bits mapped to an unsigned order above the node
  index) in a 4-ary heap (1.12x), its pop branchless (1.11x), then a radix heap with a small exact
  4-ary heap for keys pushed below the last pop (1.08x). Any exact priority queue pops the same
  sequence for a total order; `tests/test_astar_heap.cpp` checks both against `std::push_heap`.
- A node's search state in one 32-byte record (cost, parent, direction and the seen, terminal,
  goal, neck and tree marks: the plan's "fold the generation tests"), and the via memo and
  own-via mark in one record per cell. Little on interf_u, whose grid mostly fits in cache.
- Node decode without division (Lemire's exact multiply-high), checked exhaustively for small
  indices and at random for the rest.
- The via disk's occupancy max split by mode: a straight max with sharing (6% in negotiation).

Measured and not kept: prefetching the next node's rows (2%, within the noise); scanning the via
disk by runs of cells (no change); LTO (no change); `-O2` against `-O3` (the same); PGO (9.5% on
interf_u, none on video, and a training run in the release workflow on three platforms, MSVC's
different; not adopted).

Why the rest is out of reach without changing output: the open list is still about a quarter of
the A* loop, because stale entries stay (a decrease-key heap would change which nodes the 1e-4
stale tolerance lets be expanded twice). The parent-chain walk for nearby own vias is about
10% (caching the via ancestors is exact only if no node is re-parented after its children were
reached, which float rounding doesn't guarantee). The via occupancy max is about 13%. The
rest is cache misses on neighbours. Larger gains need fewer expansions, which is item 9.
Not done: the read-only and negotiated per-cell records (estimated at 5% at most from the
profile), and caching Prim's pad distances in `route_net_from` (`hypot` is 3% on video; exact,
but it rewrites the loop item 6 rewrote, so it waits for #17 to merge).

### 9. Obstacle-aware heuristic

**Status:** open

**Why.** The heuristic is the octile distance to the target's bounding box. It knows nothing about
walls, so a search that must go round a dense part floods its window.

**Do.**
- For a connection whose window exceeds a threshold, or whose search passes an expansion count
  without reaching the goal, run a backward Dijkstra from the target set on the coarse grid with
  layers projected. Use `h = max(octile, coarse_distance - slack)`, with the slack chosen so h never
  overestimates.
- Cache the distance map per net tree while the tree is unchanged.
- Keep corridors, then measure whether they are still needed.
- The repair budget is a fraction of negotiation's expansions: fix it to absolute values or
  re-derive the fraction, and say which.

**Output.** Changes. Baselines updated.

**Tests.** Admissibility on random boards with walls (h never exceeds the true cost); cache
invalidation when the tree changes.

**Done when.** Total expansions down at least 30% on coldfire and on video, no board routes fewer by
KiCad's count, 0 new DRC.

### 10. Constant-time clearance for wide and high-clearance classes

**Status:** open

**Why.** Finding 4. A net in a wide or high-clearance class tests a disk of cells per move, so the
cost grows with the square of the clearance. **Hypothesis:** this, as much as the sealed-in pins, is
behind StickHub-rules taking 311 s. Confirm with item 3's profile before building.

**Do.**
- **Static side:** per layer, a distance field to the nearest foreign static copper, capped at the
  largest class radius, built once with an exact Euclidean distance transform. A disk test becomes
  one comparison; the exact check stays for the band the grid cannot decide.
- **Occupancy side:** one count map per distinct class radius. Stamps write each map at its radius;
  a lookup is one cell.
- Own pads are handled as now.
- Fix `tools/rule_corpus.py` so the high-voltage rule does not land on two pins of a fine-pitch
  part, and keep the old layout as a second, deliberately hard case.

**Output.** Identical if the disk and the field agree cell for cell; a test asserts that on random
boards and classes. If exact agreement costs too much, accept a baseline change and show it.

**Tests.** Disk against field; stamping and unstamping restore every map.

**Done when.** StickHub-rules under 30 s and interf_u-rules no more than 25% slower than interf_u,
both with 0 new DRC; StickHub-rules joins the gate.

### 11. Congestion-aware global routing

**Status:** open

**Why.** Negotiation on video never converges: it ends with about 215 nets in conflict and the
endgame does the rest. Corridors are chosen without regard to congestion.

**Do.**
- A coarse graph from the existing coarse cells per layer. Each boundary gets a capacity: the tracks
  that fit through its statically free cells at the default pitch. Vias get a per-cell capacity.
- Route every connection on the coarse graph with negotiated congestion over capacities.
- Detailed search runs inside the assigned corridor widened by two coarse cells, and falls back to
  the full window on failure.
- Every few detailed passes, re-plan the nets still in conflict with real occupancy as demand.
- Layer assignment from the coarse route biases; it does not forbid.
- Small boards skip the stage.

**Output.** Changes. Keep it behind `--global-route` until the numbers hold on all boards.

**Tests.** Capacity calculation; a coarse route respects capacity where a solution exists; fallback
when the corridor fails.

**Done when.** video's expansions down at least 40% against item 9's result with at least as many
routed; interf_u, StickHub and pic_programmer route no fewer and take no more expansions; 0 new DRC.

### 12. Snapshot batches: negotiation that scales with cores

**Status:** open

**Why.** A batch may hold only nets with disjoint windows, and a big net's window covers the board,
so much of each pass is serial. During sharing passes overlap is harmless: two nets on one cell
conflict, and negotiation exists to resolve that.

**Do.**
- In sharing passes, route a batch against a frozen snapshot of the maps and stamp results back in
  net order, without disjoint windows and without clipping. The result depends on batch composition,
  not on the thread count.
- Bound staleness: batch size shrinks with the pass number and where nets share a congested region.
  Record every schedule tried.
- No-sharing phases keep disjoint windows.
- Check `max_scratch_mb` at 16 or more threads on video's grid.

**Output.** Changes.

**Tests.** Identical sessions for 1 and N threads; a batch of overlapping nets ends conflict-free.

**Done when.** Negotiation on video at least 5x faster at 8 threads than at 1 (decision 2 for the
machine), total expansions within 10% of the sequential run, routed counts not lower, determinism
green.

### 13. Endgame, second chance, repair and clean-up in parallel

**Status:** open

**Why.** These phases run on one thread and are a large share of coldfire's time.

**Do.**
- **Endgame and second chance:** take the next nets in the fixed order whose touch boxes are
  disjoint, rip them up, route them concurrently without sharing and clipped to their boxes, stamp
  back and run the clash check in order. A net that fails inside its box is redone alone.
- **Repair:** evaluate chains for nets in disjoint regions concurrently, each with its own undo log,
  committed in net order. A chain that leaves its region aborts and reruns sequentially.
- **Budget:** charge expansions in commit order, so the outcome matches a sequential run with the
  same batching.
- **Clean-up:** the same batching over nets with vias.

**Output.** May change. Deterministic for any thread count.

**Tests.** Identical sessions for 1 and N threads; the budget cut-off lands on the same net either
way; the thread sanitizer job.

**Done when.** Endgame plus repair plus clean-up at least 3x faster at 8 threads on coldfire and
video, routed counts not lower, determinism green. Then check the phase C target (video 300 s,
coldfire 100 s on the 2-core VM) and record the result either way.

### Phase D: completion and quality

### 14. Region rip-up and re-negotiation

**Status:** open

**Why.** The six connections left on interf_u each need several nets around the PGA moved at once
(26 to 55 conflicting vertices on their best paths). Freerouting and fastroute both route 200/200
cleanly, so a legal solution exists.

**Do.**
- For each incomplete net after repair: take the region its least-conflicting path crosses, rip up
  every unlocked net with copper inside it, and re-negotiate only that region with the failing net
  first, sharing allowed, fresh local history, everything outside fixed. Nets crossing the boundary
  keep their outside copper as fixed tree (item 6's machinery).
- Finish the region with the normal endgame. Keep the result only if the board routes more in total
  and is conflict-free; otherwise restore through the undo log.
- Grow the region and retry a bounded number of times, budgeted in expansions.
- Record what `--explain-unrouted` says about each remaining miss.

**Tests.** A synthetic board that needs two nets moved at once; restore leaves the board
byte-identical when the attempt fails.

**Done when.** interf_u 200/200 and StickHub 226/226 with default settings, 0 new DRC, no more than
20% extra expansions on those boards. If a board stops short, record which connections and why.

### 15. Escape planner by default; video to full completion

**Status:** open

**Why.** The planner routes 15 more on coldfire and 19 more on video, but adds vias (coldfire 273 to
406) and doubles video's time. Video is the largest gap left: 96 to 115 connections.

**Do, in two pull requests.**
- **Planner:** tell the global router about escapes (reserve coarse capacity outward from each
  escape via); find why video doubles (**hypothesis:** the extra fixed copper lengthens searches
  near the parts); remove unneeded escape vias in clean-up; use a smaller via class for escapes
  where the board's rules allow one; plan parts with fewer pins if that gets StickHub's QFN its
  last two connections.
- **Video:** no new mechanism is planned on purpose. Run `--explain-unrouted` on what is left,
  group the misses by cause, fix the largest group, repeat. Candidates: neck-down that tapers,
  via-in-pad where footprint and rules allow, plane fan-out for pads cut off from their pour.

**Tests.** Per fix, a synthetic board that reproduces the group's cause.

**Done when.** Planner on by default with coldfire 534/534, video not slower than with it off, vias
within the limit of decision 4, 0 new DRC on all 8; otherwise it stays opt-in with the reasons
recorded. Then video 1458/1458 inside the phase C time target. The total is then 2835/2875; the 40
left are multichannel's parts outside the outline.

### 16. Post-route optimisation

**Status:** open

**Why.** Freerouting uses 48 vias on interf_u against our 59. Vias and track length are what a
designer sees first.

**Do.**
- Via minimisation beyond the per-net reroute: try removing each via pair by rerouting between its
  neighbours on one layer, in a fixed order, keeping only strict improvements.
- Pull-tight across junctions, and a pass that slides parallel segments apart where there is room.
- A quality table in the history records: vias, track length, segments, acute angles.
- Never lose a connection, never add a violation. Budget in expansions.

**Tests.** Each pass on a synthetic board with a known best result; `copper_connected()` after each.

**Done when.** interf_u at or under 48 vias; total vias on the 8 demos down at least 10%; nothing
lost; 0 new DRC; time up by no more than 5%.

### 17. Pours and power nets

**Status:** open

**Why.** Lee's boards carry high current. Scope is set by item 5's findings; this is the expected
minimum.

**Do.**
- Leave room for thermal spokes around pour-net pads on the pour layer.
- After routing, flood each pour's free area on the grid and connect any pad the flood does not
  reach.
- Check the pour's clearance to routed tracks of high-clearance classes, so KiCad's refill does not
  eat the margin.
- Neck-down that tapers in steps, with a per-class maximum neck length.
- Report, per power net, the narrowest copper on its route.

**Tests.** A pad cut off from its pour gets connected; a spoke is kept clear; the narrowest-width
report on a known board.

**Done when.** On Lee's boards: 0 new DRC after refill, 0 pads isolated from their pour, every power
net's narrowest width reported.

### Phase E: platform, GPU, release

### 18. KiCad 11 readiness: the harness without SWIG

**Status:** open

**Why.** Finding 5 and F2. When KiCad 11 ships, the harness, the gate and the SWIG plugin stop
working.

**Do.** Check the state of KiCad 11 at the time (F1 says its `kicad-cli` and IPC API gain headless
use and export; confirm that DSN export and SES import are among them). Then:
- if they are, switch `tools/kicad_roundtrip.py` and `tools/rule_corpus.py` to them;
- otherwise reuse item 7's exporter, and write a `.kicad_pcb` writer for tracks and vias to replace
  the SES import. Validate pad for pad against the SWIG path on every corpus board.
- If item 3 shows export and import are a large share of a small incremental run, the native writer
  is worth doing for speed alone.

**Tests.** Both paths produce the same DSN and the same routed board on the gate boards.

**Done when.** The gate and the full benchmark run with no `import pcbnew`, on KiCad 10 and on the
current KiCad nightly, with results on KiCad 10 identical to the SWIG path.

### 19. GPU backend spike, with a go/no-go

**Status:** open

**Why.** It is in the project's name, and it is worth building only if it beats a CPU that items 8
to 13 have made several times faster. The decision rule is fixed in advance.

**Do.**
- From the profile after phase C, pick what would move: wavefront expansion within a window, many
  independent connections at once, or the distance fields of items 9 and 10.
- One kernel, on Vulkan compute or wgpu, so it covers the AMD card on Windows and Apple Silicon.
- The GPU result must be bit-identical to the CPU's (integer or fixed-point costs).
- Count transfer and setup time.

**Tests.** The kernel against the CPU reference on random windows.

**Done when.** Go only if end-to-end time on video drops at least 3x on Lee's PC with identical
output. Otherwise write up the no-go with the measurements in `docs/` and stop. Either outcome
completes the item.

### 20. v0.2 release

**Status:** open

**Do.** Release zips for Windows, Linux and macOS; the IPC plugin packaged for KiCad's Plugin and
Content Manager with the router inside; `docs/USER_GUIDE.md` rewritten around the incremental
workflow; F11 (links in the zipped README that point outside the zip); the benchmark table re-run
alone on the VM against the latest of every other router (record 0013 did this on 2026-11-19, with
pcb-routing added, and replaced the provisional KiCad Routing Tools result); a changelog from the
history records.

Housekeeping before the tag: decision 8 (the two remote branches), remove the "Claude VM" deploy key
when it is no longer needed, bring the clone on Lee's PC up to date.

**Tests.** The packaged plugin imports from the zip on a clean interpreter; the tag check of item 2.

**Done when.** The release candidate is built and checked, and Lee has tagged `v0.2.0`. The plugin
installs from the zip on a clean KiCad 10 on Windows.

## 5. Findings for later stages, and left out on purpose

- Differential pairs, length matching, curved traces, blind, buried and micro vias. None is needed
  for the boards described so far; revisit after item 5.
- More parameter tuning. The sweep is done and negative.
- route-rnd, OrthoRoute and the commercial routers in the comparison: they cannot run in this
  environment (see [OTHER_ROUTERS.md](OTHER_ROUTERS.md)).
- pcb-routing (a grid router with negotiated congestion; 200/200 on interf_u with no new DRC
  violation) has been tracked in the comparison since record 0013 (2026-11-19). Its per-size
  clearance fields bear on item 10 and its two-pass search on item 9. Both were read in its
  source on 2026-11-19 and neither is measured here: item 10's "one count map per class" is
  what it does for routed copper, with one clearance for all new nets, which our high-voltage
  classes cannot accept; and it tried and dropped whole-round snapshots on a bus board, a
  warning for item 12. With its `--coarse-first` option it routes coldfire 527/534 with
  no new violation (we route 516), which bears on item 15; see
  [BENCHMARKS.md](BENCHMARKS.md) and [LITERATURE.md](LITERATURE.md), "Second round".
- No work in this plan belongs to another repository.
- Published techniques that might serve items 9 to 15 and 19 are collected in
  [LITERATURE.md](LITERATURE.md) (surveyed 2026-11-19). It changes no item's scope, order or
  acceptance test: an item that takes an idea from it measures it like any other candidate.
  Its "Physical analogies" section (2026-11-19) answers whether a simulated electrical discharge
  could find routes: not as a simulation; a field that proposes corridors is the one untried
  idea, and it belongs to items 9 and 11 if it is taken up.

## 6. What the plan rests on, and what was not checked

**Checked on 2026-11-18, in a fresh cloud workspace (2 cores):**
- `main` at `ad2ffbd` builds; 108 of 108 `ctest` cases pass (106 C++, 2 Python suites).
- `feature/dense-negotiation` at `49930b0` builds; its 107 C++ cases pass.
- No pull request is open. The last CI run on `main` passed.
- Remote branches: `main`, `feature/dense-negotiation`, `feature/quality`, `wip/items-1-2`.
- F4, F5 and F9 were run; the other findings were read, as the table says. F3 was wrong and is
  withdrawn: a review of this plan's pull request found the test that already covers it.

**Not checked:**
- No benchmark and no gate run: KiCad was not installed in the planning session. Every routed count,
  time and expansion figure comes from the repository's recorded history and the project's status
  document.
- The clone on Lee's PC was not looked at: no folder was connected. The status document says it is
  at #7.
- F1 and F2 rest on KiCad's documentation and a developer-list post, not on a KiCad 11 build.
- The thread count of Lee's PC is unknown.
- Whether KiCad 10 can be installed in a new cloud session was not tried.
