# Item 98. Track cost on inner layers with copper pours

The reference commit is `8f44be78`. Use KiCad 10.0.9 and ordinary pages on Lee's PC.
The PC is in use. These checks give no speed result.

## Checks

1. Compare the default session with the reference session for each of the 8 demos and 21 KRT boards.
2. Compare the connection counts and the new DRC violations with and without `--pour-layer-cost`.
3. Keep the same input, project rules and manual layer costs for each pair.
4. Check the input for pours. If the harness removes them, identify that run as a check of the inactive option.
5. Use a separate input with pours to check that the cost changes a route.

The route share of a layer is its new track length divided by the total new track length.
The inner share includes all layers between the two outer layers. The lengths exclude vias and fixed copper.
The reference route uses the same board without the automatic cost.

## Input check on 17 December 2026

[The input data](inputs.json) give separate results for the stripped DSN and the original KiCad board.
The DSN body and session hashes agree with the [16 December ledger](../2026-12-16_open-connection-ledger/README.md) on all 29 boards.
The DSN hash omits the first line because it contains the export path.
I used `session_copper.session_items` and the session resolution to calculate the reference track lengths in millimeters.
Each total agrees with the previous KiCad length within 0.2 mm.
The `ledger_*` fields describe those previous sessions only.

The stripped DSNs have no pours. I used `pour_cover` at `fcb89a6f` with the original KiCad zones and the same board outlines.
Only two boards have an inner layer with at least 80% cover.

| Board | In1.Cu cover | In2.Cu cover |
|---|---:|---:|
| kit-dev-coldfire-xilinx_5213 | 94.03% | 95.26% |
| video | 95.60% | 93.92% |

These input checks give no result for a new route or a new DRC check.

## Synthetic checks on 17 December 2026

The [unit results](unit.json) are from `8d432a00` with MinGW GCC 16.2.0.
The file includes six different `pour_layer_cost` objects from the CLI test.
Run `kr_tests "[pour_cost],[golden]" --rng-seed 98 --success --reporter xml` to see the reports and session hashes.
All 98 assertions passed. All three golden sessions kept their hashes.

The synthetic board has one connection between two through-hole pads.
The test sets `--layer-cost outer:1.5 --layer-cost In2.Cu:2` for both routes.
Only the second route uses `--pour-layer-cost`.

| Layer | Cover | Cost after | Share before | Share after |
|---|---:|---:|---:|---:|
| F.Cu | 100% | 1.5 | 0% | 100% |
| In1.Cu | 80% | 3 | 100% | 0% |
| In2.Cu | 79.995% | 2 | 0% | 0% |
| B.Cu | 0% | 1.5 | 0% | 0% |

The verifier found no violation. The copper connected both pads.
A manual cost of 3 on `In1.Cu` gave the same session as the automatic cost.
In a separate check, an explicit cost of 1 restored the default session.
Without manual costs, both routes used the outer layer.

The 23 tests in `[pour_cost],[golden],[dru_router]` passed 350 assertions.
GCC coverage shows that these tests ran 209 of 227 changed executable lines in the four C++ source files.

The [CLI results](synthetic.json) use a separate [synthetic DSN](cost.dsn).
The reference and the modified executable wrote identical sessions with the option off.
With the option on, 1 and 8 threads gave identical sessions.
The session also stayed the same without a report.
The manual override `In1.Cu:1` restored the reference session.

The seven direct runs wrote `out.ses`.
The three runs of `tools/determinism.py` wrote `cost.ses`.
The session header includes this name. Compare hashes only within each group.
The determinism check passed with 113 expansions and one search in all three runs.

Run this command from the repository root.

```text
python tools/determinism.py --router hyperroute --threads 32 bench/sweeps/2026-12-17_item98-pour-layer-cost/cost.dsn -- --layer-cost outer:1.5 --layer-cost In2.Cu:2 --pour-layer-cost
```

## KiCad checks on 17 December 2026

The [board results](runs.json) use KiCad 10.0.9 and router commit `8d432a00`.
The reference executable uses `8f44be78`. The update to `5e76d9db` changed four documents only.
Each group used the same project rules. Each check used the same DSN within a group of three runs.

| Field | Run |
|---|---|
| `on` | `tools/bench.py` with `--pour-layer-cost`, including a KiCad import and DRC |
| `default` | The same executable without the option |
| `reference` | The reference executable without the option |
| `rules` | The default executable on a synthetic board from `tools/rule_corpus.py` |
| `ledger_*` | Comparison with the records of 16 December |

The reference, default and optional runs gave identical sessions, expansions and search counts on the five small demos.
All five inputs had no pours. KiCad found no new DRC violations.

| Board | Connections that KiCad confirmed | Expansions |
|---|---:|---:|
| ecc83-pp | 20/20 | 51,955 |
| complex_hierarchy | 112/112 | 1,029,658 |
| pic_programmer | 125/125 | 3,247,439 |
| StickHub | 222/226 | 8,840,897 |
| interf_u | 198/200 | 32,889,047 |
| Synthetic pic_programmer-rules | 125/125 | 5,326,201 |
| Synthetic complex_hierarchy-rules | 112/112 | 1,095,336 |
| Synthetic StickHub-rules | 217/226 | 7,580,273 |

`tools/ci_regression.py` passed on these eight rows.
The three synthetic rows test custom rules. They do not count as part of the 29 boards.
The `determinism` array gives the results of `tools/determinism.py --project-rules` with the option off.
Each check compares two runs with 32 threads and one run with a single thread.

The 29-board comparison and the checks with real pours remain open.
