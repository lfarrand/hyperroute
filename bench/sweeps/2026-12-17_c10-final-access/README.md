# Item 41, Step C10 — access after via reduction

The [demo ledger](../2026-12-16_open-connection-ledger/README.md#the-32-open-demo-connections)
shows 25 open connections in the `fine-pitch` group.
Three more fine-pitch pads have no reported blocker.
The diagnostic search found a path for all 28 pads with permission to cross other nets.
These results do not show a physical barrier.

The [phase report](../2026-12-16_open-connection-ledger/bench_demos.json)
shows the order of work on `video`. Repair had no remaining budget.
The last search for missing connections used 7,772,038 expansions **before** via reduction.
The router then removed 14 vias in pairs and 106 more vias on 41 nets.
The `pull-tight` phase changed 1,187 wires.
The diagnostic search used the new copper.

Rows 13, 14 and 32 in the ledger have no reported blocker.
Row 18 (`/TVG1` at U10-73) shows `+5V` as a blocker.
A second run from the saved session closed rows 13, 18 and 32 together.
It did not move `+5V`. A separate run closed row 14.

## Result on video

At the default settings, KiCad 10.0.9 counted **1,434 of 1,458 connections**.
The previous count was 1,432. No net lost a connection.
KiCad found no new DRC violations. The router used 927 vias, up from 923.

Both gains belong to the largest group in the ledger, `fine-pitch`.
The diagnostic search in #263 found a path across `+5V` for each pad.
The new search found a different path after via reduction.

| Ledger row | Net | Pad | Pitch | Gap | Required space between pads | Vias on net before | Vias on net after |
|---:|---|---|---:|---:|---:|---:|---:|
| 18 | `/TVG1` | U10-73 | 650 µm | 250 µm | 600 µm | 2 | 5 |
| 23 | `/CLKCDA` | U22-79 | 500 µm | 200 µm | 600 µm | 9 | 10 |

The gap measures the space between adjacent pads. It does not show all possible exits.
The recovery search kept all other nets in place.
The subsequent `pull-tight` phase gave different wire paths on `+5V`, `/TVG4`, `/TVG5`, `/TVR0` and `/TVR3`.
The via counts on these five nets did not change.

The new phase made 70 searches and used 3,481,423 expansions.
This includes 186,396 coarse expansions. Total work increased from 999,749,470 to 1,003,230,893 expansions (+0.35%).
The router did not increase the reserve from item 39.
The three paths with no reported blocker in rows 13, 14 and 32 remain open.

[video.json](video.json) gives the two session hashes, the search counts and the changes to each recovered net.
The [session reader](../../../tools/session_copper.py) gives the wires and vias in session units (0.1 µm).
A new junction can divide one wire into two segments.
The report includes the old wire in `removed` and the new wire in `added`.

## Remaining demo connections

[demo_pads.csv](demo_pads.csv) gives the status of each original row.
The `row` number identifies the row in the [table](../2026-12-16_open-connection-ledger/README.md#the-32-open-demo-connections).
The board and `n` identify the [original record](../2026-12-16_open-connection-ledger/ledger_demos.csv).
Each open row matches one KiCad `unconnected_items` pair and a pad in the router report.
The match uses the board, net and pad. KiCad can change the other endpoint after import.

| Board | Fine pitch | Congestion | No reported blocker | Total open |
|---|---:|---:|---:|---:|
| StickHub | 3 | 1 | 0 | 4 |
| interf_u | 0 | 2 | 0 | 2 |
| video | 20 | 1 | 3 | 24 |
| Total | 23 | 4 | 3 | 30 |

These groups come from the original ledger. They do not prove that the remaining pads have no legal route.
Step C10 still needs a fix or physical evidence for each of the 30 connections.
Step C11 stays open.

## Synthetic regression

The test in [test_endgame_budget.cpp](../../../tests/test_endgame_budget.cpp) uses a synthetic board with two layers.
Net A crosses a wall on the front layer with two vias and a track on the back layer.
This track blocks the only channel for net B.
Via reduction gives net A a longer path on the front layer.

With no reserve or a reserve of one expansion, net B stays open.
With the test reserve of 100,000 expansions, one search connects net B.
The test checks clearance, copper connectivity and the two checkpoints before and after the search.
It compares the sessions and expansion counts at one thread without diagnostics and four threads with diagnostics.

## Replay

Use the Release build at `35664b4a` with KiCad 10.0.9 and its demos.
Run each command from the repository root.
Use the Python interpreter that can import `pcbnew`.
Set `BUILD` to the build directory outside the repository.

```sh
"$BUILD/tests/kr_tests" "[post_via]"
python tools/bench.py --router "$BUILD/hyperroute" --demos --route-timeout 3600 --out demos --json demos.json
python tools/bench.py --router "$BUILD/hyperroute" --boards bench/corpus/krt --route-timeout 3600 --out krt --json krt.json
python tools/ci_regression.py --baselines full demos.json
```

For the previous result, repeat the demo run with a build of `8f44be78` in a separate directory.
Compare the two `video.routed.drc.json` reports and the `video.ses` files.
The [previous sweep](../2026-12-16_open-connection-ledger/bench_demos.json) includes a diagnostic search.
Subtract the expansions in the `explain` phase for a comparison with the default run.
