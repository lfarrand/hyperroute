# HyperRoute: status

**Describes `main` at `c3f0c0a` with pull request #58 on top of it (the pull request this page
came in with), read on 2026-11-21 at 22:13 UTC.** Everything on this page is
dated and goes stale. Where it disagrees with the repository (the code, the pull-request list,
the CI runs, [docs/PLAN.md](docs/PLAN.md)), the repository is right and this page is fixed in
the same pull request. The standing rules are in [AGENTS.md](AGENTS.md) and are not repeated
here.

The pull request that completes a plan item, or that changes what is open, brings this page up to
date: the header, "Order of work" and whichever list the change touches.
`tests/python/test_briefs.py` fails unless the order below names exactly the plan's items that
are not done.

## What is merged

- Pull requests #1 to #58 are merged, except #41, which was closed. Since this page was first
  written: #54 (this page and its test), #55 (the plan revision: speed on the PC, item 35), #56
  (the A* hot path), #57 (a flaky test on macOS) and #58 (the grid and serial hot path).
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
- Done plan items: 1, 2, 3, 4, 6, 8, 21, 22, 23, 25, 26. Item 7 is `in progress` (below).
- The newest benchmark record is 0015, the last made on a cloud machine. No record has been
  made on Lee's PC yet, and none is to be made in the cloud (plan decision 24).

## Order of work

The plan's section 4 has the list with its reasons, the dependency graph and the lanes. Since
the revision of 2026-11-21, evening, the priority is **speed on the PC** (Lee; plan decision 27).
In short:

1. Wave 1, start at once: **35** first (the first benchmark record on the PC and the tools to
   measure there; the others of this wave can be built beside it and cannot be finished before
   it), then **33**, **27**, **32**, **34**, **9**; after them **24** and **29**.
2. Wave 2: **12** and **13**, then **10** and **14**.
3. Wave 3: **11**, **28**, **16**, **30**.
4. Wave 4: **15**.
5. After the gap is closed: **17**, **31**, and **5** when Lee's boards arrive.
6. Last: **18**, **19**, **20**.

Beside any of it: **7**, in progress until its check in KiCad's window on the PC.

## What is open, and what each waits for

- **Item 7** (IPC plugin): merged as #31 and #34. Outstanding is the check in KiCad's window on
  the PC; the steps are in the item's section of the plan.
- **Item 24** (differential study): started on 2026-11-19 and stopped at a usage limit. Branch
  `item-24-differential-study` holds a route-comparison tool (compare_routes.py, under tools) at
  commit `8904128`; branch
  `wip/item-24-study-data` holds unreviewed text results. No pull request. The raw data is gone.
- **Item 33**: count 1 is counted (#50), approved (#53), and built together with byte-identical A*
  hot-path speedups in PR #56 (1.26x to 3.34x across all 8 demos on Lee's PC, byte-identical `.ses`
  and equal expansions; `bench/sweeps/2026-11-21_astar-hot-path-ab/`). Counts 2 and 3 remain open.
- **Item 10**: not taken. #40 and #52 added notes to it; #42 (merged) is a small part of it
  (`norm()` by `sqrt`).
- **Item 17**: not taken. Lee's requirement of 2026-11-21 (the current each connection needs
  decides width or pour before routing) is in its section (#49).
- **Item 5**: blocked on Lee's boards. The tooling is ready (item 25).
- **Item 35** (new on 2026-11-21, evening; not taken): the first benchmark record of the PC
  series and how `tools/bench_history.py` files it; an interleaved A/B harness that runs on
  Windows (`bench/sweeps/2026-11-20_micro-ab/ab.py` reads `/proc` and uses `resource`, so it is
  Linux-only); video's determinism check (1 thread against all cores), which the first sweep
  did not run; and a proposal to Lee for the bars on the PC.
- **Item 32** now also holds four re-measurements on the PC, each on all 8 demos: the
  instruction-set test (`/arch:AVX2`, `/arch:AVX512`), clang-cl against MSVC, the hoisting patch
  of #44, and the gain of #42's `norm()` change.
- **Blocked until item 35's first PC record is filed:** every pull request that moves the gate's
  baselines (AGENTS.md, "How Lee wants work done").

## Still needs Lee

Each has a working assumption in the plan's section 3 unless it says otherwise here.

- Access to the PC from the implementing session, and for item 34 the "Lock pages in memory"
  right on his account.
- How the other routers are run on the PC: as they are, as reviewed and pinned commits, or in a
  sandbox (plan decision 28). `AGENTS.md` says to ask him before the first build or run of one
  there. Until he answers, the first PC record holds HyperRoute's rows only.
- Whether the order of work should lean towards speed as the revision of 2026-11-21, evening,
  has it (decision 27): it moves the completion items (24, 29, 14, 15, 16) behind the speed
  items, where he had asked for speed and completeness together. His to confirm by merging.
- How a PC benchmark record is filed (decision 29: a series of its own; the gate's baselines
  follow it).
- The plan's bars on the PC: decisions 3 and 18 and the phase C targets are stated for the
  2-core cloud machine, where speed is no longer measured. They need the first PC record, then
  his figures.
- Item 17: where a connection's current comes from (a file beside the board, a net-class
  convention, a user field), and whether the Tests and Done-when lines #49 added stay.
- Decision 23: the content-keyed memo is not built, and stands unless he accepts a hash.
- Item 31: where boards well above 1,458 connections come from.
- Item 5: which of his boards form the second corpus, and whether they may be committed.
- Decision 15: real widths and clearances for the stand-in. Whether the ordinary rule corpus's
  high-voltage nets move to nets with the copper gap (it moves the gate's baselines).
- Decision 4: how many more vias the escape planner may cost to be on by default.
- The stray remote branches (decision 8): `item-7-ipc-plugin`, docs/physical-analogies-sources
  (a branch, not a folder) and `feature/quality` are deletable once compared with their squash commits;
  `item-24-differential-study` and `wip/item-24-study-data` are kept for item 24;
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

## Findings to keep

Each is on a page of its own; this list says where to look. A figure timed on a cloud machine is
a screen, not a verdict (AGENTS.md, "Speed is measured on Lee's PC").

- About three quarters of the A* loop's legality tests are on neighbours the search then
  discards, on all 8 demos and two synthetic rule boards (#50; [docs/PERFORMANCE.md](docs/PERFORMANCE.md),
  "Legality tests a cost test placed first would skip"). A count, not a timing.
- Huge pages gave 1.14x on coldfire on the Linux cloud machine with identical output (#44,
  `bench/sweeps/2026-11-20_micro-ab/`). Windows gets none of it without code (item 34).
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

## Latest measurements, and where each came from

- **Record 0013** (2026-11-19, 2-core cloud machine, every router re-run): HyperRoute 2698 of
  2875 routed, no new DRC violation on all 8 demos, 991 s; fastroute 2818 with 4 boards clean,
  2630 s; AutoRoute 2459 with 1 board clean, 622 s. [docs/BENCHMARKS.md](docs/BENCHMARKS.md) has the table.
- **Unrouted, 177:** video 111, multichannel 40, coldfire 18, interf_u 6, StickHub 2.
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
  fixes. A second A/B on the PC, of the final commit against the build before the review fixes,
  was still running when #58 merged: its first round and the start of its second showed every
  session and expansion count identical and times within run-to-run spread. Its results are not
  in the repository yet; they are to follow in a pull request of their own.
- **#58 checked on a cloud machine** (2026-11-21, GCC, against `4710c3d`): the sessions and the
  expansion counts are the same on all 8 demos and the two synthetic rule boards, with
  `--escape-planner` on coldfire and at one thread; and `RouterOptions::self_check` finds no
  difference on any of them (917 comparisons on video).
- **Tests with #58** (cloud machine with KiCad 10.0.8, 2026-11-21, GCC, warnings as errors):
  `ctest` 198 of 198; the Python tests, 335 passed and 20 skipped.
