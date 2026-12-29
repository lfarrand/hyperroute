# Item 236. Local blockers at 13 pads

The router connected 0 of the 13 pads. The kill criterion applies because fewer than 5 pads connected.
Item 236 is done with `--local-blocker-repair` off by default.

## Train 24 check on 28 December 2026

The base was `ec8eef28b48055fbd795a6c3ec07cb67cabd82e4`.
The repair build was `5fa9bdd3d5e8162ce077d3e8f5a722f1b95777cb`.
Both builds used GCC 13.4.0, `-O3 -Werror -ffp-contract=off` and ordinary pages on `ub-1`.
The check used KiCad 10.0.9 with its `pcbnew` module. It makes no speed claim.

The guard held the functional and train locks and one job slot.
It checked for other routers before and after each run.
We discarded the first OrangeCrab control because another router started during that run.
The new control passed the guard.

### Method

1. Select the rows with `tested > 0` and `tested == blocked` in the [Item 127 list](../2026-12-19_item127-pad-access/interference.csv).
2. For each board, use the pad names in file order.
3. For each net in `hits`, add `--local-blocker-repair PAD=NET` to the repair command only.
4. Use the same DSN file and project rules for all runs of a board.
5. Run both builds with four threads and the option off.
6. Compare the session bytes, routed counts, searches and expansions.
7. On each target board, run the repair command twice with four threads and once with one thread.
8. Compare the three sessions, work counts and pad reports.
9. Import one session per build and option into the stripped board.
10. Compare the DRC violations with those of the stripped board.
11. Use the KiCad connectivity graph to compare pad UUIDs in each group on the three target boards.

A pad group contains all pads that share a copper path. One group means that the net is complete.
The [Train 24 tree results](train24-trees.json) give the group counts for each target and blocker.
The group hashes cover the sorted pad UUIDs in each group, by net.
The `binary` and `flags` fields give the SHA-256 hashes of the executable and its Ninja build file.

KiCad found the same pad groups on all 599 nets. Each repair session matched its default session byte for byte.
The two thread counts gave the same pad reports, searches and expansions.

### Results for each pad

The router tried each blocker separately and then all blockers together.
The two boxes gave 26 trials on OrangeCrab and 6 on RP2350.
The router restored the original copper after all 32 trials.
Nine target nets stayed open. One blocker failed to reconnect. Three blockers had no movable copper.

| Board | Pad | Target net | Blockers from Item 127 | Result |
| --- | --- | --- | --- | --- |
| OrangeCrab | U3-B15 | RAM_UDQS+ | ECP5_VREF | The search found no complete path for the target. |
| OrangeCrab | U3-A17 | RAM_D6 | P1.35V, RAM_UDQS- | The search found no complete path for the target. |
| OrangeCrab | U3-B4 | ECP5_VREF | P1.35V | No path joined all 8 groups. U4-M8 and U3-H15 had no bare-board path. |
| OrangeCrab | U3-A15 | RAM_D4 | ECP5_VREF, RAM_UDQS- | The search found no complete path for the target. |
| OrangeCrab | U3-B13 | RAM_D5 | ECP5_VREF | The target connected in a trial. The blocker still had 8 groups after rollback. |
| OrangeCrab | U3-A6 | RAM_BA2 | P1.35V, RAM_A10 | The search found no complete path for the target. |
| OrangeCrab | U3-B6 | RAM_A12 | P1.35V | The target stayed open at U3-B6 and RN1-8. |
| OrangeCrab | U3-D2 | RAM_A1 | RAM_A2 | The blocker had no track or via to move. |
| RP2350 | U2-F7 | +3V3 | GND | U2-B2 and U2-B6 had no legal grid terminal. |
| RP2350 | U2-A6 | GND | +3V3 | No grid path left U2-A6. Three other pads had no legal terminal. |
| RP2350 | U2-G6 | Net-(U2-GPIOR_35_CSO) | /T8F49I2X/PIN.10 | The target search found no path. It used zero expansions. |
| ULX3S | U8-5 | GP17 | GN17 | The blocker had no track or via to move. |
| ULX3S | U8-19 | ADC_SCLK | ADC_CSn | The blocker had no track or via to move. |

Item 127 checked short exits on an earlier session. An exit alone does not prove that a full path exists.
The default sessions in this check had no track or via for `RAM_A2`, `GN17` or `ADC_CSn`.
The result applies to these inputs and search limits.

### Default routes on 29 boards

The [Train 24 board results](train24-boards.csv) give the DSN and session hashes for the default runs.
Both builds produced identical session bytes, search counts and expansion counts on each board.
The `connections_routed`, `searches`, `expansions` and `workers` columns apply to both builds.
KiCad found no new DRC violations and no lost connections.

| Suite | Boards | KiCad connections on each build |
| --- | ---: | ---: |
| KiCad demos | 8 | 2,805 of 2,835 |
| KRT | 21 | 3,924 of 4,688 |

Both builds passed the default and full regression checks.
The three synthetic rule cases kept 454 of 463 connections. The table excludes these cases.
The repair option added 475,818 expansions on OrangeCrab. It added none on RP2350 or ULX3S.

### Tests on Train 24

The six Item 236 cases passed with GCC 13, GCC 15, MSVC and Clang 21.
The tests cover pad priority, fixed copper, rollback, route stages, CLI reports and GUI option order.
They use `verify_routes()` for clearance and `krtest::copper_connected()` for the trees.
Clang covered 180 of 186 changed production lines (96.8%) across 23 cases.

## Earlier check on 26 December 2026

The base was `8df7a18c`. The router was `f625dec5328faef4201d26370c16971acc138407`.
The measurements below apply to that router only.
The PC was in use. These results make no speed claim.

The [earlier tree results](trees.json) and [earlier board results](boards.csv) apply to that build.
The pad results above also match that check.
The 8 demos kept 2,805 of 2,835 connections.
The 21 KRT boards kept 3,924 of 4,688 connections.
No board lost a connection or gained a DRC violation.
The references were `pc/0037` and `krt-boards/0031`.

Only the three boards in the table had repair requests. Each other board used the default routing options.
One thread and four threads gave identical session bytes, search counts and expansion counts for each board.
OrangeCrab used 475,818 extra expansions for repair. The expansion counts on the other boards did not change.

### Earlier tests

The synthetic boards include a blocker with a second path and a blocker with an isolated third pad.
The tests check clearance and use `copper_connected()` to check the trees.
They also compare the grid state, wires, vias and session bytes after a failed trial.
GCC 13 coverage data for the four Item 236 cases and the CLI cancellation case showed 164 of 167 changed executable lines (98.2%).
