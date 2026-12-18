# Layout reuse on two synthetic board revisions

The two boards in `tests/fixtures/reuse-*.kicad_pcb` are synthetic.
They do not represent a customer board.
The reference has a 40 mm by 30 mm outline. The target has a 30 mm by 40 mm outline.
J1 and J2 on the target are locked.
The transform maps each point (x, y) in KiCad millimeters to (50 + y, 60 − x).

The target uses R5 in place of R1, changes its footprint and replaces BIAS with VCC.
It removes D1 and adds TP1. C1 keeps its footprint.
The expected coordinates of R5 and C1 are (62.375, 49.875) and (70, 40) mm.
The exact poses of these parts take priority over the placement grid.

Use the [corrected revision checks](#corrected-revision-checks) for the final comparison.
The earlier checks used files with incorrect net declarations.
The two original output boards are in `before.kicad_pcb.gz` and `after.kicad_pcb.gz`.

## Reference-free control

The base is `9ef908fa`. The implementation is `9e8fefe1`.
The PC was in use. The checks used Windows, Clang 23.1.7 and ordinary pages.
These results give no speed comparison.

The same program called `withhold_movable_coordinates`, `place_board` and the KiCad pose writer
on the target with each library. The staged poses, JSON report and output board match byte for byte.
The staged file gives the reference, X and Y in micrometers, angle in degrees and lock flag.
The placer uses positive Y up. The board file uses positive Y down.

## Tests

The Catch2 filter `[reuse]` checks the board pair, the three variants and the six match tiers.
It also checks repeated keys, new constraints, an oversized test point, output protection and determinism.
The two CLI runs use one and four threads. The placement code is serial.
The reference-free evaluation for item 61 receives no layout reuse options.

The [placement tests](finalbuild.log) passed 990 assertions in 28 cases.
The [coverage report](changedfinal.txt) counts 403 of 413 changed executable lines.
It uses one fresh LLVM profile from these 28 cases with the final test executable.
It excludes earlier counters. One rerun of the control program encountered incompatible counters.
The next run used a separate profile for each process.

The first Python batch included a live KiCad check for the visual report.
That check coincided with the video trial for item 173.
We excluded the batch from qualification. The [log](excluded-python.txt) identifies the tests.

## Offline test run

The [offline C++ tests](offline.log) passed 5,345,246 assertions in 944 cases.
The command was `kr_tests "~[via_spans]" --rng-seed 101`.
The via tests require a separate interval because two cases can start KiCad.

I used [one profile and its test executable](offline.sha256) for the [coverage report](offline-coverage.txt).
The command was `llvm-cov report tests/kr_tests.exe -instr-profile=offcov.profdata src include`.
This executable covered 130,538 of 138,047 executable lines (94.56%).
The result excludes the four lines of the separate command entry point in `src/main.cpp`.
I discarded a report that used both executables with the test profile.
LLVM reported 60 mismatched functions for that combination.

## Check after the item 96 merge

The first control used `9ef908faaffcd759a5803785d056f9334154abdb`.
The first implementation and the offline test executable used `9e8fefe105a9d3c9f39d6256c84efebefbfb2e18`.

Item 96 changed the placer. I built the control library again from
`f76b85bc87402fd5c9eddea72adde233719b6545`.
I built the [new executables](after-item96/executables.sha256) and the comparison library from
`abe7898f04976a4997242bc77fda94ce385a5ddb`.
I linked the same control program to each library.
The [byte comparison](after-item96/compare.log) found no change in the staged poses, placement report or output board.
The [six hashes](after-item96/reference-free.sha256) also match the [first six hashes](reference-free.sha256).

The [placement and thermal tests](after-item96/placement.log) passed 1,730 assertions in 56 cases.
Only the new test profile `focus-96112.profraw` contributed to the [changed line count](after-item96/changes.txt).
It covered 403 of 413 executable lines (97.58%) in the diff from `f76b85bc`.
The [document checks](after-item96/doc96.log) covered 125 options and 45 tests.

All 958 [offline C++ cases](after-item96/offline.log) passed 5,345,462 assertions.
The [profile from this run](after-item96/offlinecov96.log) covered 404 of 413 changed executable lines.
It used only `all-45076.profraw` from the new test executable.
I excluded all profiles from the router queue, the control and the earlier builds.

The [28 offline Python entries](after-item96/py96.log) used a separate search path.
It excluded KiCad, the router and Node.js. The Windows run skipped one POSIX shell test.
I restored Node.js to the test path and ran the [eight Waffle tests](after-item96/waffle96.log) again.
Both tests that need Node.js passed.

The first board group used KiCad 10.0.9 and the new router under an exclusive lock.
The boards were ecc83-pp, complex_hierarchy and pic_programmer.
All three [determinism checks](after-item96/small-determinism.json) passed.

## Instrumented regression run

The same executable completed the [two remaining demos](after-item96/demos-determinism.json)
and the [three synthetic cases](after-item96/custom-determinism.json).
All eight cases passed the determinism checks. KiCad found zero new DRC violations.
All eight routed counts and expansion counts matched the regression baselines.

The [gate failed](after-item96/instrumented-gate.log) on the StickHub-rules wall-time guard.
The harness measured 31.4 seconds against the limit of 17.5 seconds.
See the [error log](after-item96/instrumented-gate.err) and the [original JSON](after-item96/instrumented-gate.json.gz).
The [Release flags](after-item96/instrumented-flags.txt) include LLVM profile counters and coverage maps.
The executable contains the `.lprfc` and `.lcovmap` sections even with `KR_COVERAGE=OFF`.
The PC was in use. The first load sample came after the failure.
These data cannot separate the effects of the counters and the other work on the PC.

## Corrected revision checks

KiCad 10.0.9 rejected line 6 of the reference at `a0b5c6614cfbb2e1418b45bc435a8ee0b772d9b5`.
The board had a net name where KiCad expected a number.
The [original error log](after-item96/corrected/qualify.err.gz) includes the nine visual report tests.
All nine passed under the lock before the board load failed.
The [command log](after-item96/corrected/qualify.log.gz) records both KiCad versions.

The new test [failed five checks](after-item96/corrected/fixtureRed.log.gz) on the two inputs and three outputs.
I removed two board-level net declarations from each input.
Each pad keeps its net name. The test checks all five assignments on each board.
All 57 [placement and thermal tests](after-item96/corrected/fixtureGreen.log.gz) then passed.
The [checksums](after-item96/corrected/original.sha256) apply to the logs after decompression.

The control and implementation libraries still use `f76b85bc` and `abe7898f`, respectively.
The [three output files](after-item96/corrected/reference-free.sha256) from each library match byte for byte on the corrected target.
The correction changed only the board file. The staged poses and placement report have the same hashes as before.

I ran the [corrected pair](after-item96/corrected/pair.log.gz) at `a49d354c808a1ba47b31635ec89997aeaf200cd3`.
Both `kicad-cli` and `pcbnew` reported 10.0.9.
The [hashes](after-item96/corrected/pair.sha256) apply to the files after decompression.
For each variant, the output board and the delta match with one and four threads.
The `ignore` board also matches the reference-free control.

I ran `kicad-cli pcb drc --format json --severity-error` on each file.
Each report lists zero violations and three unconnected items. The boards have no tracks.
I checked each pad assignment in the unconnected items.
KiCad gave the expected positions of R5 and C1 for `keep`.

| Board | KiCad report | Delta |
|---|---|---|
| Reference | [DRC](after-item96/corrected/reuse-reference.drc.json.gz) | — |
| Target | [DRC](after-item96/corrected/reuse-target.drc.json.gz) | — |
| [Keep](after-item96/corrected/keep1.kicad_pcb.gz) | [DRC](after-item96/corrected/keep1.drc.json.gz) | [JSON](after-item96/corrected/keep1.json.gz) |
| [Pull](after-item96/corrected/pull1.kicad_pcb.gz) | [DRC](after-item96/corrected/pull1.drc.json.gz) | [JSON](after-item96/corrected/pull1.json.gz) |
| [Ignore](after-item96/corrected/ignore1.kicad_pcb.gz) | [DRC](after-item96/corrected/ignore1.drc.json.gz) | [JSON](after-item96/corrected/ignore1.json.gz) |

The [959 offline cases](after-item96/corrected/correctedAll.log.gz) passed 5,345,548 assertions.
The [document check](after-item96/corrected/correctedDocs.log.gz) covered 125 options and 45 tests.

## Check after the item 89 merge

I merged `28987340628f05a6c28513b2877f22e3787324e8` at `18ef3383081751a096837bc1d7ac5473ea339b05`.
The merge changed the Python harness. The C++ files and both revision fixtures stayed the same.
All [28 offline Python entries](after-item89/py89.log.gz) passed with Node.js on the search path.
I repeated the [document checks](after-item89/post89docs.log.gz). All 125 options and 45 tests passed.
The [hashes](after-item89/offline.sha256) apply to the logs after decompression.

At `3da6a6fa61e884e3a4e8576b08a81cfbb9f4ea55`, all 25 via cases passed under the lock.
This gave 984 C++ cases with the same test executable.
All 22 placement evaluation cases passed, including four live cases.
The [98 IPC tests](after-item89/ipc.log.gz) used the isolated `kipy` package and a substitute router.

The [coverage check](after-item89/fixedCoverage.log.gz) used only the [listed executables and profiles](after-item89/profiles.sha256).
The profiles from the 959 offline cases and 25 via cases gave the [test report](after-item89/correctedFull.txt.gz).
The CLI profile gave the [four lines of main.cpp](after-item89/main.txt.gz) separately.
Together they covered 132,344 of 138,536 lines (95.53%).
The [LCOV data](after-item89/correctedFull.lcov.gz) covered 404 of 413 changed lines (97.82%).
These figures precede the review corrections.

The [live group](after-item89/qualifyFixed.log.gz) used the same executable and unchanged Python files from `3da6a6fa`.
The gap report, gridless extraction, reverse path and tiled video suites passed 21, 5, 17 and 5 tests.
The [tools suite failed](after-item89/qualifyFixed.err.gz). Of 263 tests, 257 passed and five required POSIX.
The paired refill test inserted the KiCad Python path into a command without quotes.
The space in `Program Files` split the executable name.
This test uses a substitute router. The failure stopped the queue before the incremental checks.

### Incremental routing and refill

I ran the remaining checks on an export of `3da6a6fa`.
The [331 Git objects](after-item89/incremental/git-blobs.json.gz) matched that commit.
I verified [60 SHA-256 values](after-item89/incremental/original-inputs.sha256.gz) before and after this group.
These include the Release executables, the original inputs, the sessions and the scripts.
Both KiCad version checks gave 10.0.9.

The [single refill test](after-item89/incremental/resumeFirst.err.gz) passed with the short Windows path to the same interpreter.
This diagnostic does not qualify the original tools suite.
The [incremental test](after-item89/incremental/incremental.json.gz) moved Q1 by 3 mm on pic_programmer.
The router restored the three open connections in 7,163 expansions.
All 42 connections were complete. KiCad found no new violations.
The [StickHub check](after-item89/incremental/resumeFirst.log.gz) retained all previously connected GND pad pairs after refill.
The router returned 2 with +5V incomplete. KiCad counted 100 of 128 connections and no new violations.

### Release repeat on the original inputs

The [original launcher](after-item89/release/relgate.ps1.gz) used the same export at `3da6a6fa`.
The control came from `f76b85bc87402fd5c9eddea72adde233719b6545`.
The candidate came from `aab34ebe8725dd7b4adbb75f9760d21fdbd69ef4`.
Its C++ sources, headers and CMake configuration match `3da6a6fa`.
Both Release builds used `/O2 /Ob2 /DNDEBUG` without LLVM coverage options.

The [three synthetic boards](after-item89/release/custom.json.gz) passed the [original limits](after-item89/release/guardCustom.log.gz).
StickHub-rules passed the 17.5 second guard at 2.339 seconds.
The router completed 217 of 226 connections with 7,580,273 expansions and no new DRC violations.
The PC was in use. These values do not measure the effect of a change in build flags.

The [complete run](after-item89/release/relgate.log.gz) passed the original regression limits for all eight cases.
The [comparison](after-item89/release/comparison.json) gives the session hashes, expansion counts and routed counts.
All eight sessions matched the control and the instrumented run byte for byte.
The expansion and routed counts also matched. KiCad 10.0.9 found no new DRC violations.
The [raw results](after-item89/release/bench.json.gz) include three synthetic cases and five demos.
The [checksums](after-item89/release/uncompressed.sha256) include all 16 KiCad reports.
All 331 Git objects and 60 input hashes still matched after the final group.

## Review corrections

The [first replay](review/negativeReview.log.gz) and [repository tests](review/reviewRed.log.gz)
found four errors in the code at `3da6a6fa`.

- A second target or floorplan path removed the first input from the protected paths.
- A missing report path let the command use the next switch as a file name.
- Two names for one new output file could cause the board to replace the report.
- The library accepted an empty floorplan with schema version 99 in two variants.

The [first correction](review/reviewGreen.log.gz) passed 74 cases.
The [next test](review/reviewOutputsRed.log.gz) showed that repeated output options still selected the last path.
Commit `f545f9ac52f20964e484102e3d2fa7dccb27a96c` rejects repeated file options in reuse mode.
It checks the output names and parent directories before either write.
On Windows, the tests use new names for case changes, final periods and final spaces.
They check both argument orders and both directions for relative and absolute paths.
Other checks cover a hard link, two distinct outputs and all three variants with schema version 99.

The [74 CLI and reuse cases](review/reviewFinal.log.gz) passed 1,885 assertions.
The [independent replay](review/result.log.gz) passed 68 regression assertions and 290 control assertions.
The [37 option pairs](review/optionchecks.log.gz) passed 306 assertions in both orders.
The [new build](review/build.sha256) still [matches the reference-free control](review/reviewProbe.log.gz) byte for byte.
The [Release build](review/releaseReview.log.gz) uses a separate directory.

All [962 offline C++ cases](review/reviewOffline.log.gz) passed 5,345,743 assertions.
The [offline coverage](review/reviewOffCov.log.gz) used only `all-f545f9ac-11912.profraw`.
It covered 436 of 445 changed executable lines against `28987340` (97.98%).

The integration trial used an export of `f545f9ac` with the test change from [PR #279](https://github.com/lfarrand/hyperroute/pull/279).
Its tree was `fd7e87b4d9fd6464677bf0e32f3b5cbf87ad06e5`.
The [trial](review/green-item101.log.gz) passed 22 RunPipeline tests with the installed KiCad 10.0.9 interpreter.
One POSIX case did not run. The item 101 branch contains no copy of that test change.

## Check after the item 90 merge

I merged main at `3ede37d5d4724cc0bdf71ea5423a35d0efe35b04` into the branch at
`f4db245c4ea9cb238f5aed3e01cb3f68d7c68c44`. The native reader now stores copper arcs in the board.
I rebuilt the [executables](after-item90/executables.sha256) in a separate directory.
The [build log](after-item90/build90.log.gz) includes two existing warnings about `getenv` in the router tests.
GCC accepted all three changed C++ source files with warnings as errors.

I used the [same program](after-item90/probe.cpp.gz) with the two Release libraries.
The [build commands](after-item90/build90.cmd.gz) include six binary comparisons.
The [staged poses, placement report and board](after-item90/reference-free.sha256) match main byte for byte.
They also match the earlier control from `f76b85bc` on the corrected target.

All [969 offline cases](after-item90/offline90.log.gz) passed 5,345,897 assertions.
The same run checked the 125 options and passed all 45 document tests.
The [offline coverage](after-item90/coverageOffline90.log.gz) used only `all-f4db245c-96364.profraw`.
It covered 436 of 445 changed executable lines against `3ede37d5` (97.98%).

## Check after the item 41 merge

I merged main at `2b7a1377bee9d1a5ba6c0065e9fc9e5229f3c824` into the branch at
`034f0637d3a3699f4663ee55f11b2af0002a1a19`.
The [record check](after-item41/record41.log.gz) compared the shared router files, Python files, gates and records with main.
They match. I checked the counts in `pc/0027` and `krt-boards/0020` and the new limits for `video`.
This check read the existing records. It did not run the 29 boards again.

The [new build](after-item41/build41.log.gz) uses a separate directory and [new executables](after-item41/executables.sha256).
I ran the [control program](after-item90/probe.cpp.gz) again with the two Release libraries.
The [six hashes](after-item41/reference-free.sha256) still match the earlier comparisons.
All [970 offline cases](after-item41/offline41.log.gz) passed 5,345,928 assertions.
These include the new test of recovery after via removal.
The [offline coverage](after-item41/coverageOffline41.log.gz) used only `all-034f0637-42492.profraw`.
It covered 436 of 445 changed executable lines against `2b7a1377` (97.98%).

### Placement and arc checks

The [placement commands](after-item41/c10Verify.ps1.gz) used the new build with KiCad 10.0.9.
The [results](after-item41/c10Verify.log.gz) show identical boards and deltas at one and four threads.
I compared all six files with the corrected outputs from `a49d354c`. Each pair matched byte for byte.
KiCad found zero violations and three unconnected items on each of the five unrouted boards.
I checked all five pad assignments on each board and the exact positions of R5 and C1 for `keep`.
The [checksums](after-item41/pair.sha256) identify the reports and boards after decompression.

For a separate check, I used the synthetic arc board from item 90 as both inputs to `keep`.
The [delta](after-item41/arc-placed.json.gz) shows that U1 and U2 kept their positions.
The arc and three segments in the [result](after-item41/arc-placed.kicad_pcb.gz) match the original text.
KiCad reported no violations or unconnected items [before](after-item41/arc-pair.drc.json.gz)
or [after](after-item41/arc-placed.drc.json.gz) placement.
This test does not move parts that have tracks. Use an unrouted target for layout changes.

The [Python checks](after-item41/c10Verify.err.gz) passed all 22 placement evaluation tests, including four live cases.
They also passed the 16 regression tests, the phase group test and the test of the C10 recovery order.
There were no skips in this group.

### Coverage

The via tests passed 591 assertions in 25 cases. The same test executable passed all 995 C++ cases.
I combined only the two [test profiles](after-item41/profiles.sha256) for the [test report](after-item41/full.txt.gz).
The [CLI report](after-item41/main.txt.gz) used a separate profile for the four lines in `src/main.cpp`.
Together the reports cover 132,700 of 138,862 executable lines in `src` and `include` (95.56%).
The [changed line check](after-item41/coverageFull41.log.gz) used the [LCOV data](after-item41/full.lcov.gz)
and the diff from `2b7a1377`. It covers 436 of 445 changed executable lines (97.98%).
The [commands](after-item41/coverageFull41.cmd.gz) exclude all other profiles.

### C10 Release checks

The [first launcher](after-item41/c10Regress.ps1.gz) used the log label `c10_custom` as a directory name.
It [stopped before the first board](after-item41/c10Regress.err.gz).
I separated the label from the input path in the [corrected launcher](after-item41/c10Final.ps1.gz).
I checked all eight input paths before I ran the three groups.

The [Release run](after-item41/release/c10Final.log.gz) passed all eight regression and determinism cases.
The [results](after-item41/release/bench.json.gz) include the five demos and three synthetic cases.
I compared the candidate at `034f0637` with the Release control at `2b7a1377`.
All [session hashes, expansion counts and routed counts](after-item41/release/comparison.json) match.
The comparison also matches the [earlier Release run](after-item89/release/comparison.json) on these same eight inputs.
KiCad 10.0.9 found no new violations. The [checksums](after-item41/release/uncompressed.sha256)
include both DRC reports for each board.

The PC was in use. These checks give no speed result.
The earlier tools failure remains on this branch. See the [separate test of the correction](review/green-item101.log.gz).
