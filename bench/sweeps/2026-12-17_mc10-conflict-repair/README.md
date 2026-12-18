# Item 82, MC10 Track B

## Checks after the audit and placement changes

I merged `d3527a1a` into `34ee2fdf` after the full run.
Items 100 and 101 cover per-net limits and optional placement reuse.
They kept the previous router settings and benchmark inputs.

The [focused repeat](after-101.json) covers both gains and a case with no gain on `interf_u`.
All three sessions, copper counts, expansions and solver counters match the full run at `4fbfa43d`.
The one-thread replays matched the eight-thread runs.
Both default controls also matched.
KiCad CLI and `pcbnew` both reported 10.0.9. KiCad found zero new DRC violations.

The Release build passed 1,532,581 assertions in 130 focused cases.
All 1,061 offline CTest entries passed. The Python suites skipped 19 internal cases.
The separate IPC run passed 97 tests and skipped the Linux schema check.
All 46 document checks and 137 option checks passed.

MSVC 19.52.37032 accepted the five C++ files. The focused LLVM run covered 219 of 225 changed executable lines in those files.
The five demo and three synthetic regression and determinism checks passed.
The Q1 move on `pic_programmer` used 7,163 expansions with zero opens and zero new DRC violations.

Both live via tests passed.
The 24 Python suites passed 644 tests and skipped five platform cases.
All live groups kept the router lock through child exit.
The PC was in use. These results give no speed comparison.

## Check after item 105 on 18 December 2026

The [repeat](after-105.json) used `4fbfa43dd03527fc466976428ff3196fedf0b7a6` after the merge of `9ae50b88`.
This build includes the CLI, fabrication and Copperhead changes.
KiCad CLI and `pcbnew` both reported 10.0.9.
The PC was in use. These results give no speed comparison.

The option raised the total from 6,745 to 6,747 of 7,523 connections.
KiCad found zero new DRC violations. No net lost a connection.
All 29 boards matched the item 97 sessions, copper counts, work counts and solver counters.
The five default controls and all 29 one-thread replays also matched.

The Release build passed 1,531,172 assertions in 106 focused cases.
All 1,037 offline CTest entries passed. The Python suites skipped 19 internal cases.
The separate IPC run passed 97 tests and skipped the Linux schema check.

All 46 document checks and 134 option checks passed.
MSVC accepted the five C++ files. The focused LLVM tests covered 219 of 225 changed executable lines in those files.
The regression, determinism and incremental checks passed.

The two live via tests passed.
The 24 Python suites passed 644 tests and skipped five platform cases.
These suites include all 12 Copperhead tests and 11 fabrication tests.

## Geometry check after item 97 on 18 December 2026

The [repeat](after-97.json) used `6c9887ebceeafc7d404e2a2a81016d9e26f4dee0` after the merge of `20ca84cc`.
Item 97 changed the minimum obstacle radius for the free disk test.
The [reference](../2026-12-18_item97-geometry/README.md) uses `f722457f` and the records `pc/0029` and `krt-boards/0022`.
KiCad CLI and `pcbnew` both reported 10.0.9. The PC was in use. These results give no speed comparison.

The option again closed two connections and raised the total from 6,745 to 6,747 of 7,523.
All 29 sessions, work counts and solver counters match the item 172 run.
All five default controls and all 29 one-thread replays also match.
No net lost a connection. KiCad found zero new DRC violations.

The Release build passed 1,530,625 assertions in 82 focused cases.
All 1,030 offline CTest entries passed. The Python suites skipped 19 internal cases.
The separate IPC run passed 97 tests and skipped the Linux schema check.

All 46 document checks and 124 option checks passed.
MSVC accepted the five C++ files. The focused LLVM tests covered 219 of 225 changed executable lines in those files.

The regression, determinism and incremental checks passed.
Both live via tests passed. The 22 Python suites passed 616 tests and skipped five platform cases.
The tools test used the full path to the KiCad interpreter.

## Repeat after item 172 on 18 December 2026

The [item 172 run](after-172.json) used `4cbd2110b899373ce0e23ac7c972a89bce6a196c` after the merge of `b8630592`.
The [reference](../2026-12-17_glasgow-transition/README.md) uses `b4746063` and the records `pc/0028` and `krt-boards/0021`.
KiCad CLI and `pcbnew` both reported 10.0.9.
The PC was in use. These results give no speed comparison.

| Suite | Default | With joint repair | New DRC violations |
|---|---:|---:|---:|
| Eight demos | 2,805/2,835 | 2,806/2,835 | 0 |
| 21 KRT boards | 3,940/4,688 | 3,941/4,688 | 0 |
| All 29 boards | 6,745/7,523 | 6,747/7,523 | 0 |

Joint repair closed `/U7D-` on `StickHub` and `/DDR3 16x1/SDQ2` on `fb_t2q_human`.
No net lost a connection. The other 27 sessions match the reference byte for byte.
All 29 boards kept the reference expansion counts outside the joint repair phase.
One and eight threads produced identical sessions, search counts, expansions and solver counters on all 29 boards.

I repeated the default runs on both boards with gains.
I also repeated them on `glasgow_revC`, `haasoscope_pro_max_test` and `ulx3s`.
These three sessions changed between C10 and item 172.
All five controls match the item 172 sessions and expansion counts.
Glasgow kept 745 of 811 connections and 279 vias with both settings.
The supplier check for the via at U30-C10 still applies.

The router tried 150 targets and found 18 zones on ten boards.
The solver used 372 candidates, 72 minimal UNSAT cores and 267 decisions.
Both complete assignments passed certification.
The 1,514 searches used 17,470,526 fine expansions and 89,106 coarse expansions.
Each pass stayed within the limit of 2,000,000 fine expansions.

The Release build passed 1,779 assertions in 41 focused cases.
All 1,021 offline CTest entries passed. The Python suites skipped 19 internal cases.
The separate IPC run passed 97 tests and skipped the Linux schema check.
MSVC accepted the five C++ files. The focused LLVM run covered 219 of 225 changed executable lines in those files.

Regression and determinism checks passed on five demos and three synthetic rule boards.
The Q1 move on `pic_programmer` used 7,163 expansions and left no open connections or new DRC violations.
Both live C++ via tests passed.
The 22 Python suites passed 616 tests and skipped the same five platform cases.
All live groups kept the router lock through child exit.

## Repeat after C10

The [new run](after-c10.json) used `abfef32893c6ff596c3b0865d64626eb7cc22739` after the merge of `2b7a1377`.
The reference uses [C10](../2026-12-17_c10-final-access/README.md) at `35664b4a` with the records `pc/0027` and `krt-boards/0020`.
Both KiCad tools reported 10.0.9.
The PC was in use. These results give no speed comparison.

The eight demos gained one connection and reached 2,806 of 2,835.
The 21 KRT boards gained one connection and reached 3,939 of 4,688.
The total increased from 6,743 to 6,745 of 7,523.
KiCad found zero new DRC violations. No net lost a connection.

The pass closed the same two connections on `StickHub` and `fb_t2q_human`.
The other 27 sessions match C10 byte for byte.
Both controls without the option match C10.
One and eight threads produced identical sessions, work counts and solver counters on all 29 boards.

All ten boards with C10 recovery kept their search and expansion counts for that phase.
The pass tried 149 targets and used 1,512 searches.
It added 17,470,526 fine expansions and 89,101 coarse expansions.
The 18 zones had 372 candidates. The solver used 72 minimal UNSAT cores and 267 decisions.
Both complete assignments passed certification.

The [separate check of earlier results](rescore-89.json) used `kicad_roundtrip.rescore()` from the same merge.
It checked the original input hashes before and after each calculation.
The input manifest at `f9151c12` names the first executable from `f9695392`.
All 29 scores, off-board results and copper counts agree.

The Release build passed 1,530 assertions in 35 focused cases.
It reported deprecation warnings for `_wfopen` and `getenv` in unchanged code.
All 45 document checks and 124 option checks passed.
MSVC 19.52.37032 accepted the five C++ source files with `/Zs /W4 /WX /permissive-`.
The focused LLVM tests covered 219 of 225 changed executable lines in those files.

All 1,016 offline CTest entries passed. The Python suites skipped 19 internal cases.
The separate IPC run passed 97 tests and skipped the schema check.
The updated regression, determinism and incremental checks passed.
The incremental check used 7,163 expansions and left no open connections or new DRC violations.

Both live via tests passed under the lock.
The 22 Python suites passed 615 tests and skipped the same five platform cases.
The headless plugin test used real board operations. It excluded editor registration.

## Original run before C10

KiCad 10.0.9 found zero new DRC violations on all 29 boards.
The option raised the total from 6,735 to 6,737 of 7,523 connections.
The eight demos gained one connection on `StickHub` and reached 2,804 of 2,835.
The 21 KRT boards gained one on `fb_t2q_human` and reached 3,933 of 4,688.
No board lost a connection. The other 27 sessions match the ledger byte for byte.

All 29 DSN files match the ledger after removal of the export path.
The routing expansion counts agree after exclusion of the diagnostic and joint repair phases.
The 19 controls without joint repair match the ledger sessions.
These controls include both boards with new routes.

The pass tried 150 targets and found 18 zones on ten boards.
The solver used 372 candidates, 72 minimal UNSAT cores and 267 decisions.
It found two complete assignments. Both passed certification.
The pass used 1,514 searches with 17,470,526 fine expansions and 89,106 coarse expansions.
The table shows fine expansions for joint repair only.

One and eight threads gave identical sessions, searches, expansions and solver counters on all 29 boards.

| Board | Ledger | With repair | Zones | Commits | Repair expansions | New DRC | 1t = 8t |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20 | 20/20 | 0 | 0 | 0 | 0 | yes |
| `interf_u` | 198 | 198/200 | 1 | 0 | 1,572,785 | 0 | yes |
| `pic_programmer` | 125 | 125/125 | 0 | 0 | 0 | 0 | yes |
| `StickHub` | 222 | 223/226 | 3 | 1 | 724,626 | 0 | yes |
| `multichannel_mixer-unrouted` | 160 | 160/160 | 0 | 0 | 0 | 0 | yes |
| `complex_hierarchy` | 112 | 112/112 | 0 | 0 | 0 | 0 | yes |
| `kit-dev-coldfire-xilinx_5213` | 534 | 534/534 | 0 | 0 | 0 | 0 | yes |
| `video` | 1432 | 1432/1458 | 2 | 0 | 2,000,000 | 0 | yes |
| `cap_chain` | 4 | 4/4 | 0 | 0 | 0 | 0 | yes |
| `esp_prog` | 45 | 45/46 | 0 | 0 | 0 | 0 | yes |
| `fb_t2q_fresh` | 115 | 115/139 | 2 | 0 | 2,000,000 | 0 | yes |
| `fb_t2q_human` | 118 | 119/139 | 2 | 1 | 2,000,000 | 0 | yes |
| `fb_t2q_pairs` | 115 | 115/139 | 2 | 0 | 2,000,000 | 0 | yes |
| `fb_t2q_pairs2` | 118 | 118/139 | 1 | 0 | 2,000,000 | 0 | yes |
| `flat_hierarchy` | 127 | 127/127 | 0 | 0 | 0 | 0 | yes |
| `glasgow_revC` | 742 | 742/811 | 1 | 0 | 503,621 | 0 | yes |
| `haasoscope_pro_max_test` | 334 | 334/544 | 0 | 0 | 1,920,000 | 0 | yes |
| `lvds_converter_dualclk` | 54 | 54/54 | 0 | 0 | 0 | 0 | yes |
| `orangecrab_ext_pll` | 547 | 547/735 | 3 | 0 | 566,059 | 0 | yes |
| `qfn_csi_underpad_diff` | 4 | 4/4 | 0 | 0 | 0 | 0 | yes |
| `qfn_diffpair_escape` | 1 | 1/1 | 0 | 0 | 0 | 0 | yes |
| `qfn_interior_pads` | 3 | 3/3 | 0 | 0 | 0 | 0 | yes |
| `qfn_underpad_coupling` | 0 | 0/0 | 0 | 0 | 0 | 0 | yes |
| `rp2350_fpga_eensy_prePlane` | 181 | 181/227 | 0 | 0 | 183,435 | 0 | yes |
| `sonde_u` | 66 | 66/66 | 0 | 0 | 0 | 0 | yes |
| `splitflap_driver` | 201 | 201/201 | 0 | 0 | 0 | 0 | yes |
| `tigard` | 290 | 290/290 | 0 | 0 | 0 | 0 | yes |
| `ulx3s` | 689 | 689/827 | 1 | 0 | 2,000,000 | 0 | yes |
| `watchy` | 178 | 178/192 | 0 | 0 | 0 | 0 | yes |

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

### Plans with more than one route stage

At `b93114b4`, four assertions failed because the plan omitted repair counters from later stages.
Commit `919a3cf8` adds all nine counters from each accepted route stage.
The tests cover both stage orders, repeat the repair stage and check unsuccessful searches.
They also check the default, the exact session and the total expansion count.
All 1,526 assertions in 34 cases passed with the correction.

### Original gates after the item 96 merge

The gate used router and test binaries from `64eafc3c248ef447ea6dcd174de3afe5c2e496fb`.
The checkout at `f3a3e5ce` had identical Python tests, tools and plugin files.
Each group held the router lock until all its children exited.
KiCad CLI and `pcbnew` both reported 10.0.9.

All five demos and three synthetic rule boards passed `ci_regression.py` and `determinism.py`.
The incremental check moved Q1 by 3 mm on `pic_programmer`.
It used 7,163 expansions and left no open connections or new DRC violations.

Both C++ via tests passed. The initial filter also ran two more cases.
All four passed, but the external script expected exactly two.
The corrected script verified the two requested names in the log.

The 22 Python suites ran 603 tests. They passed 598 and skipped five.
Four tests need POSIX signals or process groups. One uses an executable script in place of a router.

The plugin test intercepted editor registration only during import.
It used real board operations and the installed Windows demos.
The tools test used the short Windows path to the same KiCad interpreter.

## Method for the first 29 boards

The test used commit `f96953920095273d768ae31511eec7e71a891f0e` with `5e76d9db` as the main branch reference.
The worker checked the executable hash before and after each group.

The rebuild at `0929dbf0` includes the merge of `9ef908fa`.
Only bytes 128 and 129 of the PE timestamp changed.

All benchmark boards use the original executable.
Its SHA-256 is `95b7b387970c69a5f6cdaf8d7dee9dc669715755bf2a0a0c29fe2679cb36d47e`.
The rebuild at `0929dbf0` had SHA-256 `e9e960c75298ae9a495c3fcdf0268f8079bbb849d34653a7a76b1591d3b14477`.

The merge at `64eafc3c` includes `f76b85bc`, which changed placement and thermal analysis.
The routing source and command options for the benchmark did not change.
The regression gates and the live tests use that later build.
Its SHA-256 is `376aa571ec22b029d0b0bb1cb551372187fd69325b018ff4ec72d1e11f8a84d1`.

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
