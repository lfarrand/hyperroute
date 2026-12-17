# Item 99. Copper clearance

The reference is `main` at `5e76d9db`. The router source is `677f07de`.
The PC was in use. These checks give no speed data.
The PC has an AMD Ryzen 9 9950X3D2 with 16 cores and 32 logical processors.

The Release build used MinGW GCC 16.2, C++20, `-O3 -DNDEBUG -ffp-contract=off` and static linkage.
The KiCad CLI and the KiCad Python module each gave version 10.0.9.

The merge of `main` at `9ef908fa` added the optional GPU screen for item 84.
Neither router executable contains the GPU screen functions.
Only the PE timestamp and checksum changed when I built the candidate again at `42636357`.
All comparisons use the original two executables.

The merge at `decc798a` includes the solver and placement changes for item 96 at `f76b85bc`.
I made a separate Release build for the checks after this merge.
The build changed five object files for placement, the solvers and the CLI.
The other 55 core object files matched the build at `42636357`.
These files include the router and the clearance calculation.
The default board comparisons do not use the placement or thermal options.

## Checks after the merge of items 89, 90 and 41

I merged `main` at `2b7a1377bee9d1a5ba6c0065e9fc9e5229f3c824` into the item 99 branch.
I built `d556736cc4735662acfbd4a91b6d00d64a229132` in a separate directory with the same Release flags.
The merge kept the new Python harness, the native arc changes and the recovery step after via removal.

The offline CTest run passed 1,023 entries. It had 994 C++ cases and 29 Python groups.
It covered the seven new arc and pair cases and the new test of recovery in a narrow channel.
I used `ctest -j1 --no-tests=error --output-on-failure --tests-from-file` with the same 24 exclusions as before.

The [score check](rescore.json) used the new harness on the 29 original pairs of stripped and routed boards.
It removed the old score, copper and off-board fields before it called `kicad_roundtrip.rescore`.
The check required the same scores, copper counts, off-board data, clearance ratios and board hashes.
All 29 checks passed. This check used the original DRC reports.

The two native via cases passed 79 assertions again under the lock.
The CTest Python interpreter ran `RunPipeline` with a substitute router.
It passed 14 tests and skipped one case that needs a POSIX executable script.
The installed KiCad interpreter has a space in its path. The substitute command at this revision does not quote that path.

KiCad Python passed 108 tests in `test_tools.py`.
The selection was `Table CopperAuditHistory TestABBench DsnKeepouts RuleCorpus CompareRoutes Regression`.
The separate `StickHub` refill check kept all GND pairs and gave no new DRC violations.

The final live groups used `KR_REQUIRE_LIVE=1` and the executable paths from the new build.
The connectivity score, connectivity difference and gap report groups passed 26, 18 and 21 tests.
The harness without SWIG passed 13 tests. The placement group passed 22 tests.

All 29 native tests passed. The live case checked DRC, DSN and C++ parity on all 29 boards.
These groups had no skips.

The [new comparison](after-c10.json) uses the [item 41 results](../2026-12-17_c10-final-access/results.json).
For each board, the check compares the DSN body and session hashes with that reference.
It also checks the connection counts, vias and expansions against `pc/0027` or `krt-boards/0020`.
KiCad 10.0.9 checks each new result against the stripped board.

The default gate and the full gate passed again. The eight demos matched all eight reference sessions.
KiCad counted 2,805 of 2,835 connections with zero new DRC violations.
The `video` result kept both connections that item 41 added. It had 1,434 of 1,458 connections and 927 vias.

All 21 KRT boards matched their reference sessions.
KiCad counted 3,938 of 4,688 connections with zero new DRC violations.
The check kept all six gains from the recovery step on Glasgow, Haasoscope, OrangeCrab and `ulx3s`.

The total was 6,743 of 7,523 connections, 3,189 vias and 5,109,129,554 expansions.
Each board had the same counts as its reference. No board had a class width error.
Only `qfn_underpad_coupling` had no applicable segment. It gave two null values.

The determinism check passed again on five demos and the three synthetic rule variants.
It used two runs with 32 threads and one run with one thread.
The session hashes, expansion counts and search counts agreed in each case.

## Original comparison of the default routes

The [comparison](comparison.json) covers all eight demos and all 21 KRT boards.
Both builds use ordinary pages, the same DSN and the same project rules.
Neither build gets a plan or a scale. Each session file has the same name in a separate folder.

The sessions were identical on all 29 boards. Both builds used 5,101,172,977 expansions.
KiCad counted 6,735 of 7,523 connections. No board lost a connection.
KiCad found no new DRC violations. The class width check found no errors.

Both fields were present on every board. Only `qfn_underpad_coupling` gave two nulls. It had no track segments.

The comparison records the Git tree IDs of the tools and the Python tests before item 89.
Each board row gives the SHA-256 of the source board, the DSN, both sessions and the project files.
A missing project or custom rule file has a null hash.
The row also gives the options from the project rules.

For each pair, `tools/bench.py` runs the new build. KiCad checks the result against the board without tracks.
The reference build uses the same input. The check requires identical session bytes, counts, expansions, searches and vias.
Thus the KiCad result applies to both sessions.

The [determinism check](determinism.json) passed all eight cases with `tools/determinism.py --project-rules`.
For each board, it compares two runs with 32 threads and one run with one thread.
The session hashes and work counts must also agree with the comparison run.

The [default regression gate](regression.json) passed on five demos and three synthetic rule variants.
The variants use `tools/rule_corpus.py` on `pic_programmer`, `complex_hierarchy` and `StickHub`.
Each of the eight results met both connection floors. Each had zero new DRC violations and zero class width errors.

The full gate used `tools/ci_regression.py --baselines full` on the eight demos in the comparison.
All eight passed. KiCad counted 2,803 of 2,835 demo connections and 3,932 of 4,688 KRT connections.
The comparison is a functional check. It does not change the numbered PC or KRT records.

## KiCad checks

The incremental check moved Q1 by 3 mm on `pic_programmer`.
It restored all three open connections in 7,163 expansions. KiCad found no new DRC violation.
On `StickHub`, the refill check kept all connected GND pad pairs. KiCad found no new DRC violation.

The first live plugin test stopped during import on Windows.
The package called `HyperRouteAction().register()` outside the PCB editor.
KiCad reported `action_plugin.cpp(163): assert "PgmOrNull()" failed in register_action()`.

The external test launcher now isolates only the editor registration call during import.
It restores the method before the tests. This check excludes editor registration.
The launcher directs the demo search to the Windows installation of KiCad.

All 13 plugin tests and 17 incremental tests passed with `KR_REQUIRE_LIVE=1`.
The three live plugin tests used the real KiCad functions to load and save boards and the real router.
All 38 off-board tests and 23 graphic keepout tests also passed with the KiCad Python module.
The CTest groups for the held-out boards, placement and the harness without SWIG passed.
Both live cases for the held-out boards also passed with the KiCad Python module and `KR_REQUIRE_LIVE=1`.

All 29 tests in `python_native_roundtrip` passed without a skip at `decc798a`.
The live case checked DRC, DSN and C++ parity on all 29 boards.
These checks use the native board reader. The separate comparison above checks the two router executables.

The eight power plane tests also passed without a skip.
The invalid input test gave the expected error for `--net-current BAD`.
I used these commands with the build at `decc798a`.
The launcher set `KR_REQUIRE_LIVE=1` and checked both KiCad versions before each group.

```text
ctest --test-dir <build> -j1 --no-tests=error -V -R ^python_native_roundtrip$
ctest --test-dir <build> -j1 --no-tests=error -V -R ^python_power_planes$
```

The SHA-256 of `kr_tests.exe` was `3ab1781746da4c32a78dd4d68a73d9ccf3f563a8ff73e729fcf452cc8f1d172a`.
The SHA-256 of `hyperroute.exe` in this build was `77300c7d18d48c00daaa12d9069742b3800d9f878000505a884d896b8ae8bbfa`.

The two native via tests at `decc798a` passed 79 assertions with the router lock.
The test selection was `ctest -j1 -V -R '^(native.KiCad..via.blind/micro.*|PR..246.review.regressions..native.KiCad.*)$'`.
The KRT DRC tests passed all 10 cases. The via tests for item 16 passed all 14 cases.

The live Python groups outside CTest used the tools and tests at `677f07de`. The tree IDs are in the comparison.
For each group, the external launcher ran `tests/python/test_<name>.py -v` with the KiCad Python interpreter.
It set `KR_REQUIRE_LIVE=1` and set `KR_ROUTER` to the candidate executable.
Each group held the shared router lock until all child processes stopped.
The launcher left at least 25 seconds between groups.

The `ulx3s` DRC group passed 18 tests. The connectivity score and difference groups passed 25 and 17 tests.

The route preview and pad explanation groups used an isolated copy of `kicad-python` 0.9.3.
They passed 21 and 17 tests. The nine visual report tests passed. Two used the live DRC.
These groups had no skips.

Both live cases in `test_tools.py` passed. They checked a hollow keepout and the `ecc83-pp` demo.
The reverse path, gap report and gridless export groups passed 17, 21 and five tests.
The reverse path fixture has one deliberate DRC error. It is separate from the benchmark.

The five tiled video tests also passed. `TILED_VIDEO_DEMO` selected the installed KiCad demo.
The live case checked the synthetic boards with two, four, eight and 16 copies.
None of these groups skipped a test.

## Test selection and coverage

The first selection passed 1,016 CTest cases. It excluded nine Python groups.
It included two native via cases and the visual report, which can run KiCad outside the router lock.
I excluded those results and kept the original logs.

At `decc798a` I separated all 24 entries that can use KiCad.
I used `ctest --tests-from-file` with separate lists for the other 986 C++ cases and 29 Python groups.
All 1,015 entries passed. The separate check of the CLI, clearance, golden sessions, placement and solvers passed 4,746 assertions in 147 cases.
GCC reported `-Wstringop-overread` in the rule engine in both builds.
It also reported `-Wstringop-overflow` in the unchanged search memo tests.

The focused run included the new zone case and the golden sessions.
All 25 cases passed 343 assertions.
MSVC 19.52 accepted the seven changed C++ source and test files with `/Zs /W4 /WX`.

[Coverage](coverage.json) lists the executable lines that this change adds to the four C++ sources and the two Python tools.
GCC used `--coverage` on the four sources with the CLI, route plan and clearance tests.
The filters were `[clearance_metrics],[clearance_scale],[reverse]`.
Coverage.py 7.18.0 ran `Table` and `CopperAuditHistory` in `tests/python/test_tools.py`.
The tests reached all 133 executable lines in this check.

## Integration checks

The integration agent combined the changes for items 91, 98, 99, 100 and 173.
The revisions were `2f5a5869`, `dff95eda`, `24f80258`, `33ccaa0d` and `74e8d1ea`, in that order.
The trial passed 215 cases and four more synthetic cases with 149 assertions.
Both argument orders gave the same session and kept the protected branch and the manual layer cost.
The synthetic check returned exit code 2 because the original KiCad DRC was unavailable.

The next trial, `55b01b75828432c002e9d5017fa3056ef0146506`, used the same five items.
The revisions were `a120be67`, `189e41da`, `79b82654`, `61dab7da` and `78cb13c2`.
All 341 selected C++ cases, 135 options and four synthetic CLI cases passed.
The Windows Python run passed 35 cases and skipped one POSIX case.
The trial kept the protected wire and via with one and eight threads.
It excluded the changes to the plan and the live DRC.

## Geometry checks

The first test of a track in a window of a fixed copper zone gave two null values.
The router made the zone a fixed obstacle on its copy of the board.
The report now applies the same conversion when `--obstacle-zones` is active.
The track in the test has a 200 µm gap and a 200 µm rule. Both ratios are 1.

An independent check used 10,000 synthetic cases with `std::mt19937` and seed 99.
It compared horizontal tracks with round ends, fixed tracks and circular pads on three layers.
For each pair, it calculated the distance between the center lines and subtracted both radii.
It checked every applicable pair without a spatial index.
Both metrics agreed on all 100,563 segments and 472,900 pairs.
Of the 10,000 cases, 2,303 gave two null values and 3,400 had a tight segment.

## Replay of saved sessions

[The replay](archived-sessions.json) uses the KiCad 10.0.9 inputs and sessions from the
[open connection ledger](../2026-12-16_open-connection-ledger/README.md).
The SHA-256 of each session and each DSN body agrees with the ledger.
The DSN body excludes the first line because it contains the export path.

For each board, the check read the DSN and the session with `read_dsn` and `read_ses_file`.
It matched each wire by net and layer and each via by net and padstack.
It called `detail::clearance_metrics` on that copper with the project minimum clearance in micrometers.
The two output columns are ratios without units.

There are 28 boards with a measurable gap.
The session for `qfn_underpad_coupling` contains no tracks. Both fields are `null`.
The share is zero on `cap_chain` and `qfn_diffpair_escape`.
Session coordinates can differ from the coordinates in memory because the writer rounds them.
This replay does not establish session equality or new DRC results for the two builds.
