# Item 89 harness checks

The [results](results.json) give the commits, tool versions and coverage for the 13 changed Python modules.
The PC was in use. The tests used ordinary pages.
The tests simulated clock, power, affinity, workload and page allocation faults.
There is no speed result.

The Release build passed all 961 C++ tests.
The Python run had 490 passes and 20 skips.
The local coverage result is 90.10% for the changed modules.
CI checks the 80% limit for all tools and plugins.

## Integration checks

Two regression tests failed at `30563e55`. The IPC archive lacked the Python board reader.
The benchmark also accepted a run that stopped early.
Both tests passed after the corrections.

The same Python suites then gave 492 passes and 20 skips.
Coverage was 90.23% for the 14 changed modules.
The tests covered 458 of the 492 changed executable lines (93.09%).
For this check, use the commands below with `HEAD` in place of `34666aa5`.

I extracted the IPC files into a separate directory.
The score tool used KiCad 10.0.9 and found eight pads and four open connections on `cap_chain`.
The Python process did not import `pcbnew`.

## Live checks

KiCad 10.0.9 checked the two boards and the placement fixture.

- The [ECC83 and incremental test](../../../tests/python/test_no_swig_harness.py) blocked the editor API.
  ECC83 had 20 of 20 connections and no new DRC errors.
  The route comparison and compact score agreed with the open count.
  The PIC programmer had no open connections after the Q1 move.
- The [placement test](../../../tests/python/test_placement_eval.py) kept the bottom pour and the top keepout.
  The route was longer than the straight path through the keepout.
  KiCad found no open connections and no new errors after refill.

The [native test](../../../tests/python/test_native_roundtrip.py) also checked all 29 boards during development.
The KiCad DRC results and DSN pad and net data agreed.
That test uses the optional KiCad 10 adapter as a reference.
The test does not compare routes on the 29 boards.
The router code and the escape planner defaults did not change.

## Repeat the checks

Put `kicad-cli` on the path. Start with `KR_ROUTER` unset.
Run the commands from the project root. Set `KR_ROUTER` only for the live tests.
Use the path to your Release build.
Use the [PC protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) for a separate speed test.

```powershell
$env:PYTHONPATH = 'tools;tests\python'
python tools/hidden.py python -m coverage run --source=tools,kicad_plugin -m unittest test_tools test_paired_bench test_connectivity_score test_no_swig_harness test_placement_eval test_gap_report test_checks test_native_roundtrip.ZeroSwigTests test_native_roundtrip.OfflineSyntheticSchemaAndParityTests test_connectivity_diff test_hidden_windows test_briefs
$files = @(git diff --name-only 8f44be78 34666aa5 -- tools/ kicad_plugin/)
python tools/hidden.py python -m coverage report --precision=2 --fail-under=80 @files
$env:KR_ROUTER = (Resolve-Path build/Release/hyperroute.exe).Path
python tools/hidden.py python tests/python/test_placement_eval.py LiveKiCadPlacementEvalTests.test_live_pour_and_keepout_round_trip
python tools/hidden.py python tests/python/test_no_swig_harness.py LiveNoSwigIntegration
python tools/hidden.py python tests/python/test_native_roundtrip.py LiveCorpusAndKiCadTests
```
