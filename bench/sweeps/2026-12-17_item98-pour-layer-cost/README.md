# Item 98. Track cost on inner layers with copper pours

The reference commit is `8f44be78`. Use KiCad 10.0.9 and ordinary pages on Lee's PC.
The PC is in use. These checks give no speed result.

The [latest comparison](#checks-after-the-c10-update) uses `2b7a1377` as its reference.
The first comparison below gives the original results before C10.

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

I built the production executable again at `c3d038ab` after the merge of `9ef908fa`.
The SHA-256 values match after exclusion of the Windows executable timestamp and checksum.
Every section matches byte for byte. The `merge_build` object gives both hashes for this check.

The next merge added the item 96 solver and placement changes from `f76b85bc`.
I made a separate build at `88c935a8`. All 77 selected tests passed 3,242 assertions.
These tests include the solver, placement, DRU engine, pour cover and golden sessions.
The `merge96_build` object gives the hashes and test selection. The board comparisons kept their original executables.

Each group used the same project rules. Each check used the same DSN within a group of three runs.

| Field | Run |
|---|---|
| `on` | `tools/bench.py` with `--pour-layer-cost`, including a KiCad import and DRC |
| `default` | The same executable without the option |
| `reference` | The reference executable without the option |
| `rules` | The default executable on a synthetic board from `tools/rule_corpus.py` |
| `basekeep` | `tools/bench.py --keep-pours` without the automatic cost |
| `optkeep` | The same input with the automatic cost |
| `ledger_*` | Comparison with the records of 16 December |

To repeat the check with pours, use the KiCad Python interpreter.
Replace `BOARD` with the path to the original demo board. Replace `ROUTER` with the path to the executable.
Use a separate pair of directories for each board.

```text
python tools/bench.py --router ROUTER --out basekeep --json before.json BOARD --keep-pours
python tools/bench.py --router ROUTER --out optkeep --json after.json BOARD --keep-pours -- --pour-layer-cost
```

The `session_mm` fields give an independent check of the shares.
I read each session with `session_copper.session_items` and added the lengths of consecutive wire segments on each layer.
I used the unit and resolution in each session to convert these lengths to millimeters.
Divide each layer length by the sum of all layer lengths. Compare the result with the share for that layer in the report.
The router measures the track lengths before it rounds coordinates for the session.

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
Each check compares two runs with 32 threads and one run with a single thread. All eight checks passed.

## Standard benchmark

The harness removed the pours from all 29 boards. The option selected no layers.
Every DSN body and session had the same SHA-256 value as in the ledger for 16 December.
KiCad confirmed the same connection count on each board. No board had a new DRC violation or a class width error.

| Suite | Boards | Connections that KiCad confirmed | New DRC violations |
|---|---:|---:|---:|
| Demos | 8 | 2,803/2,835 | 0 |
| KRT | 21 | 3,932/4,688 | 0 |
| Total | 29 | 6,735/7,523 | 0 |

The local check with `tools/ci_regression.py --baselines full` passed for all eight demos with the option on.
I also ran the reference and default executables on all 29 of the same DSNs.
For every board, the three sessions matched byte for byte. The expansion counts and search counts also matched.

## Coldfire with pours

This case keeps the pours on `kit-dev-coldfire-xilinx_5213`.
Both runs used the same DSN body and left `GND` and `+3.3V` to the pours.
The router reported 478 of 478 connections in both runs.

KiCad checked the board after a refill. It found 25 open connections before the change and 9 after it.
All opens were on the two nets left to the pours.
Neither run added a DRC violation.

| Measure | Cost off | Cost on |
|---|---:|---:|
| Connections that the router reported | 478/478 | 478/478 |
| Connections that KiCad confirmed | 453/478 | 469/478 |
| Open on the two power nets in the router report | 0 | 0 |
| Open on GND in KiCad | 9 | 5 |
| Open on +3.3V in KiCad | 16 | 4 |
| Inner share | 42.36% | 6.29% |
| New track length on inner layers | 3,045.59 mm | 438.99 mm |
| Vias | 446 | 488 |

| Layer | Cover | Cost after | Share before | Share after |
|---|---:|---:|---:|---:|
| Top_layer | 0% | 1 | 37.83% | 49.25% |
| In1.Cu | 94.03% | 3 | 22.36% | 3.19% |
| In2.Cu | 95.26% | 3 | 20.00% | 3.10% |
| B.Cu | 98.25% | 1 | 19.81% | 44.45% |

I also calculated the track lengths from both sessions.
Each layer share agrees with the report within 0.01 percentage point.
The standard benchmark removes the pours. It has 534 connections and uses a different input.

## Video with pours

Both runs used the same DSN body and left `GND` and `+5V` to the pours.
KiCad checked each board after a refill. Neither run added a DRC violation.

| Measure | Cost off | Cost on |
|---|---:|---:|
| Connections that the router reported | 1,328/1,345 | 1,340/1,345 |
| Connections that KiCad confirmed | 1,203/1,345 | 1,327/1,345 |
| Open on GND in the router report | 0 | 0 |
| Open on +5V in the router report | 5 | 4 |
| Open on GND in KiCad | 67 | 10 |
| Open on +5V in KiCad | 63 | 7 |
| Open on signal nets in both checks | 12 | 1 |
| Inner share | 48.74% | 10.90% |
| New track length on inner layers | 15,043.86 mm | 3,354.04 mm |
| Vias | 1,068 | 1,447 |

| Layer | Cover | Cost after | Share before | Share after |
|---|---:|---:|---:|---:|
| top_copper | 0% | 1 | 27.27% | 42.20% |
| In1.Cu | 95.60% | 3 | 25.07% | 5.58% |
| In2.Cu | 93.92% | 3 | 23.67% | 5.31% |
| B.Cu | 0% | 1 | 23.99% | 46.90% |

The harness passes `--skip-net` for each power net with a pour.
For these nets, `GridRouter::route_fanout` counts a path to a via site inside the input pour outline.
KiCad checks the actual copper after a refill. Use the KiCad result for board connectivity.

Before the change, KiCad found 130 open power connections. The router reported 5.
After the change, KiCad found 17. The router reported 4.
The cause of each open power connection still needs review.

KiCad confirmed 124 additional connections. The net gain was 113 power connections and 11 signal connections.

- **Power nets.** The number of open connections fell by 113 after the refill.
- **Signal connections made.** The router closed all 12 previous open connections on 11 signal nets.
  Two were on `/PTBE-1`.
- **Signal connection lost.** KiCad found one new open connection on `/X_IRQ` at pad 11 of U24.
  The other end was a track on `top_copper`.
  The router reported that other tracks left no space at `U24-11`.
  This result does not prove that a physical obstruction prevents a route.

The `open_signal_items` arrays give the KiCad descriptions and positions for both runs.
The `router_unrouted_details` arrays give each net, the number of missing connections and the cause that the router reported.

Each layer share agrees with the session lengths within 0.01 percentage point.
The standard benchmark removes the pours. It has 1,458 connections and uses a different input.

### Power connections on video

The [KiCad endpoints](video-power.jsonl) include all 130 open power connections with the option off and all 17 with it on.
Each line keeps the original pair of items. The `index` starts at zero in the KiCad `unconnected_items` array.
The coordinates are in millimeters.

With the option on, KiCad found 13 more open power connections than the router.
Two of the ten GND entries have the same zone UUID at both ends.
Entries 10 and 11 also have the same coordinates on `In1.Cu`. Both count in the KiCad total.

Each of the four +5V pads in the router report occurs in one KiCad entry.
These pads are `L2-1`, `U22-12`, `U22-89` and `U24-60`.
The other three +5V entries have these endpoints.

| Index | First endpoint | Second endpoint |
|---|---|---|
| 1 | U11-91 | C25-1 |
| 2 | C26-1 | Via |
| 3 | U24-38 | Via |

With the option off, KiCad found 125 more open power connections than the router.
KiCad lists `U23-92` twice and does not list `C24-1` as an endpoint. The router lists each pad once.
An open connection can end at a different point on the same copper.
The endpoint lists alone do not show the cause of the differences.

## Tests before the item 89, 90 and 41 updates

The [test results](tests.json) give the C++ test groups, the Python suite counts and the checks with KiCad Python.
The [file hashes](original.json) identify the boards, sessions, reports and input files for the original runs.
The `checkout` field gives the commit at the start of each group. All groups used the same Python test files.
The executables kept their original build commits.

The CTest build uses Python 3.15. This interpreter cannot import `pcbnew`.

The native board test, the harness without SWIG and the placement tests ran without skips.
The native test checked the DRC and the DSN on all 29 boards.
The eight power plane tests also ran without skips.
Each group used an exclusive lock and checked the CLI and the KiCad Python module for version 10.0.9.

Windows denied replacement of a temporary file in `python_tools` on the first attempt.
The same suite passed in a separate temporary directory. Seven of 253 tests skipped.

I excluded the first group of 34 Python suites. It ran outside the lock.
The visual report test can start KiCad DRC even when the interpreter cannot import `pcbnew`.
All 34 suites passed on repeat under the lock. All 51 Python suites passed with 996 tests run and 86 skips.
The `run` counts exclude skips.

I also ran 158 tests with KiCad Python and the full path to the router in `KR_ROUTER`. All passed without skips.
The two tests from `test_tools.py` checked the hollow keepout and the export and routing of the ecc83 demo.
For the other files, I used `python tests/python/test_NAME.py -v`.

The route preview and pad checks used the isolated IPC package with `KR_REQUIRE_LIVE=1`.
These results overlap the CTest cases. They do not cover every skip.
The plugin and incremental tests that need the Linux demo paths still need a check on Linux.

The synthetic check at `88c935a8` gave the same session hashes, report fields and expansion counts as the first check.
The determinism check also passed.

## Checks after the C10 update

I merged `main` at `2b7a1377`. This update includes the Python harness, native copper arcs and recovery after via removal.
The [new checks](c10.json) use a separate Release build at `74ff21a5` with KiCad 10.0.9.
The PC is in use. The checks use ordinary pages and give no speed result.

The [C10 results](../2026-12-17_c10-final-access/results.json) supply the new reference for all 29 boards.
The DSN body hashes match the first set. The reference sessions changed on five boards.
The expansion counts changed on ten boards.
Use `pc/0027` and `krt-boards/0020` for this comparison only.

All 57 selected C++ tests passed 31,612 assertions.
These tests include the native arcs, DRU, pour costs, golden sessions and recovery after via removal.
The synthetic sessions, report fields and expansion counts match the first check. The determinism check passed.

The ten Python CTest suites ran 458 tests and skipped 16. These include the native check of all 29 boards.
The four additional groups with KiCad Python ran 67 tests without skips.
They covered the two live cases in `test_tools.py`, the connectivity scores, the comparison of scores and the gap report.
The local regression check passed on the five small demos and three synthetic rule variants.

The [test groups](c10-groups.jsonl) give the commit and log hash for each group.
All commits have the same source, headers, tools and tests as `74ff21a5`.
The `on` runs use `tools/bench.py` with `--pour-layer-cost`. The `default` runs use the same DSNs without that option.

All 29 DSN bodies and sessions match the C10 reference hashes.
For each board, the default session matches the `on` session.
The three sets also have the same expansion counts and via counts.
All ten cases with recovery after via removal match the C10 search counts and expansion counts for that phase.

| Suite | Connections that KiCad confirmed | Vias | Expansions | New DRC violations |
|---|---:|---:|---:|---:|
| 8 demos | 2,805/2,835 | 1,465 | 1,305,287,321 | 0 |
| 21 KRT boards | 3,938/4,688 | 1,724 | 3,803,842,233 | 0 |

No board lost a connection or had a class width error.
The local full check passed against the new demo limits. The eight checks with `tools/determinism.py` also passed.
The eight additional connections since the first test came from C10. The standard harness removes the pours.

### Separate checks with pours after C10

I repeated the four runs with `--keep-pours`. The DSN bodies match the earlier inputs.
KiCad 10.0.9 checked each board after a refill. No run added a DRC violation.
The [list of open connections](c10-opens.jsonl) keeps all 193 pairs of endpoints from these four runs.
Each index starts at zero in the KiCad report for that run.

Both coldfire sessions match the first comparison byte for byte.
KiCad confirmed 453 of 478 connections before the cost change and 469 after it.
The inner share fell from 42.36% to 6.29%. The via count rose from 446 to 488.
The router reported 478 connections in each run. All 25 and 9 open connections in KiCad were on power nets.

The video control changed. C10 used 32 searches and 1,278,632 expansions after via removal.
The control now closes `/TVG7`. The session with the option on still matches the first test byte for byte.

| Measure on video | Cost off | Cost on |
|---|---:|---:|
| Connections that KiCad confirmed | 1,204/1,345 | 1,327/1,345 |
| Connections that the router reported | 1,329/1,345 | 1,340/1,345 |
| Open on GND in KiCad | 67 | 10 |
| Open on GND in the router report | 0 | 0 |
| Open on +5V in KiCad | 63 | 7 |
| Open on +5V in the router report | 5 | 4 |
| Open on signal nets in both checks | 11 | 1 |
| Inner share | 48.76% | 10.90% |
| Vias | 1,070 | 1,447 |

| Layer on video | Cover | Cost after | Share before | Share after |
|---|---:|---:|---:|---:|
| top_copper | 0% | 1 | 27.25% | 42.20% |
| In1.Cu | 95.60% | 3 | 25.04% | 5.58% |
| In2.Cu | 93.92% | 3 | 23.72% | 5.31% |
| B.Cu | 0% | 1 | 24.00% | 46.90% |

The layer shares on both boards agree with the session lengths within 0.01 percentage point.
The router adds the inner track lengths before it rounds the coordinates for the session.

KiCad confirmed 123 more connections on video. The gain includes 113 power connections and a net gain of 10 signal connections.
The option closed all 11 signal opens on 10 nets. One new open appeared on `/X_IRQ` at U24-11.
The router reported no space at this pad. The physical cause remains open.

With the option off, KiCad found 125 more open power connections than the router.
With the option on, KiCad found 13 more.
Only entry 11 has the same zone UUID at both ends in the new video run with the option on.
The original run has two such entries. Both reports have ten open GND connections.

The three additional +5V entries still start at U11-91, C26-1 and U24-38.
The first two end at C25-1 and a via. The third now ends at a track on `top_copper`.
The track ends at the via position from the original report, (147.6829, 112.1229) mm.

The endpoint descriptions can change between imports of the same session.
Use the KiCad counts for connectivity. The power net differences still need review.
