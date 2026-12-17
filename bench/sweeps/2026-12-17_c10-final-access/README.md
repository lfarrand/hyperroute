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

## All 29 boards

KiCad 10.0.9 found no new DRC violations. No net lost a connection.
The verifier removed no nets. The router finished each board within its limit.
Compared with `pc/0026` and `krt-boards/0019`, the router gained eight connections with 17 more vias and 7,956,577 more expansions.

| Record | Connections | Open | Vias | Expansions | Extra expansions |
|---|---:|---:|---:|---:|---:|
| [pc/0027](../../history/pc/0027_2026-12-17_pr-274-step-c10-pad-access-after-via-removal-on-windows_35664b4.json) | 2,805/2,835 | 30 | 1,465 | 1,305,287,321 | 3,481,423 |
| [krt-boards/0020](../../history/krt-boards/0020_2026-12-17_pr-274-step-c10-pad-access-after-via-removal-on-krt-boards_35664b4.json) | 3,938/4,688 | 750 | 1,724 | 3,803,842,233 | 4,475,154 |

The table below shows the changes from the [KRT ledger](../2026-12-16_open-connection-ledger/ledger_krt.csv).
Each net gained one connection by the KiCad count.

| Board | Before | After | Net | Extra vias |
|---|---:|---:|---|---:|
| `glasgow_revC` | 742/811 | 743/811 | `/IO_Banks/VIOB` | 1 |
| `haasoscope_pro_max_test` | 334/544 | 336/544 | `/fpga_adc/lvds_rx_top_clkin1_P`, `/fpga_adc/lvds_rx1_2_P` | 4 |
| `orangecrab_ext_pll` | 547/735 | 548/735 | `/sheetIO/_USB_D_N` | 3 |
| `ulx3s` | 689/827 | 691/827 | `AUDIO_V3`, `GPDI_SDA` | 5 |

Item 172 still applies to Glasgow. The router counts 812 of 879 connections and 67 open connections.
KiCad counts 68 open connections. The difference was also one connection before this change.

The four `fb_t2q_*` boards and `rp2350_fpga_eensy_prePlane` used more expansions with identical sessions.
The other 19 boards had identical sessions and expansion counts.
[results.json](results.json) gives the worker count, phase counts, open connections by net and SHA-256 hashes for each board.
The session hash covers the full file. The DSN hash excludes the first line with the path.
All 29 DSN hashes match PR #263.

## Build and measurement conditions

The tests used `35664b4a9515fdb42ba31554af557f43c885380e` from base `8f44be78`.
The Release build used AMD Clang 24.0.0git (`522f87a2`) with `-O3 -DNDEBUG -ffp-contract=off`.
The separate `video` run used the same executable as both suites.
The executable had SHA-256 `2853b757c03907a30f0ef15d36d682ef0f211a943da8db822e5e1f505299a6c7`.

After the update to main `9ef908fa`, I compared the executable from `81777020` with the test executable.
The new executable had SHA-256 `11c3de0ad7f2a1538be2dbc9490d518d1c552feca08790fe65378bcf31c6a88c`.
All bytes matched after I excluded the PE timestamp and checksum fields.

The Windows 11 Pro PC was in use with the High performance power plan.
The AMD Ryzen 9 9950X3D2 has 16 cores and 32 threads.
The router used ordinary pages and the default thread count.
I ran HyperRoute on one board at a time in small groups from each suite.
I used `tools/bench.py --merge` to combine the groups.
These results give no comparison of speeds or other routers.

## Synthetic regression

The test in [test_endgame_budget.cpp](../../../tests/test_endgame_budget.cpp) uses a synthetic board with two layers.
Net A crosses a wall on the front layer with two vias and a track on the back layer.
This track blocks the only channel for net B.
Via reduction gives net A a longer path on the front layer.

With no reserve or a reserve of one expansion, net B stays open.
With the test reserve of 100,000 expansions, one search connects net B.
The test checks clearance, copper connectivity and the two checkpoints before and after the search.
It compares the sessions and expansion counts at one thread without diagnostics and four threads with diagnostics.

## Local checks

[checks.json](checks.json) gives the session hashes and the results of the two incremental checks.
The regression check used five small demos and three synthetic variants with custom rules.
For each input, two runs with 32 threads and one with one thread gave the same session, expansion count and search count.

The full demo check used all eight boards at the default settings.
The `coldfire` result also met the planner limits.
The incremental checks moved Q1 by 3 mm on `pic_programmer` and C105 by −1.5 mm on `coldfire`.
Both boards kept all connections after the new route. KiCad found no new violations.

## Replay

Use the Release build at `35664b4a` with KiCad 10.0.9 and its demos.
Run each command from the repository root.
Use the Python interpreter that can import `pcbnew`.
Set `BUILD` to the build directory outside the repository.
Set `DEMO` to the KiCad demos directory.
Use the gate scripts from this PR with the new `video` limits.

```sh
kicad-cli version
python -c "import pcbnew; print(pcbnew.GetBuildVersion())"
"$BUILD/tests/kr_tests" "[post_via]"
python tools/bench.py --router "$BUILD/hyperroute" --demos --route-timeout 3600 --out demos --json demos.json
python tools/bench.py --router "$BUILD/hyperroute" --boards bench/corpus/krt --route-timeout 3600 --out krt --json krt.json
python tools/ci_regression.py --baselines full demos.json
python tools/ci_regression.py --baselines escape-planner demos.json
```

For the small regression and determinism checks, add the three synthetic boards.

```sh
python tools/rule_corpus.py rules "$DEMO/pic_programmer/pic_programmer.kicad_pcb" \
  "$DEMO/complex_hierarchy/complex_hierarchy.kicad_pcb" "$DEMO/stickhub/StickHub.kicad_pcb"
python tools/bench.py --router "$BUILD/hyperroute" --route-timeout 1200 --out gate --json rules.json rules/*.kicad_pcb
python tools/bench.py --merge demos.json rules.json --json gate.json
python tools/ci_regression.py gate.json
python tools/determinism.py --router "$BUILD/hyperroute" --project-rules --timeout 1200 \
  demos/ecc83-pp.dsn demos/complex_hierarchy.dsn demos/pic_programmer.dsn demos/StickHub.dsn demos/interf_u.dsn gate/*.dsn
```

Use the routed demos for the two incremental checks.

```sh
python tools/incremental_check.py --router "$BUILD/hyperroute" --part Q1 --dy 3 --max-seconds 10 \
  --routed demos/pic_programmer.routed.kicad_pcb --out incr-pic "$DEMO/pic_programmer/pic_programmer.kicad_pcb"
python tools/incremental_check.py --router "$BUILD/hyperroute" --part C105 --dy -1.5 --max-seconds 10 \
  --routed demos/kit-dev-coldfire-xilinx_5213.routed.kicad_pcb --out incr-coldfire \
  "$DEMO/kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213.kicad_pcb"
```

For the previous result, repeat the demo run with a build of `8f44be78` in a separate directory.
Compare the two `video.routed.drc.json` reports and the `video.ses` files.
The [previous sweep](../2026-12-16_open-connection-ledger/bench_demos.json) includes a diagnostic search.
Subtract the expansions in the `explain` phase for a comparison with the default run.
