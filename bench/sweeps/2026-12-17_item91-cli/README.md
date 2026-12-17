# Item 91. CLI and router checks

The code revision is `53bced14e6652e6e10461601377886a95fe41cb7`.
The reference revision is `8f44be781d3e04fe32ad25e6fffba49c25a7420b`.
The merge from `5e76d9db` changed four documents.
It kept the same reference code and board data.

The PC used Windows and MinGW GCC 16.2.0.

Both `kicad-cli version` and `pcbnew.GetBuildVersion()` gave 10.0.9.
The Python executable and the module came from the same KiCad installation.
Other work used the PC. These results give no speed comparison.

## Regression tests

At `ed6f5ea1`, all 966 C++ tests outside the separate live DRC check passed.
MSVC found a block depth error in the CLI parser.
The correction at `9e2bad11` uses early exits.
MSVC 19.52.37032 compiled the CLI with `/W4 /WX /permissive-`.
The same compiler checked all ten changed C++ source files with `/Zs /W4 /WX /permissive-`.

MSVC also compiled the CLI after the correction for plan replay at `53bced14`.
The 135 tests for the affected functions passed with 3171 assertions.
The option check found all 133 options in the CLI help and the README.

- The edge finger test checks the connection count, copper continuity and clearance.
  The default keeps the pad outside the set of routing targets.
  The edge option permits a short track on the same layer and net.

- The public router test puts `LOCK` in both the protected list and the reroute list.
  It checks the fixed wire and via, copper continuity, the empty removal list and the clearance result.
  The same checks apply after an empty session and after an attempt to replace the copper.

- The CLI rejects the combination of session import and net protection.
  This check also applies to a saved plan with an enabled route stage.
  The tests also check output aliases and the contents of old files after errors.

- The plane tests check the public router and the plan adapter.
  The tests for capacitor distance check the shortest class limit and the global limit for other nets.

## Coverage

The [line counts](coverage.json) cover the changes in `src` and `include` relative to the reference revision.
GCC used `-O0 --coverage -fprofile-update=atomic` for the changed C++ source files.
The test executable used these objects and the other objects from the normal build.
The run used a separate temporary directory and new counters.

```text
kr_tests "[item91],[cli],[decoupling],[incremental],[power_planes],*review regressions for planes*,*edge-connector and castellated*,[golden]"
```

All 122 cases passed with 2713 assertions.
The run covered 403 of the 411 changed lines with counters (98.05%).
The count uses the union of the lines in the JSON output from `gcov -j`.
It excludes lines without counters.

## Native board

The [JSON file](native.json) contains the four CLI reports, the board hashes and the DRC counts.
The input was the `native_board` fixture from `tests/test_cli.cpp`.
An extra CRLF follows the last newline of this fixture.
The empty version 1 cache contained `{"schema_version":1,"entries":{}}`.

```text
hyperroute --input bank.kicad_pcb --pin-swap U1:3,4 --output swap.kicad_pcb --report swap.json
hyperroute --input bank.kicad_pcb --tune-diff-pair DP --output tune.kicad_pcb --report tune.json
hyperroute --input bank.kicad_pcb --part-data cache.json --report lookup.json
hyperroute --input bank.kicad_pcb --infer-currents --report infer.json
```

The two legs of the pair had the same length. The tuner kept the original bytes.
The pin swap removed one crossover between the two connections.
KiCad 10.0.9 found zero errors and the same two open connections on all three boards.
The DRC command used `--severity-error --format json`.

The lookup returned two missing keys. The current report gives estimates.

## Live checks

The three cases with the tags `[via_spans][kicad_pcb]` passed with 140 assertions.
The Python test `test_plan_limits_one_rail_per_layer_after_refill` passed with `KR_REQUIRE_LIVE=1`.
The plan specified one rail per layer.
KiCad refilled the two planes on the four-layer board.
It found no DRC errors or open connections.

## Default routing

The [eight session records](sessions.json) use ordinary pages on the PC in use.
The executable SHA-256 is `b622ba54d66e90df1b1614a21edec50ba7b1969d5b586fee60e3c1bb776ba2ac`.
The record gives the number of workers for each board.
The small regression gate passed with zero new KiCad DRC violations.

| Board | Connections per KiCad |
| --- | ---: |
| ecc83-pp | 20/20 |
| complex_hierarchy | 112/112 |
| pic_programmer | 125/125 |
| StickHub | 222/226 |
| interf_u | 198/200 |
| pic_programmer-rules (synthetic) | 125/125 |
| complex_hierarchy-rules (synthetic) | 112/112 |
| StickHub-rules (synthetic) | 217/226 |

The five demos came from the KiCad installation.
`tools/rule_corpus.py` made the last three boards from those demos with its default rules.
`tools/bench.py` ran each board with the project rules.
`tools/ci_regression.py` checked the combined JSON results.
The DRC counts include the violations in the input files.

## Incremental routing

The [movement record](incremental.json) gives the results from `tools/incremental_check.py`.
On pic_programmer, Q1 moved 3 mm in the positive Y direction.
The move opened three connections. The router kept 39 connections and restored all three.
KiCad found no new violations. The other nets kept the same session data.
