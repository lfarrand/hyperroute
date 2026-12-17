# Item 94. Escape corridors on fine-pitch BGAs

## OrangeCrab before the change

The [open connection ledger](../2026-12-16_open-connection-ledger/screens_krt.json)
gives two results for `orangecrab_ext_pll` on KiCad 10.0.9.

| Option | Routed of 735 | Boxed in | Fine pitch | Congestion | Other opens | Vias | Expansions | New DRC |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Default | 547 | 102 | 75 | 11 | 0 | 143 | 277783016 | 0 |
| `--escape-lanes` | 494 | 154 | 79 | 4 | 4 | 95 | 213539193 | 0 |

For each net, subtract the default open count from the open count with lanes.
Add the positive and negative differences separately.

Some nets lost a total of 62 connections. Other nets gained 9.
The largest loss was on `/sheetHyperRAM/RAM_VDD`, from 3 opens to 15.

The [net table](orangecrab-net-deltas.csv) lists all 42 nets with a change.
To check the last column, read the pads in the [source board](../../corpus/krt/orangecrab_ext_pll.kicad_pcb).
For each net, list the references of the BGA and CSP parts with a pad on that net.
An empty cell means that no such part has a pad on that net.

U1, U2 and U7 have a pitch of 0.4 mm. U3 has a pitch of 0.5 mm.
U4 has a pitch of 0.8 mm.

The three rows with only U4 lost 16 connections.
Ten nets have no pad on these arrays. They lost 13 connections and gained 2.
The counts alone do not identify which reservations caused the losses.

The [C12 check](../2026-12-16_phase-p-c12-m2-qualification/README.md)
used `--prune-unroutable` separately. Its solo probe marked 34 nets.
KiCad gave 539 of 735 connections, a loss of 8 with zero new DRC violations.

These 34 nets can still have conflicts. The default negotiation loop keeps
all nets with conflicts in the next pass. The option also limits whole-net
rip-up after repeated failures. The second chance and repair passes omit
a marked net when its route count reaches the solo limit.

## OrangeCrab checks

The [run data](orangecrab.json) give the session hashes, open nets and work counts.
All runs used KiCad 10.0.9 and ordinary pages on the PC in use.
I compared the DSN files after the first line. KiCad puts the file path on that line.
The DSN content matched the ledger in each case.

The DSN contains one via type. It has a diameter of 0.6 mm and a drill of 0.3 mm.
It goes through all six layers. These runs test guides with through vias only.

The first run (`rollback`, source `4d8a44f1`) reproduced the fixed lane session.
The planner rejected all four incomplete BGA patterns. It skipped U4 for irregular pitch.
All 54 fixed lanes came from connectors. The planner classifies the resistor arrays as connectors.

With at least two legal exits, the BGA planner can guide a pair of routes.
It can do this even when fewer than half of the pads have a legal lane.
The `bga` run kept two guides each on U1, U2 and U7 and 84 on U3.
The `mixed` run also let the router move the connector lanes.
The `onlybga` run omitted all connector lanes after the planner checked them.
In `sharednet`, the router kept fixed lanes on nets without a BGA guide.

| Test | KiCad routed of 735 | Vias | Expansions | New DRC |
|---|---:|---:|---:|---:|
| `rollback` | 494 | 95 | 213539193 | 0 |
| `bga` | 497 | 104 | 203287985 | 0 |
| `mixed` | 540 | 127 | 234523691 | 0 |
| `onlybga` | 540 | 126 | 258503308 | 0 |
| `sharednet` | 502 | 101 | 262128255 | 0 |

I selected `mixed` for the board checks. It preserved the connector guides
and used fewer expansions than `onlybga` for the same connection count.
It still left seven more connections open than the default. Keep the option off by default.

Use `tools/bench.py` with `--explain-unrouted` and the router options
`--escape-lanes --threads 8` for these checks. The expansion counts include the work to explain opens.

I repeated the comparison with one thread. In the run data, `original` is the
unmodified build from `8f44be78`. It reproduced the fixed lane session.

The `candidate` build at `3ba1c772` includes `main` at `9ef908fa`.
Its session matched the eight-thread result byte for byte.
Both runs gave 540 of 735 connections, 127 vias, 234523691 expansions and 20063 searches.
KiCad found no new DRC violations.

The [eight-thread runs](lanes.json) give the counts for each region.
On OrangeCrab, the planner proposed 90 BGA lanes and 54 connector lanes.
None added fixed copper.

The [comparison with the old option](orangecrab-guide-deltas.csv) shows changes on 41 nets.
The one-thread and eight-thread runs agreed on every net for both versions.
The new lanes gained 56 connections on 32 nets and lost 10 on nine nets.
They added 32 vias and 20,984,498 expansions for the net gain of 46.
The open count on `/sheetHyperRAM/RAM_VDD` fell from 15 to 8. The default has 3 opens on that net.

The lane option lost two connections on `/sheetIO/A4`.
It lost one each on `/sheetIO/A1`, `FPGA_RESET`, `RAM_A9`, `RAM_A10`, `RAM_A11`, `RAM_A12`, `RAM_BA2` and `RAM_RAS#`.
The default closed both connections on `/sheetIO/A4`.

### The prune option

I ran a separate check at `4d8a44f1` with `--prune-unroutable --threads 8 --verbose --explain-unrouted`.
The SES hash matched the [C12 determinism check](../2026-12-16_phase-p-c12-m2-qualification/c12_29boards_summary.json).
KiCad confirmed 539 connections and no new violations. The log identified all 34 marked nets in pass 2.

The [net table for this option](orangecrab-prune.csv) lists each marked net and each net with a different open count.
The marked nets gained four connections. `ECP5_VREF` gained three and `RAM_A15` gained one.
The other 32 marked nets kept their counts. The unmarked nets lost 23 connections and gained 11.
Thus, all eight missing connections in the total come from losses outside the marked set.

I built two test copies of `src/router_negotiate.cpp` at `4d8a44f1`.
I used the same options without `--verbose`. All three runs marked 34 nets.

| Test | Change to the test copy | Routed of 735 | Vias | Expansions | New DRC |
|---|---|---:|---:|---:|---:|
| `prune` | None | 539 | 137 | 281093325 | 0 |
| `uncapped` | Set both assignments of `cap_whole_ripup_[u]` to 0 | 547 | 131 | 252871825 | 0 |
| `unfiltered` | Return `order` directly from `active_recovery_order` | 539 | 137 | 281109947 | 0 |

Without the filter for these recovery passes, the SES hash stayed the same as with both limits.
Without the limit on whole-net rip-up, the total returned to 547.
The session differed from the default session. This test isolates the effect on the total for this board.
The branch keeps both limits in the prune option.

### Other C12 options

The [C12 data](../2026-12-16_phase-p-c12-m2-qualification/c12_29boards_summary.json)
give separate results for each option on all 29 boards at `90aaee99`.
The router made 41 attempts with `--via-renegotiate`. It removed no vias and used 157165569 extra expansions.
This branch leaves the cleanup code and the CLI option in place.

With `--pass-rollback`, the router used 6197978 extra expansions on
`haasoscope_pro_max_test` and 779279 on OrangeCrab. The other 27 counts stayed the same.
Only `haasoscope_pro_max_test` gained connections, from 334 to 341 of 544, with 25 more vias.

The counter for rollback during negotiation was zero on every board.
The [settlement code](../../../src/router_negotiate.cpp) can also select a saved pass after negotiation.
The C12 totals do not show which nets lost connections when the router selected that pass.
Before a change to the default, compare the open counts by net and repeat the checks on the current source.
Keep this option separate from the escape test.

## Board checks with the lane option

The [board data](lanes.json) give the results for all 29 boards.
The PC was in use. The router at `3ba1c772` used eight threads and ordinary pages.
I checked the CLI and Python module for KiCad 10.0.9 before each group.
Both DRC reports for each board give the same version.

All 29 DSN files matched the [ledger](../2026-12-16_open-connection-ledger/README.md) after the first line.
KiCad found no new violations. Only OrangeCrab used guides.
The ledger gives the previous lane results for 11 KRT boards at `d59a3ce9`.
I ran the original lane option at `8f44be78` on the other 18 boards.
All 28 boards other than OrangeCrab kept the same session, expansion count and via count.

The previous lanes closed 6,666 connections. The new lanes closed 6,712.
The expansion count rose from 5,681,750,625 to 5,702,735,123.
Both totals include the searches that explain open connections.

| Suite | Connections | Default | Lanes | Gains by net | Losses by net | Change | New DRC |
|---|---:|---:|---:|---:|---:|---:|---:|
| 8 demos | 2835 | 2803 | 2788 | 21 | 36 | -15 | 0 |
| 21 KRT boards | 4688 | 3932 | 3924 | 136 | 144 | -8 | 0 |
| Total | 7523 | 6735 | 6712 | 157 | 180 | -23 | 0 |

The [changes by net](lane-net-deltas.csv) compare the lane option with the default ledger.
Each row gives the change in the number of connections on one net.
The 40 off-board connections on `multichannel_mixer-unrouted` have the same open counts in both runs.
The score excludes them.

| Board | Default | Lanes | Change |
|---|---:|---:|---:|
| `interf_u` | 198 | 193 | -5 |
| `kit-dev-coldfire-xilinx_5213` | 534 | 533 | -1 |
| `video` | 1432 | 1423 | -9 |
| `fb_t2q_fresh` | 115 | 118 | +3 |
| `fb_t2q_human` | 118 | 117 | -1 |
| `fb_t2q_pairs` | 115 | 118 | +3 |
| `fb_t2q_pairs2` | 118 | 122 | +4 |
| `glasgow_revC` | 742 | 731 | -11 |
| `haasoscope_pro_max_test` | 334 | 341 | +7 |
| `orangecrab_ext_pll` | 547 | 540 | -7 |
| `tigard` | 290 | 287 | -3 |
| `ulx3s` | 689 | 686 | -3 |

The other 17 boards kept the same open counts by net.

With the lane option, coldfire reached 533 of 534. The planner gate uses `--escape-planner` alone.
Keep these two checks separate.

### Glasgow

The [default record](../../history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json)
and the [default ledger](../2026-12-16_open-connection-ledger/bench_krt.json) give 742 of 811 connections and 278 vias on `glasgow_revC`.
Use the ledger for the comparison by net. Both ledger runs and this lane run used `--explain-unrouted`.
The default ledger includes the extra searches for the explanations.

| Option | KiCad routed | Open | Vias | Expansions | New DRC |
|---|---:|---:|---:|---:|---:|
| Default in the ledger | 742 | 69 | 278 | 240400536 | 0 |
| Default at `3ba1c772` | 742 | 69 | 278 | 240400536 | 0 |
| Lanes in the ledger | 731 | 80 | 318 | 226738771 | 0 |
| Lanes at `3ba1c772` | 731 | 80 | 318 | 226738771 | 0 |

I repeated the [default control](gates.json) with the same router, project rules and eight threads.
Only the lane option changed between the two router commands.
The DSN content matched. The default session, expansion count and open counts by net matched the default ledger.

The two lane sessions have the same SHA-256. The open counts agree on every net.
U30 has a pitch of 0.8 mm. The planner rejected its incomplete pattern.
All 151 proposed lanes came from 11 connectors. The router used 101 fixed lanes and no guides.

The [net table](glasgow-net-deltas.csv) gives each change from the default.
The last column gives the default open count minus the lane open count.
Ten nets gained one connection each. Nineteen nets lost 21 connections in total.

The net `+3V3` went from five opens to seven. The net `/IO_Banks/IO_Buffer_B/Z1` went from zero to two.
Each of the other 17 nets lost one connection.

Keep the lane option off by default.

## Fine-pitch escape test

The [test](../../../tests/test_escape_lanes.cpp) uses 16 balls at 0.5 mm pitch on a board with four copper layers.
The assigned 0.5 mm through via cannot fit between the balls.
The board also supplies a 0.15 mm via with a 0.075 mm drill from F.Cu to In1.Cu.
The planner rejects this via if the drill limit is 0.08 mm.

The source at `4d8a44f1` and `b0336c6f` is the same.
Both cases passed the exact clearance, via span and copper connectivity checks.
For each via type, the SES bytes and expansion counts agreed with 1 and 8 threads.
The test with no lane option had a different expansion count.

| Via type | Proposed lanes | Fixed lanes used | Routed | Partial vias | Expansions | KiCad errors | Open |
|---|---:|---:|---:|---:|---:|---:|---:|
| [Blind](fixture/blind.kicad_pcb) | 16 | 0 | 16/16 | 4 | 2079246 | 0 | 0 |
| [Micro](fixture/micro.kicad_pcb) | 16 | 0 | 16/16 | 4 | 1962293 | 0 | 0 |

I used `make_kicad_via` and `write_with_edits` to put the routed copper on the [test boards](fixture).
Each board groups all pads in one footprint. Each outer test pad has a 0.2 mm drill.
The via type is the only difference between the two routed boards.
Both cases give the same [SES file](fixture/out.ses), with the same padstack name and span.
Use the native board and its project file to check the via type and clearance.

Use KiCad 10.0.9. From the `fixture` directory, run these commands.

```
kicad-cli pcb drc --severity-error --format json --output blind-check.json blind.kicad_pcb
kicad-cli pcb drc --severity-error --format json --output micro-check.json micro.kicad_pcb
```

Compare the error and open counts with the [blind](fixture/blind.drc.json) and [microvia](fixture/micro.drc.json) reports.
These synthetic cases do not establish a gain on a benchmark board.

## Local checks

The first CTest run at `4d8a44f1` had 1,013 entries. The Python suites skipped 86 internal cases.
This run did not hold the shared lock. I exclude its live test results.
The 14 escape cases passed 2,303 assertions at that revision.

I repeated the live via tests under the lock before the one-thread OrangeCrab comparison.
The CLI and Python module both gave 10.0.9.
MSVC 19.52 passed the syntax check with `/W4 /WX` on all four changed source files.

GCC 16.2 stopped at `-O3` with `-Werror=stringop-overread` in unchanged `dru_rules.cpp`.
The Release build used `-O1 -DNDEBUG -Wa,-mbig-obj` with warnings as errors.

The mixed guide change at `03fb637b` passed 960 C++ cases outside the live via group.
The 15 escape cases passed 2,353 assertions. The new mixed test used a six-pin connector.
Without the change, six connector lanes stayed fixed. With the change, all six became guides.
Gcov recorded execution on all 70 changed lines with counters in 77 cases.

After the merge at `3ba1c772`, 21 escape and GPU cases passed 2,822 assertions.
At `9d2e1412`, the same cases passed 2,884 assertions.
The extra checks reject an unassigned through via and a microvia across two layer intervals.
They check the clearance, spans and copper connections again with eight threads.
All 45 brief tests and the check of 123 options passed.

The merge at `e78ded9c` includes the thermal and placement changes at `f76b85bc`.
All 96 selected C++ cases passed 6,294 assertions after the merge.
The brief and option checks passed again.
The PC was in use. These checks give no speed result.

The [manual planner gate](https://github.com/lfarrand/hyperroute/actions/runs/50059369140)
passed at `4d8a44f1`. KiCad 10.0.9 confirmed 534 of 534 connections on coldfire
with `--escape-planner` and no new DRC violations. The session and work counts
agreed across thread counts. Each run used 251654514 expansions and 15586 searches.
The [manual gate at the board revision](https://github.com/lfarrand/hyperroute/actions/runs/50080812106)
also passed at `3ba1c772`.

### Local gates and controls

The [gate results](gates.json) include the source revisions and executable hashes.
I used the router at `3ba1c772` for all 29 board checks and the local gates.
The host was Lee's Windows 11 PC with an AMD Ryzen 9 9950X3D2 and 32 hardware threads.
I used ordinary pages. The PC was in use.

The local coldfire test with `--escape-planner --threads 8` also passed.
It gave 534 connections, 359 vias and 251,654,514 expansions.
The default regression gate passed on five demos and three synthetic boards with class rules.
I used `tools/rule_corpus.py` to make the synthetic boards from the installed demos.

For these eight boards, I ran `tools/determinism.py --project-rules --threads 8`.
It checked two runs with eight threads and one run with one thread.
All three runs agreed on the SES bytes, routes, searches and expansions for each board.
These gates omit `--explain-unrouted`. Compare expansion counts only for the same options.

The controls for coldfire, `interf_u` and `tigard` used the same harness as the candidate.
The merge at `6bd1e648` includes the harness changes at `28987340`.
I used that harness for the other 15 original lane controls and the Glasgow default control.
The router executables and the DSN content stayed the same across the harness change.

I also checked the 58 saved DRC reports with the new harness.
The violation signatures and the open counts by net matched the saved results.
KiCad lists only the first 499 opens on some boards.
I used the ledger totals and the open counts after routing to check all 29 scores.
All scores agreed.

### Sequential route stages

The [synthetic board](fixture/fine.dsn) has one BGA and a net named `LOCK`.
The [first plan](fixture/one.plan) excludes `LOCK` from routing.
The [second plan](fixture/two.plan) first selects only `LOCK`. Then it selects the BGA nets.

Copy the DSN to `unit.dsn` and the selected plan to `input.plan` in a new directory.
Run this command for each plan.

```
hyperroute --input unit.dsn --output unit.ses --grid-um 50 --edge-clearance-um 300 --threads 1 --repair-rounds 0 --max-iterations 1 --hole-clearance-um 70 --hole-to-hole-um 100 --plan input.plan --report report.json --escape-lanes --layer-cost In1.Cu:3
```

For the control, use the second plan. Omit `--escape-lanes` and `--layer-cost In1.Cu:3`.
The [results](live.json) give the input hashes and the SES hash for each run.

At `e78ded9c`, the second plan kept the first stage's skip reason for U1.
The report gave zero guides. The first plan gave 12 guides.

At `c6af714c`, both plans reported 12 guides on U1 and zero fixed lanes in use.
Each run connected 15 of 17 connections with 86 searches and 22,030,878 expansions.
The SES bytes matched across both plans and both revisions.
The two control runs also agreed on the SES bytes, 88 searches and 7,835,729 expansions.

The report keeps the last accepted proposal for each component.
The tests cover disjoint groups of connectors, repeated skips, an empty selection and a rejected stage.
The 31 escape, plan and golden cases passed 3,106 assertions.
Gcov recorded execution on all 29 changed lines with counters in `routing_plan.cpp`.
MSVC passed the syntax check with `/W4 /WX`.

### Live tests before C10

I ran the [23 Python suites](live.json) under the shared lock with `KR_REQUIRE_LIVE=1`.
The CLI and Python module gave KiCad 10.0.9 before each group.
I used the executables at `e78ded9c` with the Python files at `6bd1e648`.
I set `KR_ROUTER` and `KR_TESTS` to those executables.
I set `TILED_VIDEO_DEMO` to the installed video demo directory.

For each suite, I ran `python tests/python/test_NAME.py -v` with KiCad Python.
The first plug-in import stopped at `PgmOrNull()` in `register_action()`.
I stopped that process and kept its log.
For the repeat, the launcher replaced only the editor registration call during import.
It checked the call and restored the method before the tests.
The board calls used the real KiCad module.

The launcher used the Windows demo directory for the plug-in and incremental tests.
The route preview and pad explanation tests used an isolated copy of `kicad-python` 0.9.3.
All 68 tests in these four suites passed.

In total, 635 tests passed. Windows skipped four POSIX cases and one executable script case.
One test in `test_tools.py` failed. Its command did not quote the path to KiCad Python under `Program Files`.
The same test passed with the substitute router under Python 3.15 in a path without spaces.

At `c6af714c`, 976 offline C++ cases passed 5,346,142 assertions.
The three live via cases passed 140 assertions at each revision under the lock.

## Repeat after C10

The [repeat](c10-lanes.json) used `d4949d78` with `main` at `2b7a1377`.
The [C10 results](../2026-12-17_c10-final-access/results.json) give the default for this comparison.
The DSN content after the first line matched on all 29 boards.
I used KiCad 10.0.9 and ordinary pages on the PC in use.

Use `tools/bench.py` with `--escape-lanes --threads 8` after the option separator.
Omit `--explain-unrouted` for this comparison. I checked the CLI and the Python module before each group.
I checked both DRC reports for each board.

| Suite | Connections | C10 default | C10 with lanes | Gains by net | Losses by net | Change | New DRC |
|---|---:|---:|---:|---:|---:|---:|---:|
| 8 demos | 2835 | 2805 | 2793 | 19 | 31 | -12 | 0 |
| 21 KRT boards | 4688 | 3938 | 3926 | 132 | 144 | -12 | 0 |
| Total | 7523 | 6743 | 6719 | 151 | 175 | -24 | 0 |

The [changes by net](c10-net-deltas.csv) use the same sign as the earlier table.
The lane option used 3,454 vias and 5,370,346,019 expansions.
The default used 3,189 vias and 5,109,129,554 expansions.

Only OrangeCrab used guides. It kept the previous session with 540 of 735 connections and 127 vias.
One and eight threads gave the same SES bytes, 19,798 searches and 210,022,665 expansions.
The default now closes `/sheetIO/_USB_D_N` and gives 548 connections.
With lanes, 16 nets gained 21 connections and 21 nets lost 29.

Glasgow kept the previous lane session with 731 of 811 connections.
The default now closes the last open connection on `/IO_Banks/VIOB` and gives 743 connections.
With lanes, that net has two opens. Ten nets gained one connection each. Nineteen nets lost 22 connections.
Keep the option off by default.

### Changes from the earlier lane runs

Of the 29 earlier lane sessions, 27 stayed the same.
C10 closed five more connections on `video` and two on `ulx3s`. No net lost a connection in this comparison.

| Board | Earlier lanes | C10 with lanes | C10 default | Nets that gained one connection with lanes after C10 |
|---|---:|---:|---:|---|
| `video` | 1423 | 1428 | 1434 | `/PTBE-0`, `/PTRDY-`, `/TVG5`, `/TVR7`, `/buspci.sch/EA11` |
| `ulx3s` | 686 | 688 | 691 | `AUDIO_V3`, `FPDI_D2-` |

I subtracted the expansions in the `explain` phase from the earlier lane runs.
That gave 5,360,852,904 expansions. The C10 repeat added 9,493,115 expansions.
On each board, the difference matched the work in `post-via recovery`.

### Checks on the merged source

All 984 offline C++ cases passed 5,346,327 assertions.
These cases include the native arc, differential pair, cleanup, escape and sequential routing tests.
The three live via cases passed 140 assertions. The 45 brief tests and the check of 123 options passed.
The two sequential plans and the control kept the same sessions, escape reports and work counts as at `c6af714c`.

I repeated `test_tools.py -v` with the short Windows path to the same KiCad Python executable.
The template case passed. The suite passed 258 cases and skipped the same five cases.
All 18 cases in `test_connectivity_diff.py` and all 29 in `test_native_roundtrip.py` passed.

The [manual planner gate](https://github.com/lfarrand/hyperroute/actions/runs/50161647225) passed at `d4949d78`.
The local check with `--escape-planner --threads 8` gave 534 of 534 connections on coldfire.
It used 359 vias, 15,586 searches and 251,654,514 expansions with no new DRC violations.
The separate lane check gave 533 of 534.

I repeated the regression gate with five demos and the three synthetic boards with class rules.
All eight passed. I used `tools/determinism.py --project-rules --threads 8` on their DSN files.
Each one-thread session matched both eight-thread sessions. The counts of routes, searches and expansions also agreed.

These checks give no speed result. The exclusive M2 checks and benchmark records remain open.
