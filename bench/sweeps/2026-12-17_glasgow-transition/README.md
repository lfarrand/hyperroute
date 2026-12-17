# Glasgow +3V3 on KiCad 10.0.9

[PR #263](https://github.com/lfarrand/hyperroute/pull/263) lists 5 open edges on this net.
The router lists 4 open pads.
KiCad counts a separate piece of copper as a group, even if that group contains no pads.

## Result after item 41

[PR #269](https://github.com/lfarrand/hyperroute/pull/269) includes `main` at `2b7a1377` after [PR #274](https://github.com/lfarrand/hyperroute/pull/274).
I used `b47460637de1555c432d107c0b9ea8b64b9198ed` for the default records.
These records include the contact checks and the correction to the test for the layer span.

| Glasgow at the default settings | After #274 | After item 172 |
|---|---:|---:|
| KiCad connections | 743/811 | 745/811 |
| Router connections | 812/879 | 813/879 |
| Open edges in KiCad | 68 | 66 |
| A* expansions | 221,899,740 | 221,876,514 |
| Vias | 279 | 279 |
| Via centers in SMD pads | 80 | 81 |
| DRC errors before routing | 74 | 74 |
| New DRC errors | 0 | 0 |

Only `+3V3` changed in the 191 net sections of the session.
The through via connects the In2.Cu track to the bend and joins U30-C10 on F.Cu.
The track no longer forms a separate group. This accounts for one of the two fewer open edges.
The pad contact accounts for the other edge.

The [trace](c10-trace.json) shows all 99 pads in four groups after import and reload.
The main group has 96 pads. U30-D6, U30-F8 and U30-H6 remain separate.
The two removed edges both ended on the 0.1 mm In2.Cu track.
All other open edges match the endpoints from item 41.

The [default import](default-endpoints.json) and the [diagnostic import](c10-endpoints.json) use the same session.
Its SHA-256 is `b4d5268bf3bd8ac90ec332d9b069d8957a418e079040e0ffeccd8935bfdb7f15`.
Each of the 66 open edges matches a pad explanation.
The diagnostic identifies 49 boxed-in edges and 17 fine-pitch edges.

My first comparison of both endpoint lists found one difference on [ALERT](alert.json).
Both reports name U1-33. The diagnostic names the In1.Cu track at (78.8, 93.7) mm.
The default report names the through via at (78.5, 93.4) mm.
The track ends at this via.

I checked each item UUID against its own board.
The 22 segments and six vias on ALERT have the same geometry in both imports and in the item 41 result.

The default run used 32 workers and made 37,336 searches.
All 23,226 fewer expansions came from the layer-change pass.
The diagnostic used `--explain-unrouted`. The two records use only the fresh default runs.

The 74 DRC errors have the same items and positions before and after routing.
KiCad accepts the contact at U30-C10 under the project rules.
The drill overlaps the pad center. The files give no approval for this joint.

**Confirm the process for vias in pads with the supplier before production.**

### Records and reproduction

I used Lee's PC with ordinary pages and the High performance power plan.
The AC timeouts for sleep and hibernation were zero before and after each group.
The PC was in use. These results give no speed comparison.
Both `kicad-cli version` and `pcbnew.GetBuildVersion()` gave 10.0.9 before each group.

The [run data](run.json) give the machine, compiler, flags, executable hash, board groups and versions of the other routers.
The [board results](results.json) give the worker counts, DSN body hashes, session hashes and changes from item 41.
The DSN body excludes the first line with the file path.
The [demo rows](demos.json.gz) and [KRT rows](krt.json.gz) retain all fields from the benchmark.
The archives use `$REPO`, `$WORK` and `$KICAD` for local paths.

I ran `tools/other_routers.py update` for all seven other routers.
Some versions changed. The benchmark on `main` compares the routers separately.
The PC records contain only HyperRoute results.

Use the original project rules. Remove the pours for these runs.
Use the KiCad 10.0.9 Python interpreter for the commands below.

```text
python tools/bench.py --router ROUTER --demos --out demos --route-timeout 3600 --json demos.json
python tools/bench.py --router ROUTER --boards bench/corpus/krt --out krt --route-timeout 3600 --json krt.json
python tools/ci_regression.py --baselines full demos.json
```

On the shared PC, I split the same board lists into nine groups.
I used `tools/bench.py --merge` to combine the groups in the original order.
I checked the 21 manifest entries and all 29 DSN bodies against the previous inputs.

### All 29 boards

The [demo record](../../history/pc/0028_2026-12-17_pr-269-glasgow-via-contact-on-windows_b474606.json) has 2,805 of 2,835 connections.
All eight session hashes and expansion counts match `pc/0027`.
The [KRT record](../../history/krt-boards/0021_2026-12-17_pr-269-glasgow-via-contact-on-krt-boards_b474606.json) has 3,940 of 4,688 connections.
The KRT boards have 12,553 fewer expansions in total.

| Suite | Boards | Complete | Open connections | Vias | Expansions | DRC errors before and after | New DRC errors |
|---|---:|---:|---:|---:|---:|---:|---:|
| Demos | 8 | 5 | 30 | 1,465 | 1,305,287,321 | 1 | 0 |
| KRT | 21 | 10 | 748 | 1,724 | 3,803,829,680 | 976 | 0 |

The ten complete KRT boards include `qfn_underpad_coupling`, which has no connections to route.
The demo totals exclude 40 connections outside the board on the multichannel mixer.

No board lost a connection. No net has more open edges.
All via counts stayed the same. No board exceeded the 5% limit on expansion growth.

KiCad found no new DRC violations. The benchmark found no class width errors.
The verifier dropped no nets.

I checked the [changed net sections](changes.json) and the [KiCad pad groups](group-changes.json) against the item 41 sessions.
The first comparison found different track lengths on two other boards.
Three sessions changed.

| Board | Nets | KiCad connections | Change in expansions | Change in track length (mm) |
|---|---|---:|---:|---:|
| Glasgow | `+3V3` | 743 to 745 of 811 | −23,226 | +8.525 |
| Haasoscope | GND | 336 of 544 | +8,796 | +0.328 |
| `ulx3s` | `+3V3`, GN26 | 691 of 827 | +1,877 | −1.003 |

On Haasoscope the layer-change pass made two more searches.
KiCad changed one GND edge from U3-Y16 to U3-Y18 into an edge from U3-Y16 to U3-Y14.
The same 217 pads form the main group in both boards.
U3-Y18 stays in this group. U3-Y14 and U3-Y16 are two of the same eight separate pads.

On `ulx3s`, the layer-change pass used 1,903 more expansions.
The recovery pass after via removal used 26 fewer.
The same 67 pads on `+3V3` stay together. Four pads remain separate.
The two pads on GN26 stay together. All 136 open edges keep their endpoints.

The generated history has a limitation in the `parallel` column.
The tool divides parallel expansions from all phases by expansions in negotiation alone.
The ratio can exceed 100%. I used the expansion counts in the route reports for the checks.

### Local checks on 17 December 2026

The [test results](gates.json) include the regression checks, session hashes and incremental runs at `b4746063`.
The full demo limits and the small regression limits passed without changes.
The regression run also included three synthetic boards with class rules.

The determinism check used five demos and the three synthetic boards.
The separate ColdFire check used `--escape-planner`.
For each check, two runs with 32 threads and one with a single thread gave identical sessions.
The counts of connections, searches and expansions also matched.

ColdFire with the planner had 534 of 534 connections and no new DRC violations.
It used 359 vias and 251,654,514 expansions.

| Incremental check | Move along Y (mm) | Open edges after the move | Open edges after routing | Expansions |
|---|---:|---:|---:|---:|
| Q1 on pic_programmer | +3 | 3 | 0 | 7,163 |
| C105 on ColdFire | −1.5 | 2 | 0 | 1,411 |

The incremental checks compare each result with the board immediately after the move.
Both checks ended with unchanged sessions for the other nets and no new DRC violations.
The maximum shift of the other nets after import was 500 nm on each board.

The moves caused errors that remain after routing.
Q1 pads 1 and 2 overlap a GND track.
KiCad reports two shorts, two hole clearance errors and two solder mask bridges.
The courtyard of C105 overlaps the courtyard of LED_RST101.
The [saved reports](gates.json) include the violations before and after routing.

The native KiCad checks compared DRC results and DSN data on all 29 boards.

I also tested StickHub with pours. This separate run was incomplete.
KiCad counted 100 of 128 connections. The router counted 102 of 113 and returned code 2.
After the refill, all previously connected GND pad pairs stayed together. No new DRC errors occurred.

The Release build passed 986 offline C++ cases and two live via cases.
The Glasgow fixture passed nine assertions during the import test.
The 51 Python suites contained 1,102 tests.
The first runs skipped 18 IPC tests and six POSIX tests.
All 98 IPC tests passed with the IPC dependencies. The six POSIX tests passed in WSL.

The plugin tests used real board operations with `KR_REQUIRE_LIVE=1`.
I disabled registration in the editor only during import and restored it before the tests.
I did not test editor registration. The tools tests still gave warnings about unclosed files.

## Source and session for the original check on #263

The original board and the stripped board each have 99 isolated pads on this net.
The DSN lists the same 99 pads and no wires or vias.
The [session from #263](before.json) has 308 track segments and 38 through vias.
Each via connects F.Cu through B.Cu.
KiCad imports all 346 items with the same endpoints, track widths, layers and via spans.
The groups stay the same after a save and reload.

One group contains 95 pads.
U30-C10, U30-D6, U30-F8 and U30-H6 each form a separate group on F.Cu.

The sixth group contains only the 0.1 mm In2.Cu track.
It goes from (86.2, 98.8) to (86.1, 98.8) mm in KiCad coordinates.
Its first endpoint has the same coordinates as the B.Cu bend.
No via connects these layers there.

## First difference

The [route tree](tree.txt) shows the paths near the bend before the layer-change pass.
It also shows all paths and pad contacts on this net after the pass.
The via at the bend first appears on path 47 after repair.
The search records only its B.Cu and In2.Cu path nodes.
The first change that isolates the In2.Cu track occurs later, during via reduction.

Each node gives the layer index and X and Y in micrometers.
Layer 0 is F.Cu, layer 2 is In2.Cu and layer 3 is B.Cu.
The router measures positive Y upwards. KiCad measures positive Y downwards.
Path and cut indices start at zero.

The [two changes](moves.txt) came from the same wave of parallel via reduction.
Each proposed the same B.Cu path from (91.7, 98.7) to (90.1, 98.7) mm.

1. The cut at nodes 6 to 58 of path 0 left two nodes on In2.Cu as path 97.
   The via on path 47 still connected that track to the bend.
2. The cut at nodes 33 and 34 of path 47 removed that via.
   Both endpoints of the replacement now touched the same side of the cut.
   The router accepted the change because all 95 pads stayed together.
   Path 97 lost its last contact.

The router counted 94 of 98 pad connections before and after the pass.
Before the router straightened the tracks, KiCad already found 69 open edges on the board.
The 497 copper items on this net included the same 38 through vias.
The trace and KiCad agree on all six groups. One group has no pads.

## Control

I removed only that track from a copy of the session.
I imported the copy into the stripped board with the original project rules.
[KiCad](control.json) found the same pad groups and the same 38 vias.
The board had 68 open edges instead of 69, with no new DRC violations.

The ledger kept the 4 open pads on +3V3.
It counted 49 boxed-in, 17 fine-pitch and 2 no-blocker edges on the board.
The control does not give credit for a new pad connection.

## Result on Glasgow before item 41

The router now checks the two components again before it accepts a second change to the same net.
The path must still connect the two components.
The first correction kept the through via at (86.2, 98.8) mm.
That via also touches U30-C10 on F.Cu, with its center inside the pad.
The pad center is at (86.1, 98.7) mm.

The [intermediate report](intermediate.json) still listed U30-C10 as open.
The router checked only the two layers of the path at that via.
It missed the contact on F.Cu.
At `ef5d5c3e` the router checked pad terminals on each layer in the actual via span at export.
Only vias on the connected tree contribute contacts.

| Check | KiCad open edges on +3V3 | Router open pads on +3V3 | KiCad open edges on board | Router open on board | New DRC errors |
|---|---:|---:|---:|---:|---:|
| [#263](before.json) | 5 | 4 | 69 | 68 | 0 |
| [Control](control.json) | 4 | 4 | 68 | 68 | 0 |
| [Tree check, `b9e758e0`](intermediate.json) | 3 | 4 | 67 | 68 | 0 |
| [Tree and report checks, `ef5d5c3e`](after.json) | 3 | 3 | 67 | 67 | 0 |

KiCad now finds 96 pads together and 3 separate pads on +3V3.
U30-D6, U30-F8 and U30-H6 remain open.
The imported copper has 309 track segments and 38 through vias on this net.
The score went from 742 to 744 of 811. No other net changed its open count.

The ledger matched all 67 edges by endpoint. It lists 49 boxed-in, 17 fine-pitch and 1 no-blocker edge.
The router counted 812 of 879 connections. KiCad and the router use different totals.
Both counts leave 67 open edges. No explanation remains without an edge.

The tree check and the version with both corrections wrote identical sessions with 32 workers.
The report change reduced the diagnostic work by 163 expansions, from 239,824,054 to 239,823,891.
The DSN files differ only in the path on the first line.
The project rules match exactly.
This first check on 17 December covered only Glasgow. The [later checks](#result-after-item-41) cover both suites.

The [4-worker replay](after-tree.txt) used the original DSN.
It gave the same 239,823,891 expansions and the same session SHA-256 as the 32-worker run.
The tree still has 94 explicit pad connections on +3V3.
The through via adds the contact on F.Cu at export.
The tree check includes all four layers at each transition and compares each via position and span with KiCad.

The board still has 278 vias. The copper audit now counts 80 via centers in SMD pads, up from 79.
The project DRC accepts the contact at U30-C10.
Check the fabrication requirements for vias in pads before production.

### Fabrication check at U30-C10

The original project specifies a minimum via diameter of 0.50 mm and a minimum drill diameter of 0.30 mm.
The minimum annular ring is 0.10 mm.
The retained via has a diameter of 0.60 mm, a drill diameter of 0.30 mm and an annular ring of 0.15 mm.
It meets these three limits.

The round SMD pad has a diameter of 0.35 mm and a mask margin of 0.075 mm.
The distance between the centers is 0.1414 mm.
The drill overlaps the pad center. The pad has openings for the mask and the paste.

The board specifies tenting on both sides. It specifies no plugging, filling or capping.
The project files give no approval for this via in the BGA pad.

KiCad 10.0.9 found the same 74 errors on the stripped board and on both routed boards.
The corrected board at `ef5d5c3e` had no new error.
This result does not establish that the board supplier can make the joint.
Confirm the process for vias in pads with the supplier before production.

### Additional synthetic checks after the first Glasgow run

At `ef5d5c3e`, via removal could disconnect a pad on F.Cu.
The two paths used B.Cu and In2.Cu. A through via at (4.5, 5.0) mm also connected the pad on F.Cu.
The clearance check passed after removal. The copper check failed with 1 and 4 threads.

The export check also missed a pad that touched the ring away from the center of the via.
The via center was at (6.0, 5.0) mm. Its radius was 0.30 mm.
The square pad had sides of 0.35 mm. Its center was at (6.3, 5.1) mm.

KiCad 10.0.9 and `copper_connected()` found the contact.
At X = 6.5 mm, both checks found the 0.025 mm gap.

The new check uses the pad shape, the via radius and the effective layer span.
Only vias on the connected tree can add a contact.
The cleanup checks use the same test as the export report.

The [two cases](contact-tests.txt) failed 7 assertions before the correction.
After the correction, the 98 focused C++ tests passed 32,546 assertions with MSVC 19.52.
All 22 gap tests and 45 brief tests passed. The CLI and Python module both reported KiCad 10.0.9.

The 10 tests with the `[glasgow],[parallel_via_reduce]` filter passed 8,161 assertions with Clang 24.
LLVM recorded execution of all 49 changed lines with counters in the two C++ source files.

The board results above apply to the earlier code. See the [17 December check after item 41](#result-after-item-41).

## Regression tests

The small four-layer board has two paths that meet on In2.Cu.
One path extends one cell past the junction.
In the second case a third path starts on B.Cu at the bend, as on Glasgow.
Its two vias can go without a change to the In2.Cu branch.

The test adds a temporary contact to each output wire on a copy of the board.
This lets `copper_connected()` check tracks that have no pads.
Both cases failed that check on `8f44be78` with 1 and 4 threads.
Both passed on `b9e758e0` with the same test code.

I ran `[glasgow],[parallel_via_reduce]` with LLVM coverage on `src/router_cleanup.cpp` after the first correction.
All 9 tests passed. They executed each new line in that file that had a counter.
Of 6 checks, 2 found no valid split and 2 found endpoints on the same side.
The other 2 accepted an independent change.

The other fixture checks three sessions with the same B.Cu bend and In2.Cu endpoint.
Only the through via connects the two pads.
The missing via and the blind via from F.Cu to In2.Cu each leave one open edge.
KiCad and `copper_connected()` agreed on all three cases.

A third fixture puts a pad on F.Cu next to the center of the B.Cu to In2.Cu via.
The through via joins all three pads. The blind via stops at In2.Cu.
The old report missed the contact on F.Cu with the through via.
The corrected count, pad reasons and explanations agree with `copper_connected()` in both cases.

At `ef5d5c3e` the same test filter ran 10 cases and 8,183 assertions.
LLVM recorded execution of all 40 changed lines with counters in `src/router.cpp` and `src/router_cleanup.cpp`.

## Reproduction

I used Lee's PC, Windows, Clang 24.0.0, Release, ordinary pages and KiCad 10.0.9.
I checked `kicad-cli version` and `pcbnew.GetBuildVersion()`. Both reported 10.0.9.
The PC was in use. These checks give no speed result.

1. Use a separate copy of `8f44be78` for the diagnostic build.
2. Apply [probe.diff](probe.diff) with `git apply --unidiff-zero`.
3. Build the router.
4. Run the command below in an empty directory with the DSN from the Glasgow benchmark.
5. Compare the session hash with [before.json](before.json).

```text
hyperroute --input glasgow_revC.dsn --output glasgow_revC.ses --report glasgow_revC.route.json --edge-clearance-um 500.0 --min-clearance-um 0.0 --hole-clearance-um 250.0 --hole-to-hole-um 250.0 --explain-unrouted
```

The diagnostic build wrote the same session as #263 and reported 240,400,536 expansions.
The probe also writes the session before track adjustment to `tree.ses`.
Only the diagnostic build uses this patch.

For the 4-worker replay, use `ef5d5c3e`.
Apply only the `src/router.cpp` part of the patch with `git apply --unidiff-zero --include=src/router.cpp`.
Build the router.
Add `--threads 4` to the command above.

Use KiCad 10.0.9 Python for the next command.
Use the benchmark directory with the stripped board, DSN, SES and routed board.
Include the route report, gap report and both DRC reports.
The optional second argument checks the pad groups against the tree after via reduction.

```text
python trace.py BENCHMARK_DIRECTORY tree.txt
```

Use `after-tree.txt` for the corrected session.
The intermediate session gives an error after the script prints the unmatched pad.
