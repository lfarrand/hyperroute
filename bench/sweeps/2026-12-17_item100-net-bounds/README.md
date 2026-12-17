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
