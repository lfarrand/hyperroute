# Item 100. Check the copper limits for a net

Test date 2026-12-17. The base was `9ef908fa`. The test commit was `33ccaa0d`.
The PC was **in use**. The release build used GCC 16.2, ordinary pages and KiCad 10.0.9.
These tests give no speed result.

## Synthetic power stage

The [fixtures](../../../tests/test_net_bounds.cpp) model SW and VIN on a TPS5430 power stage.
They do not represent a measured board. Both boards passed the existing board audit.
The [JSON results](proof.json) give the values from the CLI.

| SW check | Limit | Direct route | Detour |
| --- | ---: | ---: | ---: |
| Routed area outside pads (mm²) | ≤ 2 | 2 | 9.964705908 |
| Track length (mm) | ≤ 6 | 6 | 14 |
| Widest path (mm) | ≥ 0.5 | 0.5 | 0.25 |

The direct route passed all three limits. The detour failed all three.
The gap between the SW pads was 4 mm. Both VIN tracks passed the 1 mm width limit.

## Copper comparison

A separate synthetic DSN has one connection. The CLI routed it twice in separate empty directories.
Both commands wrote `sw.ses` and `sw.kicad_pcb`. The second command specified a minimum width of 1 mm.
The 0.25 mm route failed this limit. Both commands succeeded.

The session header includes the file name. The first test at `8668cb2e` used two different names.
It failed the comparison. The corrected test uses the same name in both directories.
It checks that each file contains data and compares all bytes, including the headers.
The JSON results include the size and SHA-256 digest of each output.

## Repeat the checks

Run `kr_tests "[net_bounds]"` from the test build. See the [measurement rules](../../../docs/USER_GUIDE.md#check-limits-for-a-net).
The 10 cases passed 789 assertions. They include 360 rotations of a track joint.
The coverage run also included `[part_data]`. All 18 cases passed 1,152 assertions.
Gcov 16.2 recorded hits on 596 of 599 changed executable lines in `src` and `include`.
This count includes the shared JSON reader.

The complete list had 971 C++ cases. The offline run passed 936 cases and 5,345,214 assertions.
The second run passed all 35 cases and 1,380 assertions with `[via_spans],[net_bounds]`.
This run required both live KiCad checks. The two lists had no common names.
Both `kicad-cli` and `pcbnew` reported 10.0.9.

## Repeat after item 96

I merged `main` at `f76b85bc` into the test branch. The new test commit was `d3a44e00`.
The 950 offline cases passed 5,345,430 assertions. All 35 cases in the second run passed 1,380 assertions.
The two lists matched all 985 case names from `--list-tests`.
Both KiCad programs reported 10.0.9.

The CLI wrote new files in fresh directories. The two complete sessions matched.
The two complete native boards also matched. The measurements, sizes and digests in
the new JSON file matched [the original results](proof.json) byte for byte.
The coverage run again passed 1,152 assertions and covered 596 of 599 changed executable lines.

## Regression checks at `d3a44e00`

The regression and determinism checks passed on five KiCad demos and three synthetic rule boards.
The [board results](gates.json) give the routed counts, expansions, new violations and session digests.
KiCad 10.0.9 found zero new violations on each board.
Each determinism check compared two runs with all threads and one run with one thread.

The incremental check moved Q1 by 3 mm on `pic_programmer`.
The move opened three connections. The new route used 7,163 expansions.
It left no open connections and no new DRC violations.

The 29 Python suites without board work passed. I repeated the IPC unit suite with the isolated
`kicad-python` 0.9.3 package and the KiCad 10.0.9 schema. All 98 IPC tests passed.
Windows skipped the POSIX archive test that needs a shell script as the executable.
I excluded the earlier visual report result because that test could start DRC without the shared lock.

## Python checks at `61dab7da`

Python 3.15 ran 11 suites under the board lock. It passed 376 tests and skipped 47.
I saved the CTest log. I then ran all 22 board suites with KiCad Python 10.0.9 under the lock.
They passed 598 tests. This includes 42 of the tests that Python 3.15 skipped.
The two live visual report tests passed. The 29 offline suites passed 478 tests after the IPC repeat.
The combined result was 1,076 passes and six POSIX skips on Windows.

For the plugin test, I disabled only editor registration during import.
I checked that the test used the real KiCad board functions and router.
A temporary drive mapping gave the Windows tests access to the installed demos and IPC schema.

## Repeat after item 89

At `66ed2d51` the branch included `main` at `28987340`.
The C++ executable files did not change. The case list still had 985 entries.
I repeated the 35 cases under the lock, including the live via tests.
The [copper comparison](proof.json) and [eight board results](gates.json) matched the earlier files byte for byte.
The incremental check again left zero opens and zero new violations.

The separate StickHub check with `--keep-pours` gave a partial route.
The router completed 102 of 113 connections and returned 2.
KiCad found no new violations. The refill check found no lost GND pad pairs.

One test in `test_tools.py` failed with the full Windows path to the KiCad interpreter.
The test command did not quote the space in `Program Files`.
I kept the first log and verified that the short path referred to the same executable.
The unchanged suite passed all 258 applicable cases with the short path.
This included `RunPipeline.test_paired_board_template_keeps_all_three_refill_modes`.
The 29 offline suites passed 480 tests. The 22 KiCad suites passed 614.
The total was 1,094 passes and six POSIX skips.

## Precision checks before the next merge

At `66ed2d51`, a 6 mm track from x = 8.001 mm failed a 6 mm maximum.
The audit gave 6.000000000000001 mm. At x = −8.001 mm the same length passed an incorrect maximum of 5.999999999999999 mm.
The conversion from millimeters to micrometers and back also changed a 0.1203 mm width.

The new `[net_limits]` case failed 10 of 38 assertions with the old code.
At `60f2a5f7` all 38 passed. The case includes adjacent limits, a translated 3-4-5 diagonal,
a 4,000 mm span and dimensions between nanometers.
The audit subtracts coordinates in nanometers only if both coordinates are on that grid.
It keeps the original width of an unchanged track. It applies no tolerance to a limit.

A separate check used ten offsets from −2,000 to 2,000 mm and four widths.
It used both directions, one or two segments, and the exact and adjacent limits for each measurement.
Of 1,440 comparisons, the old code gave 144 length errors and 120 width errors.
It gave no area errors. The correction passed all 1,440 comparisons.

## Repeat after items 90 and 41, Step C10

At `125f4316` the branch included `main` at `2b7a1377`.
The audit now checks the native arc list. The tests add and remove an arc in memory.
An arc on the measured net prevents a measurement.

The GCC 16.2 Release build used `-O2`, static linking and ordinary pages.
GCC reported two array bounds warnings in the unchanged differential pair router.
All six changed source files passed the GCC coverage build with warnings as errors.
They also passed the MSVC syntax check with `/W4 /WX`.

| Check | Result |
| --- | --- |
| Offline C++ tests | 957 cases, 5,345,574 assertions passed |
| `[via_spans],[net_bounds],[post_via]` under the lock | 37 cases, 1,470 assertions passed |
| `[net_bounds],[part_data]` with coverage | 19 cases, 1,208 assertions passed |
| Changed executable lines in `src` and `include` | 602 of 604 covered (99.67%) |
| Independent comparisons at and near the limits | 1,440 passed |
| Options, version, briefs and dashboard | 124 options matched. The version check and 56 tests passed. |

The two C++ lists matched all 994 case names in Catch2 and CTest without overlap.
The second list included both live via checks and the C10 recovery case.
The full sessions contained 282 bytes each. The full native boards contained 877 bytes each.
Each pair matched byte for byte. Both [the measurements](proof.json) and
[the eight board results](gates.json) matched the original files.

The five demos and three synthetic rule boards passed regression and determinism.
The Q1 move used 7,163 expansions and left zero opens and zero new violations.
The separate StickHub refill check again gave 102 of 113 connections, no new violations and no lost GND pad pairs.

The 29-board native check compared DRC and DSN results after a native round trip.
This check passed. The audit does not change routing.
The existing C10 records `pc/0027` and `krt-boards/0020` and the regression limits did not change.

The [Python test counts](python-tests.csv) give the results for each suite at three commits.
At `125f4316`, the 29 offline suites passed 480 tests after the IPC repeat.
The 22 suites under the lock passed 615 tests. The total was 1,095 passes and six POSIX skips.
The 51 suites matched the CTest list. CTest calls `gridless_replay_extract` by the name `python_gridless_extract`.
Both KiCad version checks gave 10.0.9 for each group.

All eight [CI checks](https://github.com/lfarrand/hyperroute/actions/runs/50142259066) passed at `125f4316`.
The PC was in use throughout the local checks. These results give no speed comparison.
