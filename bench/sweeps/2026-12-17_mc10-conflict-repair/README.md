# Item 82, MC10 Track B

KiCad 10.0.9 found no new DRC violations on the first 28 boards.
The router gained one connection each on `StickHub` and `fb_t2q_human`.
All 28 DSN files match the ledger after removal of the export path.
The routing expansion counts agree after exclusion of the diagnostic and joint repair phases.
The last board check and the last single-thread replays remain open.

## StickHub

The eight-thread control without the option reproduced the ledger session.
The control had two open connections on `+1V8`, one on `/U3D-` and one on `/U7D-`.
Joint repair closed `/U7D-`. KiCad confirmed 223 of 226 connections, up from 222.
KiCad found no new DRC violations.

The solver tried three zones, 59 candidates and 15 minimal UNSAT cores.
One assignment passed the exact checks.
The final session has different copper on `+3.3V`, `+5V`, `/D+`, `/U7D+`, `/U7D-` and `GND`.
The router also smooths copper after joint repair.
These six differences describe the final session.

The pass used 724,626 fine A* expansions.
The control used 8,840,897 expansions. The run with joint repair used 9,565,523.
One and eight threads gave the same session and work counts.

## fb_t2q_human

The eight-thread control reproduced the original session with 118 of 139 connections.
Joint repair closed `/DDR3 16x1/SDQ2` and increased the count to 119.
KiCad found no new DRC violations.
The other open connection counts did not change.

The router tried two zones, 43 candidates and seven minimal UNSAT cores.
The pass used 2,000,000 fine A* expansions and 702 coarse expansions.
The `phase` object includes both counts.
The `conflict_repair.expansions` counter includes only the fine searches.

The final session has different copper on six nets.
Five belong to `/DDR3 16x1` and have the names `SDQ11`, `SDQ12`, `SDQ2`, `SDQS0N` and `SDQS1N`.
The sixth net is `VCC-DRAM`.

## Local tests

The synthetic six-net case with five blockers gains the last connection, from 15 to 16.
The second case adds a keepout. The solver leaves the original session intact.
Both cases pass `verify_routes()` and `copper_connected()` on complete nets.
One and four threads give the same session, expansion count and solver counters.
Two more tests cover cancellation and a zone with fewer than five nets.

A separate test simulates a via contact that the grid count misses.
The export still sees the full connection.
The router skips the complete target and uses its export count when it acts as a neighbor.
The test checks the solver counters against the original run.

The build at `64eafc3c` includes the merge of `f76b85bc` for item 96.
AMD Clang 24.0.0 reported `'_wfopen' is deprecated` in unchanged CLI code.
The focused tests passed all 710 assertions in 22 cases.
All 45 document checks passed. The CLI check found all 124 options.

The 1,031 CTest entries include 1,007 offline entries and 24 entries that can run board checks.
The serial run passed all 1,007 offline entries, with 19 internal skips in Python.
A parallel run first failed at `test_live_view.cpp:550`.
The deadline test got an empty response instead of `HTTP/1.1 408 Request Timeout`.
The unchanged test passed five consecutive runs in isolation before the serial repeat.

The separate IPC run used the isolated `kicad-python` 0.9.3 package.
It passed 97 tests and skipped the schema check.
The Windows environment lacks the Linux schema path.
Another Python check needs a shell script as the binary.
The qualification excludes all earlier live results that ran without the router lock.

The focused LLVM run covered 207 of the 213 changed executable lines in the four C++ source files.

## Method

The test used commit `f96953920095273d768ae31511eec7e71a891f0e` with `5e76d9db` as the main branch reference.
The worker checked the executable hash before and after each group.
The rebuild at `0929dbf0` includes the merge of `9ef908fa`.
Only bytes 128 and 129 of the PE timestamp changed.
All benchmark boards use the original executable.

The merge at `64eafc3c` includes `f76b85bc`, which changed placement and thermal analysis.
The routing source and command options for the benchmark did not change.
The regression gates and the live tests use that later build.
Its SHA-256 is `376aa571ec22b029d0b0bb1cb551372187fd69325b018ff4ec72d1e11f8a84d1`.

The rebuilt executable had SHA-256 `e9e960c75298ae9a495c3fcdf0268f8079bbb849d34653a7a76b1591d3b14477`.
AMD Clang 24.0.0 built the Release executable with `-O3 -DNDEBUG -ffp-contract=off`.
The PC ran Windows 11 Pro on a Ryzen 9 9950X3D2 with 16 cores and 32 hardware threads.

The PC used the High performance power plan. The PC was in use. The router used ordinary pages. These results give no speed comparison.

KiCad CLI and the Python module `pcbnew` both used version 10.0.9.
The test used the eight demo boards from that version and the 21 boards in the [KRT corpus](../../corpus/krt/README.md).
Each board kept its project rules.
The test used the same binary for each thread count.

The [results](results.json) contain the board scores, the solver counters and the SHA-256 hashes.
Each DSN and both DRC reports must specify KiCad 10.0.9.
The DSN hash excludes the first line because that line contains the export path.
The SES hash includes every byte.

The `baseline_*` fields refer to the [16 December ledger](../2026-12-16_open-connection-ledger/README.md).
That ledger used KiCad 10.0.9.
A different DSN hash prevents a direct comparison with that record.
The ledger used `--explain-unrouted`.
The comparison excludes its diagnostic expansions and excludes the additional repair phase from the new run.
The `ledger_routing_expansions` and `ledger_explain_expansions` fields separate the two parts of the ledger total.

The router counts a commit only after the solver and the exact checks accept a complete assignment.
The `gained` value counts new connections in that assignment.
The `score` object gives the KiCad result after import.
The `one` object gives the single-thread replay.
The replay checks the SES hash, connection count, searches, expansions and solver counters.
The optional `control` object gives an eight-thread run on the same DSN without `--conflict-repair`.

## Reproduction

Use the KiCad 10.0.9 Python interpreter.
Put the same version of `kicad-cli` first on the search path.
Run these commands separately from the repository root.
Replace `ROUTER` with the path to the executable.

```text
python tools/bench.py --router ROUTER --out demos --json demos.json --demos -- --threads 8 --conflict-repair
python tools/bench.py --router ROUTER --out krt --json krt.json --boards bench/corpus/krt -- --threads 8 --conflict-repair
```

Use this command for each DSN file.
Replace `BOARD.dsn` with the path to that file.
The full determinism command repeats the eight-thread run.

```text
python tools/determinism.py --router ROUTER --threads 8 --project-rules BOARD.dsn -- --conflict-repair
```

## Limits

A minimal UNSAT core applies only to the candidates in the zone.
The solver cannot prove that a board has no other legal route.
The default keeps joint repair off.
Track A still needs an exclusive PC slot for the AMD uProf IBS measurements.

## Earlier screen

The [two-board screen](screen-10.0.8.json) used KiCad 10.0.8 before Lee specified 10.0.9.
The solver made no commit on either board.
On `StickHub`, the DSN files have different pad geometry.
One 400 × 600 µm pad has a 50.19 µm corner radius in 10.0.8. The radius in 10.0.9 is 50 µm.
The qualification results exclude this screen.
