# HyperRoute: brief for agents

**Status:** v0.1, the CPU backend. Work follows the numbered plan in [docs/PLAN.md](docs/PLAN.md):
take an item of the current wave in its "Order of work" list (section 4) that no other session
has taken ("Working side by side", below). Item numbers are names, not the order.

This file holds the standing rules. They do not change with the plan. The plan holds the order of
work, the open decisions and what is done. If the two disagree, this file wins and the plan is fixed
in the same pull request. Anything dated (what merged, what is open today, the latest figures)
is in [STATUS.md](STATUS.md), not here.

## Read in this order

1. This file.
2. [STATUS.md](STATUS.md): what is merged, what is open and who it waits for, and the latest
   measurements, each with its date. It goes stale: where it disagrees with the repository, the
   repository is right.
3. [docs/PLAN.md](docs/PLAN.md): the items, their status, and the decisions waiting for Lee.
4. [README.md](README.md): build, command-line options, repository layout.
5. [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): how the router works. Read it before touching the router (`src/router*.cpp`).
6. [docs/BENCHMARKS.md](docs/BENCHMARKS.md): the latest results and the regression gate.
7. [docs/BENCHMARK_HISTORY.md](docs/BENCHMARK_HISTORY.md): every benchmarked version (generated; do not edit by hand).
   [docs/PERFORMANCE.md](docs/PERFORMANCE.md): where the router's time goes, per phase. Read it before a speed item.
8. [docs/OTHER_ROUTERS.md](docs/OTHER_ROUTERS.md) and [docs/USER_GUIDE.md](docs/USER_GUIDE.md) when the item touches them.
9. [docs/LITERATURE.md](docs/LITERATURE.md) before starting items 9 to 16, 19, 23 or 24: published techniques
   ranked against the plan's items. Nothing in it is measured on this router; treat each as a
   hypothesis for the item to test.

[docs/ROADMAP.md](docs/ROADMAP.md) is the history of what was built and why. The order of future work is in the plan.
`docs/research/` is third-party reference material: nothing in it is built, and it is not ours to edit.

## Gates: what must hold before a pull request is opened

- **Zero new KiCad DRC violations on every board, always.** A change that routes more connections
  with one new violation is a regression.
- **Deterministic output.** The session must not depend on the machine, the operating system, the
  thread count or the standard library. Budgets are counted in A* expansions, never in seconds. Heap
  ties are broken by node index. `-ffp-contract=off` stays.
- **The regression gate passes**: `tools/ci_regression.py` and `tools/determinism.py`, run by the
  `kicad-roundtrip` job in `.github/workflows/ci.yml` on the small demos. coldfire with
  `--escape-planner` is gated weekly by `.github/workflows/planner-gate.yml`: run it by hand before
  merging a change to the planner. Incremental routing is checked by `tools/incremental_check.py`
  (move a part, re-route, check with KiCad): on pic_programmer in the same job, and weekly on
  coldfire by `.github/workflows/incremental-gate.yml`, which to run by hand before merging a
  change to incremental routing. Each weekly gate also runs, without being required, on a pull
  request that touches its workflow or its source: `src/router_escape.cpp` for the planner;
  `src/existing.cpp`, `src/existing.hpp` and `src/router_incremental.cpp` for incremental routing.
  A change that reaches either through another file still needs the run by hand. When a change moves a board on purpose, update that board's
  `BASELINES` (or `PLANNER_BASELINES`) line in the same pull request and say why in its description.
- **The benchmark against the other routers**: `.github/workflows/benchmark.yml` runs on every
  push to `main` (Lee, 2026-11-22): the other routers at their latest, on two suites of boards
  (Lee, 2026-11-23): all 8 demos, and the 21 boards of `bench/corpus/krt` ("The benchmark's
  boards", below). One job per router and suite side by side, one table per suite on the run's
  summary page. It is not a required check and gates nothing; its times are a
  shared runner's. See [docs/OTHER_ROUTERS.md](docs/OTHER_ROUTERS.md).
- **The full gate**: `.github/workflows/full-gate.yml` routes all 8 KiCad demos at default
  settings and checks them against `FULL_BASELINES` in `tools/ci_regression.py` (no new DRC
  violation, both routed floors, expansions within 5%). It runs weekly, by hand, and, without
  being required, on a pull request that edits it or `tools/ci_regression.py`. It is not waited
  for during ordinary work. A pull request that changes output updates `FULL_BASELINES` from its
  own benchmark run, in the same pull request as the benchmark record:
  `python3 tools/ci_regression.py --baselines full` on the benchmark's JSON prints the lines.
  `tests/python/test_tools.py` fails while `FULL_BASELINES` disagrees with the newest benchmark
  record at default settings, or with `BASELINES` on the five boards both hold.
- **Coverage.** CI fails under 90% line coverage of `src` and `include`, and under 80% of `tools`
  and `kicad_plugin` in the `kicad-roundtrip` job, where the plugin's live flow runs. Tests cover at
  least 80% of the changed lines, 90% preferred, Python tools included. Every review finding that is
  fixed gets a regression test.
- **Every option is documented.** `tools/check_options.py` (run by `ctest`) fails unless the options
  `src/cli.cpp` parses are exactly those in its usage text and in `README.md`'s option table.
- **The same session on every platform.** `tests/test_golden.cpp` hashes the sessions of three
  synthetic boards on four platforms: Linux x86-64, Windows x86-64, macOS arm64 (the three
  `build-test` jobs) and Linux aarch64 (the optional `golden-aarch64` job on `ubuntu-24.04-arm`).
  A change that moves them on purpose updates the stored hashes (the failure prints the new ones)
  in the same pull request.
- **Router tests** use `copper_connected()` from `tests/route_checks.hpp` as well as the verifier:
  the verifier checks clearance only.
- **Ten checks are required on `main`**: the three `build-test` jobs, both `gcc-werror` jobs,
  `coverage`, both `sanitizers` jobs, `kicad-roundtrip` and `fuzz`. The branch must be up to date with `main`,
  history is linear (squash merge), and every review conversation must be resolved.
  `tests/python/test_briefs.py` fails if this sentence and the jobs of `ci.yml` disagree. It
  cannot see the branch's protection itself: when a check is added or dropped there, change this
  sentence in the same pull request.
- **The `gcc-werror` jobs** (required since 2026-12-23) build the library, the program, the tests and
  the fuzz harnesses with GCC 13 and GCC 14 at `-O3`, with each warning an error, and run the golden
  sessions. Correct a warning at its cause. Do not disable it for a whole file.
- **The `fuzz` job** (required since 2026-11-19) builds the
  libFuzzer harness, replays `fuzz/regressions` and `fuzz/corpus`, and runs a fixed number of
  mutations from a fixed seed. An input that breaks something goes into `fuzz/regressions` in the
  pull request that fixes it, with a unit test of the cause.
- **Every source file is named in `docs/ARCHITECTURE.md`**, and every folder under
  `docs/research/` has a row in its README: `tests/python/test_briefs.py` fails otherwise.

## Release gates

- Do not merge, tag or publish a release. Lee merges and tags.
- A release needs a green run of the full gate (`.github/workflows/full-gate.yml`: Actions,
  full-gate, Run workflow) at the commit being tagged, and a green release dry run at that
  commit. Give both runs' links where the release is proposed.
- A tag `v*` triggers `.github/workflows/release.yml`, which builds and publishes for three
  platforms. The version is written once, in `CMakeLists.txt`'s `project(VERSION)`; the code reads
  it from the generated `kr/version.hpp`. The release fails unless the tag is `v` plus that
  version, and `tools/check_version.py --sources` fails if a source file spells it out.
- A release has nine ZIP files. Each platform has a CLI archive, a manual plugin archive
  and a PCM package. `tools/check_release_zip.py` checks the first two archives and runs the router.
  `tools/build_pcm_package.py` checks the PCM package. `tools/build_release_attestation.py`
  checks all router copies, manifests, SBOMs and provenance records.
- For a dry run, select **Actions > release > Run workflow**. Pull requests that change the
  workflow or its release tools also start a dry run. Only a tag push can start the publish job.
- `README.md` ships inside the release zips. Name repository-only files there as plain text, not as
  links.

## How Lee wants work done

- One pull request per plan item, squash-merged. Commit author: `Lee Farrand <lee@leefarrand.com>`.
- The pull request that completes an item updates `docs/PLAN.md` (the status in the table and in the
  item's section, with the date) and every other Markdown file the change makes stale: `STATUS.md`
  (a dated note at the top and the lists the change touches), `README.md`,
  and in `docs/` the architecture, benchmarks, roadmap, user guide and other-routers pages.
  Then run `python3 tools/plan_graph.py`. It writes the counts, both "Order of work" lists and the
  dependency graph from the plan's item, wave and lane tables. Do not edit the text between its
  marker comments. After a merge of `main`, run it again: it also replaces a block that has a
  conflict. Put the dated note for a merge in `STATUS.md` only, not in the plan's header.
  `tests/python/test_briefs.py` fails if a generated block is not current, if the plan's table, sections and order of work disagree, if
  `STATUS.md`'s order of work is not the plan's, if
  the order puts an item before one it depends on, if the lane table and the graph's subgraphs
  disagree or a lane names a file that is not there, or if a brief links to a file that is not
  there.
- Every routing change is benchmarked on all of the benchmark's boards ("The benchmark's
  boards", below) and recorded. The 8 KiCad demos:
  `tools/bench_history.py record ... --series pc` writes a file in `bench/history/pc/` and
  regenerates `docs/BENCHMARK_HISTORY.md`. The 21 boards of `bench/corpus/krt`:
  `tools/bench.py --boards bench/corpus/krt`, then `record ... --series krt-boards`, on the PC too. **Since 2026-11-21 the benchmark is run on Lee's PC**
  ("Speed is measured on Lee's PC", below). Under the M1/M2 [PC timing protocol](docs/BENCHMARKS.md#pc-timing-protocol),
  **ordinary pages are the default** for A/B timing and calibration blocks, and `--large-pages` is
  allowed for timing or records only when every run verifies `large_pages.first_refusal == null`
  and 100% backing of eligible bytes (it changes no route, so counts, expansions and DRC compare
  across every record). Plan item 35 filed the first PC record (`pc/0001`),
  and `tests/python/test_tools.py` now ties `FULL_BASELINES` to the newest default-settings record
  in `bench/history/pc/` (`ci_regression.baseline_record`). Use `tools/ab_bench.py` for interleaved
  A/B timing runs on Windows and Linux. Run one router at a time: two benchmark rows run together
  inflate each other's times.
- Other routers are never pinned. Run `tools/other_routers.py update` first. If none has a new
  version since the last record, say so in the record and reuse that comparison.
- Before opening the pull request: build, run the tests, and re-read the item's **Done when**. Then
  review the diff once more as a fresh reviewer: every hunk line by line, and the whole of each
  touched function, unchanged lines included. For each line ask what input, state, timing or
  platform makes it wrong. Look for inverted conditions, off-by-one, null dereference, a falsy-zero
  check, a copy-pasted wrong variable, an error swallowed in a catch, an unescaped regular
  expression.
- The pull request description says what was checked, what was not run and why, and what you would
  fix before it ships.
- Make the reasonable choice and record it as an assumption. Stop and ask Lee only when one human
  action unblocks the work and guessing costs more than the round trip, or before anything that
  deletes or cannot be undone (on Lee's PC, deleting what the work needs gone is already
  allowed: that section says how). **Needing Lee's PC and not reaching it is such a case: tell him the
  moment it happens** ("Speed is measured on Lee's PC", below).
- Do not rule a technique out by the size of today's boards alone: larger boards will be routed
  (Lee, 2026-11-21). Say what size it is for, and what would have to be measured to judge it.
- If a **Done when** cannot be met after a real attempt, merge what is proven, record in the plan
  what was not reached and why, and move on.
- End each task with a report: what now exists and where, what was checked, what you would fix
  before it ships, then one line starting `result:` with a self-contained headline. Use
  `needs input:` in place of it when one action from Lee unblocks you, and `failed:` when the task
  is impossible as framed.
- Write plainly, in the style of the documents already here.

## Working side by side

Since 2026-11-20 the plan's order of work is in waves, and several sessions work at once, one item
each. The graph and the lanes are in the plan's section 4.

- **Take one item, and say so before writing code.** Read the open pull requests and the remote
  branches first. Push the branch (`item-N-short-name`) and open a draft pull request at once, so
  that no other session takes the item. If a pull request or a fresh branch for the item is
  already there, stand down and take another item of the wave.
- **Stay in your lane.** The plan's lane table names each item's source files. If the work needs
  a file of another lane, say so in the pull request and keep the change there as small as it can
  be. The report (`PhaseProfile`, its JSON in `src/cli.cpp`, its reader in
  `tools/bench_history.py`) is shared by every item that adds a counter: add fields, do not
  reorder or rename the ones there, and merge `main` before the pull request is opened.
- **Push early and often.** Sessions share one usage limit and can all stop at once: work that is
  not pushed is lost. There is no fixed number of sessions (plan decision 20); this rule is what
  makes that safe. Raw data that matters goes into the branch, not `/tmp`.
- **Pull requests that change output land one at a time.** Make the benchmark record and the
  gate baselines as the last step, after merging `main` into the branch. If another pull request
  that changes output merges first, merge `main` again, re-run the benchmark, and take the next
  record number then: two branches made the same day will both want the same number.
- **A target "against today" is against `main` as merged into the branch.** Say which commit.
  Compare in expansions wherever the claim allows it: an expansion count is the same on every
  machine. Seconds are measured on Lee's PC, between runs interleaved there ("Speed is measured
  on Lee's PC", below).
- **In the plan, change only your own item:** its row and its section. A new item also needs a place
  in the wave table and, if it has a lane, in the lane table. `tools/plan_graph.py` changes the order
  of work and the dependency graph. Section 1 and the decisions change only
  where the item's result says so.
- **A speed-up from threads is measured on Lee's PC** (plan decisions 2 and 24), with the
  thread count, the processor and the commit recorded. The 2-core cloud machine cannot show it.
- Lee merges, unless he asks a session to.

## Speed is measured on Lee's PC

Lee, 2026-11-21: a comparison on a 2-core cloud machine can miss improvements that are real on
the machine the router is used on. His PC is an AMD Ryzen 9 9950X3D2 (16 cores, 32 threads; the name the machine reports, read
2026-11-21: pages written before then say 9950X3D) with
128 GB installed (Windows reports 126 GB, the figure plan decision 2 and `docs/PERFORMANCE.md`
carry), Windows 11 Pro and KiCad 10.0.9.

- **Every check of speed is run on the PC.** That is every timing and every comparison of
  speed: an A/B test of a change, a thread sweep, a speed-up claimed for a pull request or a plan
  item, the seconds of a benchmark record, and a finding that something "showed no gain".
- **One exception: the speed of a Metal variant** (Lee, 2026-12-22, plan decision 48). The PC
  cannot run Metal. Measure a Metal variant on Lee's MacBook Pro M5 Max. Compare it with the CPU
  router on that Mac, in the same interleaved run of `tools/ab_bench.py`. Use the PC timing
  protocol with the macOS equivalents: AC power, `pmset` for the power mode and `caffeinate`
  against sleep. Never compare seconds from the Mac with seconds from the PC.
  On the Mac, export the boards with the Python of KiCad, which has `pcbnew`. The system Python
  has no `pcbnew`, and `tools/kicad_roundtrip.py` then uses its SWIG-free exporter without a
  message. Those DSN files are not the benchmark inputs, and their counts are different.
- **What does not depend on the machine may still run in the cloud or in CI:** whether the
  output is the same (sessions, routed counts, DRC), expansion counts, determinism, the tests
  and coverage. The gates' expansion and determinism checks are of this kind. Their wall-time
  guard (`tools/ci_regression.py`: a multiple of a baseline in seconds taken on a cloud machine,
  plus slack) is not: it stays enforced as CI's loose guard against a gross slowdown, and it is
  neither a measurement of speed nor a substitute for one on the PC.
- **A session that needs the PC and cannot reach it tells Lee at that moment, so that he can
  grant access.** Not in its final report, and not after carrying on without the PC. It says in
  the chat exactly what is missing and what he should do: open the Claude desktop app on the PC,
  link the chat to it, connect a folder, or approve a request that was refused. This holds for
  any need of the PC, not only for timing. While it waits, the session does the work that does
  not need the PC.
- **A possible speed improvement is tested on all of the benchmark's boards** (Lee, 2026-11-21,
  of the 8 KiCad demos; 2026-11-23, of the 21 boards added to them). A change
  that does nothing on three boards may pay on the others, so a subset can rule nothing out.
  A verdict of any kind (a gain, "no gain", "not resolved") names every board, each with its
  own figures. A run on fewer boards, or on a cut-down slice of one, is a screen: label it so,
  and let it decide only what to run in full next. This holds for build flags, allocators and
  compilers as much as for changes to the source.
- **A time from a cloud machine never stands in for a time from the PC.** Until the PC is
  reached, report expansions and identical output, and mark the timing "to be measured on the
  PC".
- **One PC timing protocol (Steps M1 and M2; [PC timing protocol](docs/BENCHMARKS.md#pc-timing-protocol)).**
  Every speed measurement on Lee's PC follows these rules:
  - **Page mode:** ordinary pages (no `--large-pages`) are the default for A/B timing and
    calibration blocks, avoiding Windows `ERROR_NO_SYSTEM_RESOURCES` (1450) partial-backing
    variance (`bench/sweeps/2026-12-13_m1-large-page-refusal/README.md`). `--large-pages` is
    allowed for timing or records only when every run in the block verifies
    `large_pages.first_refusal == null` and 100% backing of eligible `>= page_bytes` bytes in
    `.route.json`, with host uptime and `CommitTotal / TotalPhys` recorded. Never compare a
    partially-backed `--large-pages` run against a fully-backed one, or mix page modes across arms.
  - **Exclusive slot vs. in-use PC:** A/B speed claims, calibration blocks, thread sweeps, and
    profiling runs require an **exclusive PC slot** (zero other builds, routers, benchmarks, or
    heavy background workloads running; check before and after each run). Running while the PC is
    `in use` is allowed only for deterministic functional/count records (routed counts, expansions,
    vias, `.ses` SHA-256, KiCad DRC) and must be explicitly labelled `in use`, with its seconds
    carrying no speed claim.
  - **Warm-up:** run at least one untimed warm-up pass and discard it before timed runs to settle
    filesystem caches, boost clocks, and thermal state.
  - **Pairs, ordering, and reporting:** run at least three interleaved rounds with rotating/alternating
    arm order (AB / BA) via `tools/ab_bench.py` (with `--require-identical` when arms must route
    identically), on the same DSN and project rule flags. Report `min`, `median`, `max`, range
    `[min..max]`, spread `(max - min) / median`, and exact session SHA-256 and expansion equality.
    A calibration block on `video` should sit within 5% spread (`bench/sweeps/2026-12-14_m2-pc-timing-protocol/README.md`
    measured 0.366% across 5 consecutive ordinary-page runs). A difference whose arm ranges overlap
    is **"not resolved"**, not "no gain".
  - **Power plan and sleep guard:** check and record `powercfg /getactivescheme` and sleep/hibernate
    timeouts (`powercfg /query SCHEME_CURRENT SUB_SLEEP`) before and after the block; require AC
    power and a non-sleeping high-performance or balanced-without-sleep plan (`STANDBYIDLE == 0`,
    `HIBERNATEIDLE == 0`); prevent idle sleep during multi-run blocks (e.g.
    `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)`). If the PC sleeps, changes power
    plan mid-block, or shows an unexplained wall-clock jump or speed-level shift, mark the whole
    block invalid and discard its timing claims.
- **One Apple hardware timing protocol (plan item 296; [Apple hardware timing protocol](docs/BENCHMARKS.md#apple-hardware-timing-protocol)).**
  Follow these rules for every CPU or Metal speed measurement on Apple Silicon (such as Lee's
  MacBook Pro M5 Max or Mac mini M4 Pro):
  - **Environment check:** run `tools/bench.py --check-env` with KiCad's bundled Python before and
    after each timed block. Record the hardware model (`hw.model`), CPU brand, active/physical core
    counts, performance levels (`hw.nperflevels`, `hw.perflevel*.name`, `hw.perflevel*.physicalcpu`),
    power source, power mode, thermal state, and active competing processes.
  - **KiCad bundled Python:** export and score every board on macOS with KiCad's bundled Python
    (`/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3`),
    which provides `pcbnew`. System Python has no `pcbnew` and silently uses the SWIG-free exporter,
    which produces different DSN inputs and connection counts. Verify `kicad-cli version` and
    `pcbnew.GetBuildVersion()` report `10.0.9`, and verify `(host_version "10.0.9")` in exported
    DSN files.
  - **Exclusive slot:** stop all competing builds, routers, benchmarks, and heavy workloads before
    timed runs. `tools/ab_bench.py --idle` checks `ps -eo comm=` before and after each run on macOS.
    Runs taken while the Mac is shared (`in use`) are valid only for deterministic outputs (routed
    counts, expansions, `.ses` SHA-256 hashes, KiCad DRC) and make no speed claim.
  - **AC power, power mode, and sleep guard:** connect AC power (`pmset -g batt` shows `'AC Power'`).
    Keep Low Power Mode off (`pmset -g` `powermode` must not be `1`). Wrap timed runs in
    `caffeinate -dims` (`tools/ab_bench.py --idle` runs `caffeinate -dims -w <pid>` automatically
    on macOS). If AC power drops, power mode changes, or clock drift exceeds `1 s`, mark the block
    invalid and discard its timing claims.
  - **Performance-core affinity:** macOS on Apple Silicon does not provide hard per-core affinity
    masks. Keep workers off Efficiency cores by running at `QOS_CLASS_USER_INTERACTIVE` (via
    `pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0)` or interactive terminal QoS;
    never run under `PRIO_DARWIN_BG` or a `utility`/`background` `taskpolicy` clamp) and matching
    `--threads` to non-Efficiency cores (`performance_cpus` from `--check-env`: `hw.perflevel0.physicalcpu`
    on chips with Efficiency cores such as M4 Pro; all 18 Super + Performance cores on M5 Max, or
    `--threads 6` for Super cores only).
  - **Thermal-limit check:** check `pmset -g therm` (`CPU_Speed_Limit`, `CPU_Available_CPUs`,
    `CPU_Scheduler_Limit`, and warning notes) and `NSProcessInfo.processInfo.thermalState`
    (`0` nominal, `1` fair, `2` serious, `3` critical) before and after every block. A thermal
    state of `serious` or `critical`, `CPU_Speed_Limit < 100`, `CPU_Scheduler_Limit < 100`, or
    reduced `CPU_Available_CPUs` invalidates the timing block.
  - **Warm-up, repeats, and reporting:** run and discard at least one untimed warm-up pass before
    timed runs. Record at least three repeats per board set, or at least three interleaved rounds
    with rotating arm order via `tools/ab_bench.py --idle --warmup 1 --rounds 3 --require-identical`.
    Report `min`, `median`, `max`, range `[min..max]`, spread `(max - min) / median`, and exact
    `.ses` SHA-256 and expansion equality. Require spread `< 3%` on every board longer than `5 s`
    for baseline calibration. Overlapping arm ranges are **"not resolved"**, never "no gain".
  - **Record series and comparisons:** file Apple benchmark records under `bench/history/mac/`
    (`--series mac`) with full provenance. Never compare seconds from a Mac with seconds from Lee's
    PC or cloud runners. Verify byte-identical `.ses` SHA-256 hashes against the PC baseline.
  - **What macOS cannot control:** this protocol cannot pin threads to specific physical cores,
    lock CPU or GPU clock frequencies, override automatic fan control or ambient temperature, stop
    system background daemons (`WindowServer`, Spotlight, iCloud, `coreaudiod`), or allocate
    privileged large pages (ordinary pages only).
- **Benchmark records are made on the PC, and what their seconds may claim.** The machine changes
  every time in a record, so the PC's records live in their own series (`bench/history/pc/` and
  `bench/history/krt-boards/`, recorded with
  `tools/bench_history.py record ... --series pc --compiler "..."`), and their seconds are never
  compared with those of the cloud records (`0001`–`0015`). `tests/python/test_tools.py` ties
  `FULL_BASELINES` to the newest default-settings record in `bench/history/pc/` (plan item 35,
  decision 29). Each record carries full provenance (commit, compiler, flags, KiCad version, thread
  and worker count, page mode plus `large_pages.first_refusal` when `--large-pages` is passed,
  power plan, and `exclusive` vs. `in use`), but **a record's seconds never stand in for an
  interleaved A/B speed claim**: speed claims require interleaved pairs under the protocol above,
  and a single-board or subset comparison is only a screen.
- **Sessions may install, upgrade and delete on the PC whatever the work needs** (Lee,
  2026-11-21): a compiler, the other routers and what they need, a profiler; a newer version of
  a tool already there; build folders, old sweep output and installs the work no longer needs.
  No further word is needed. Say in the report what was installed, upgraded or deleted, where,
  and for an upgrade the version before and after: a changed compiler or KiCad changes every
  later timing and may change output, so a result names the versions it was made with. Build in
  a folder outside the clone. **Other routers on the PC (settled by Lee, 2026-11-22, plan
  decision 28):** Lee approved installing and running the other routers (and any toolchain they
  need) on the PC without asking first. Keep them outside the clone, name the commit or release
  of each router run, do not run another router during a HyperRoute timing run, and stop for
  anything that needs a paid licence or an account.
- **Results timed on a cloud machine before this rule are provisional** until measured on the
  PC. A page that quotes one says which machine it came from.

## The benchmark's boards

Lee, 2026-11-23: "add all of the new boards to the benchmark". The benchmark is 29 boards in two
suites, and "all the boards" in this file means both:

- **The 8 KiCad demos** (`tools/bench.py --demos`), from KiCad's installed demos. The regression
  gate, the full gate and `FULL_BASELINES` are of these, as before.
- **The 21 boards of [bench/corpus/krt](bench/corpus/krt/README.md)** (`tools/bench.py --boards
  bench/corpus/krt`, series `krt-boards`), copied from KiCad Routing Tools. They are other
  people's files under other licences, some with none stated: the folder's README says which,
  and `tests/python/test_corpus_krt.py` fails if one is changed, added or removed without its
  record. Do not edit them.

When reading the second suite:

- **The PC baseline is in [bench/history/krt-boards](bench/history/krt-boards/).**
  The demo regression and full-gate baselines still cover the eight demos.
- **Zero new KiCad DRC violations on all 29 boards (8 demos + 21 KRT).** The earlier temporary
  exception for `esp_prog`, `watchy` and `ulx3s` was dropped on 2026-12-15 (Lee) after all 21 KRT
  boards held `0` new DRC across `krt-boards/0008` through `krt-boards/0014`.
- Four of the 21 (`fb_t2q_*`) are one bench with different copper on it, and two of those are
  the same file. The harness strips tracks, so only their projects' rules tell them apart: they
  count as four boards because Lee asked for all of them, not because they are four tests.

## Design decisions already made

- The default build needs no GPU, and the exact CPU verifier decides legality. Lee withdrew the
  item 19 GPU no-go on 2026-12-22, because the router changed much after that spike. Measure a GPU
  method on the current router before you accept or reject it. Use the best features of each GPU
  vendor, not only the features that all vendors share
  ([docs/GPU_VENDOR_FEATURES_RESEARCH.md](docs/GPU_VENDOR_FEATURES_RESEARCH.md)).
  Decisions 44 to 48 of the plan give the rules. The bytes of a route are the same on all backends.
  A GPU placement can be different on different devices; the CPU placer stays the default and
  stays byte-identical.
- Specctra DSN in, SES out, with a clean-room reader and writer. Licence AGPL-3.0-or-later;
  `docs/research/` and `bench/corpus/` are excluded from it.
- A reader and writer for `.kicad_pcb` is to be built beside the DSN path, for what a DSN cannot
  carry and a session cannot return (Lee, 2026-11-23: it "sounds more flexible" than going
  through the IPC plugin; [docs/KRT_PARITY.md](docs/KRT_PARITY.md), decision K1). Plan item 56 covers the native data needed for pairs; the wider file-format work remains open.
- KiCad custom rules reach the router as floors that only tighten, never loosen.
- The internal C++ prefix stays `kr` (namespace, `include/kr`, `kr_core`, `KR_*` options).
- The safety margin is 10 µm against pads, keepouts, pours, existing copper, the edge and holes, and
  1 µm between our own routed tracks and vias.
- The escape planner is opt-in until the plan says otherwise.
- New plugin work targets KiCad's IPC API. The SWIG `pcbnew` module is being removed from KiCad.
- Ruled out; do not retry without new evidence: single tuning knobs (`pres_growth`,
  `hist_increment`, `astar_weight`, `layer_direction_cost`, more iterations), finer grids, the
  corridor threshold at 40k cells, preferring larger g on heap ties, partial negotiation as the
  default, repair depth 2 to 3 or 6 blockers, re-running the full second chance after clean-up,
  and integer (fixed-point) search costs with bucket queues (item 30, 2026-11-22: on all 8 demos on
  Lee's PC, `open_list + via_walk` was 11.16%–19.79% (`coldfire` 14.49%, `interf_u` 19.79%, `video`
  18.14%, `pic_programmer` 15.99%, `complex_hierarchy` 15.70%, `multichannel_mixer` 15.33%,
  `StickHub` 11.16%, `ecc83-pp` 11.36% in-exe), `128/181` fixed-point lost 14 router-reported
  connections across 4 demos (`interf_u` -5, `StickHub` -3, `coldfire` -2, `video` -4) and failed
  the 15% ns/exp bar (`interf_u` -6.5% / `coldfire` -12.4% unresolved / `video` +2.3% median), and
  byte-identical `FRadixHeap` and `DialRadixHeap<4096>` were unresolved or slower than `RadixHeap`;
  see `bench/profiles/2026-11-22_item30-search-costs/` and
  `bench/sweeps/2026-11-22_item30-integer-costs/`),
  and item 28's convergence schedules as defaults (2026-11-23, a screen of counts on all 8 demos on
  Lee's PC: `two-phase`, `decay`, `spread`, `order`, `soft-margin`, `handoff=N`, `tail-partial=N`,
  `big-partial=N` and pairs of them; every one that halves pic_programmer's expansions loses
  StickHub connections, and every one that loses none stays above half, the best `tail-partial=8`
  at 0.611x; see `bench/sweeps/2026-11-23_item28-screen/`),
  and a versioned retry queue for the endgame and repair (item 149, 2026-12-24: 0% of the endgame
  expansions on the 29 boards are repeats without a change near them, and the limit is 20%; see
  `bench/sweeps/2026-12-23_item148-memory-retries/`).

## Environment

- **Build and unit tests** need CMake 3.20+, a C++20 compiler and Python 3. Catch2 is fetched from
  GitHub at configure time. `ctest` runs the C++ cases and the Python tool tests; none of them needs
  KiCad.
- **Use KiCad 10.0.9 for all remaining plan items.** Use this version for the editor, demos,
  `kicad-cli` and the Python module (`pcbnew`). Before a gate or benchmark run, make sure that
  `kicad-cli version` gives `10.0.9`. If the run uses `pcbnew`, also verify `pcbnew.GetBuildVersion()`
  in the same Python environment. Keep the original version in past results.
- CI installs `kicad` and `kicad-demos` with the `lfarrand/kicad-packages` action.
  The GitHub releases keep the Ubuntu packages for each version. The KiCad PPA supplies only
  the latest release. Do not use `add-apt-repository`.
- On Ubuntu 24.04, use `kicad_cache.py` from the tools folder of that repository.
  Run `python3 kicad_cache.py get --version 10.0.9 --packages "kicad kicad-demos" --dest debs`.
  Then run `sudo apt-get install ./debs/*.deb`.
- **A cloud session starts empty.** Clone the repository. Install KiCad 10.0.9.
  Run `/usr/bin/python3 tools/other_routers.py update` again.
  Freerouting needs a JDK. The Python interpreter for pcb-routing needs KiCad's `pcbnew` module.
  A new cloud session does not keep the previous workspace.
- **Lee's PC** is Windows, and is where speed is measured ("Speed is measured on Lee's PC",
  above). The clone there is `D:\github\hyperroute`, with an SSH remote. Do not
  describe it from memory: look at it, and check how far behind `main` it is. A session linked to
  the PC may have two ways in: the device shell, which is a 2-core Linux machine beside the clone
  and measures nothing about the PC, and a command tool that runs on Windows itself (seen
  2026-11-20). Ask the machine for its core count before measuring anything. A session may
  install, upgrade and delete there what the work needs, and reports each. From a Linux shell a
  Windows checkout can show every file as modified: compare with
  `-c core.autocrlf=true -c core.fileMode=false`. Never ask for a key, token or password.
- **Do Linux clones, builds and tests in native WSL storage**, for example `~/hr-work/<task>`. Never
  access `/mnt/c`, `/mnt/d` or other Windows drive paths from inside WSL (no `rsync`, `cp`, `git`,
  `grep`, `find`, Python reads or `< /mnt/c/...` redirections; `/usr/local/bin/{rsync,cp,git}` block
  `/mnt/[a-z]` paths). Always start WSL from PowerShell with single-quoted `wsl --cd '~'`. To sync a
  Windows worktree into WSL, clone natively on ext4 (`git clone --shared ~/hr-work/merge-train-20 ~/hr-work/<task>/src`
  or another native clone under `~/hr-work/`) and stream edits from Windows over stdin
  (`git -C <WIN_WORKTREE> add -N .` then
  `git -C <WIN_WORKTREE> diff --binary <BASE_SHA> | wsl --cd '~' -e bash -lc 'git -C ~/hr-work/<task>/src reset --hard <BASE_SHA> && git -C ~/hr-work/<task>/src clean -fd && git -C ~/hr-work/<task>/src apply --whitespace=nowarn'`).
  Use Ubuntu's native `/usr/share/kicad/demos` for KiCad demo boards inside WSL.
- **A shallow clone holds `main` only.** To look at another branch, fetch it by name:
  `git fetch --depth=30 origin "+refs/heads/NAME:refs/remotes/origin/NAME"`. Without that, a
  comparison against the branch fails or silently compares nothing.
- **CI** runs on pushes to `main` and on pull requests only. A run that ends in `startup_failure`
  cannot be re-run: push a new commit.
- **In the cloud environment** force-push and branch deletion are refused, and GitHub's GraphQL API
  is not available: `gh pr list` fails, so use `gh api repos/lfarrand/hyperroute/...`. Update a pull
  request branch with merges or new commits.

## Traps learned so far

- Pull requests are squash-merged. A branch stacked on one merges the old head, then `main`. Git
  reports a squash-merged branch as unmerged: compare its tip with the squash commit instead.
- `--explain-unrouted` checks both directions since item 1: "0 conflicting vertices" with a
  blocker that has `reverse_cells` means the path is clear of that net's copper but inside its
  padded conflict disk (a wider class, or a via). With no blocker at all, the router missed a
  legal path.
- The repair budget is `max(40M, 10% of negotiation's expansions)`: a change that makes negotiation
  cheaper also shrinks repair.
- StickHub with the corpus rules takes minutes wherever the high-voltage class sits: 248 s with it
  on two fine-pitch pins (`tools/rule_corpus.py --sealed`, StickHub-rules-sealed) and 193 s with
  it on a net with room (StickHub-rules, the default since item 25). Both are kept out of CI.
- A board made by `tools/rule_corpus.py` is synthetic. Say so wherever one is shown, and do not
  read its results as evidence about Lee's boards.
- The stand-in's boards are made from KiCad's installed demos and pinned by sha256 in
  `tools/rule_corpus.py`: `--stand-in` refuses other demos. A set made with `--unpinned`, or with
  other widths or clearances, is a different set: record it as a series of its own.
- In `tools/rule_corpus.py`, *room* is a pitch (centre to centre) and *copper gap* is copper to
  copper. Only the gap says whether a clearance fits.
- A router that writes its result only when it finishes scores nothing if the 1200 s cap stops it:
  Freerouting, pcb-routing, and KiCad Routing Tools on video (record 0013). Do not read such a zero
  as a routing failure.
- One run per thread count shows nothing under about 20% on Lee's PC while he is using it: a
  phase with no threads in it moved by 30% between two runs (2026-11-20), and on 25 November the
  same binary ran at two speed levels 1.28× apart while the PC slept. Follow the M2
  [PC timing protocol](docs/BENCHMARKS.md#pc-timing-protocol) (exclusive slot, ordinary pages by
  default, warm-up, three or more interleaved rounds, power-plan and sleep guard) for every speed
  claim, and compare phases that have no threads as a control.
- `sudo apt-get install` of the KiCad packages fails on a fresh cloud machine until
  `sudo apt-get update` has run.
- The weekly gates (planner, incremental and full) run on a schedule and by hand, not on `main`'s pushes. "Run it by hand before
  merging" is easy to skip: say in the pull request that it was run, with the run's link.
- On macOS `os.killpg` raises `PermissionError`, not `ProcessLookupError`, for a process group
  whose members have all exited and are not yet reaped. `tools/kicad_roundtrip.py` treats both
  as "nothing left to signal" (`_signal_group`); a new caller of `killpg` goes through it.
- A test must not wait for the clock. Cancelling is polled every `cancel_poll_ms` (100 by
  default): a test that needs the cancel seen at once sets it to 0.
- A test that passes because its KiCad cases were skipped proves nothing about them: the plugin's
  live-flow tests skip wherever `pcbnew` cannot be imported. Since item 2 the `kicad-roundtrip` job
  runs them with `KR_REQUIRE_LIVE=1`, which turns a skip into a failure; elsewhere they still skip.

- Importing a session gives every KiCad track and via a new UUID, so the harness's violation
  identity (`violation_signature`) calls every violation that involves existing copper new.
  Compare re-imported boards by place, as `tools/incremental_check.py` does.
- KiCad's DSN export writes coordinates to about six significant digits: existing copper more than
  100 mm from the origin comes back from a round trip moved by up to 0.5 µm. The session repeats
  the DSN exactly; the shift is KiCad's.
- On Lee's Windows PC a console program started from a process that has no console opens a
  Terminal window on his desktop: `ctest` started that way opens one for every test (measured
  2026-11-24: 12 tests, 12 windows; inside one hidden console, none). An agent's shell often has
  no console. Start `ctest`, `kr_tests.exe`, `hyperroute.exe`, `kicad-cli` and the benchmark
  scripts inside one hidden console and read the output from a file:
  `Start-Process cmd -ArgumentList '/c','<command> > <log> 2>&1' -WindowStyle Hidden -PassThru -Wait`.

## Every pull request

End the description with the line `Plan item: N` (or `Plan item: none`, with the reason), after the
three parts named above: checked, not run, would fix.
