# Item 81. Checks on the parallel endgame and portal joins

## Saved synthetic runs

I compared [the previous reports](saved-runs.json) at `62696d29` with the
[recorded session identifiers](../2026-12-17_mc9-wave-losses/split-v91.json).
Each pair used the same DSN and 16 requested threads. I compared the text of each
net block in the two SES files by net name. A block present on only one side
counts as a change. These counts include changes in wire order or direction.

| Synthetic board | Change to the control | Changed final net blocks | Connections gained | Connections lost |
| --- | --- | ---: | ---: | ---: |
| `video-4x` | Add RND to global routing | 1,282 | 182 | 189 |
| `video-8x` | Add the parallel endgame to the default | 339 | 10 | 13 |
| `video-8x` | Add RND to the default | 339 | 10 | 13 |

The global search on `video-4x` changed before negotiation.
Each of the four tiles had 319 to 323 changed net blocks.
Automatic portal waypoints changed the corridors for the whole board.
The draft reserves the portals for open connections after normal routing.
It keeps the original global routing inputs, with user guides.

On `video-8x`, the first 23 phases had the same counts.
Both endgames resolved 1,227 conflicts and kept 545 clean seeds.
The default second chance processed 1,116 net attempts. The parallel version processed 1,065.

Both reported 121 gains from whole-board detours. Neither reported a reverse clearance retry.
Both options gave the same session. The changed blocks cover seven of eight tiles.
The final sessions cannot identify the first commit that changed copper.

## Synthetic video-4x on Windows

I ran [one functional check](video-4x.json) at `ac735338` with ordinary pages.
The PC was in use. I set `--global-route --rnd-decompose --threads 16`.
The router used nine workers. The record gives the project rules and SHA-256
values for the executable, DSN, [session](video-4x.ses.gz) and [report](video-4x.route.json.gz).

Check the hashes after decompression. Ignore the elapsed times in the report.

The router wrote the session and report. Exit code 2 indicates a partial route.
KiCad 10.0.9 imported the session and confirmed 5,525 of 5,832 connections.

The session had 4,657 vias. The verifier removed no nets.
KiCad found 183 violations before import and 183 after import. None were new.

The router made four regions and placed 492 portals. The final join phase
used 580 searches and 28,106,710 expansions. Of those searches, 362 failed.
No join added a connection. The router reports each positive gain in the notes.

The saved global control at `62696d29` used the same DSN.
The first 25 phases through negotiation pass 20 had the same search counts,
expansions, coarse expansions and numbers of nets in batches.
The first count difference was in the endgame.
The new run routed 12 more connections than the saved global run with RND.
It routed five more than the saved global control. These comparisons span different builds.

Another router ran during the second chance phase while this run held the route lock.
The launcher then refused the new global control because it detected an active router.
The check gives no speed result. The next section gives the repeat on the same build.

## Synthetic video-4x with the same executable

KiCad confirmed **seven gains and two losses** when I added `--rnd-decompose`.
The total increased by five. Two nets that the control connected are open with RND.
The check for zero lost connections still fails at the net level.

| Global route | Connected out of 5,832 | Open | Track segments | Vias | New DRC errors |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Control](video-4x-control.ses.gz) | 5,520 | 312 | 30,174 | 4,574 | 0 |
| [With RND](video-4x.ses.gz) | 5,525 | 307 | 30,514 | 4,657 | 0 |

| Net open only with RND | First pad | Second pad |
| --- | --- | --- |
| `T01_/WRFULL` | `T01_U11.103` | `T01_U24.17` |
| `T04_/graphic/RESERV1` | `T04_U23.59` | `T04_U24.44` |

The control session has wires for both nets. The RND session has no block for either net.
The new RND session matches the earlier session byte for byte. The link uses that copy.

### Method and limits

I used the Release executable from `ac735338` for both runs on Windows.
I checked its SHA-256 against the earlier record. The only change to the router
source up to `36bf81e1` was a comment. The [pair record](video-4x-pair.json)
gives the hashes, options, phase counts and changed nets. Check the hashes of the
sessions and the [control](video-4x-control.route.json.gz) and
[RND](video-4x-rnd.route.json.gz) reports after decompression.

I used the same synthetic DSN, stripped board, project rules and ordinary pages.
I set `--global-route --threads 16` for the control. Each run used nine workers.

Both routers returned 2 for a partial route. Neither stopped early. The verifier
removed no nets. KiCad CLI and pcbnew both reported 10.0.9.

I imported each session into a separate copy of the board. KiCad found the same
183 DRC errors before and after each import. No pads were outside the board.

I matched 8,184 pads on 2,352 nets by UUID. I checked the net, reference, pad
number and position. For each net, I counted the groups of connected pads with
`GetConnectedItems`. The number of opens is the number of groups minus one.

The KiCad open counts and the DRC lists agreed on all nine changed counts.
RND connected nine additional pad pairs and disconnected two. A group can
contain more than two pads. The record identifies each pad by reference, pad
number, X and Y in nanometers, separated by colons.

The sessions differ in 175 net blocks. The same 175 nets have different track
segments after import. Of these, 75 also have different vias. I compared segments
by net, layer, width and endpoints. I ignored order and direction.

I compared vias by net, position, diameter, drill, layer span and type. A split segment
counts as a change even if the copper covers the same area.

The first 25 phases through negotiation pass 20 have the same counts for searches,
expansions, coarse expansions and nets in batches. The first difference in these
counts is in the endgame. The 580 portal searches added no connections.
The final sessions do not show which operation first changed the copper.

The PC was in use. One controller held `route.lock` with `FileShare.None` across
both runs. It found no other router before either launch. It waited for the
control to exit before it started RND.

After RND exited, the controller detected
`kr_tests.exe` (PID 32136), released the lock and returned 1. Item 104 reported
two synthetic routing tests during the reservation. The lock did not exclude
these tests. The exact overlap is unknown. Ignore the times in the reports.

This pair covers only the synthetic 4× board at 16 requested threads.
It does not test the 8× case, the 29 standard boards, determinism across
thread counts or the speed target.

### Clearance on the saved paths

I used KiCad 10.0.9 to check the pad groups again. Then I copied one complete
net from the session that connected it to the session that left it open.
I replaced all copper for that net and kept the other nets in place.
I started each test with a fresh copy. Each test closed one open connection.
**All nine copies failed clearance.** Neither original session added a DRC error.

A piece is one straight track segment or one through via. The table gives
the smallest gap to other routed nets in the original connected session.
The table also gives the number of pieces that fail clearance after the copy.
The last two columns give the other nets in conflict and the new KiCad errors.
Several errors can refer to the same piece.

| Net | Copy from | Original gap (µm) | Pieces in conflict / total | Other nets | New errors |
| --- | --- | ---: | ---: | ---: | ---: |
| `T01_/WRFULL` | Control | 238.500 | 11 / 11 | 1 | 45 |
| `T04_/graphic/RESERV1` | Control | 201.711 | 37 / 71 | 8 | 143 |
| `T01_/TVG3` | RND | 214.958 | 2 / 34 | 1 | 4 |
| `T01_/buspci.sch/P_IRDY#` | RND | 238.500 | 10 / 29 | 7 | 14 |
| `T04_/RDCAD-` | RND | 238.500 | 23 / 59 | 13 | 73 |
| `T04_/buspci.sch/EA4` | RND | 210.000 | 12 / 22 | 4 | 54 |
| `T04_/buspci.sch/P_AD24` | RND | 243.149 | 18 / 125 | 12 | 59 |
| `T04_/buspci.sch/P_AD26` | RND | 210.000 | 41 / 101 | 23 | 119 |
| `T04_/buspci.sch/P_AD31` | RND | 219.707 | 11 / 53 | 5 | 29 |

- `WRFULL` has nine segments and two vias in the control. Only `T01_/PTNUM1`
  conflicts with this path in RND. Two B.Cu segments and the via at
  (138.6697, 101.6079) mm have exactly the same geometry on that net.
- `RESERV1` has 62 segments and nine vias in the control. In RND,
  `T04_/graphic/CSIO-` has 18 of those segments and four of those vias.
  The other conflicts are with `RDCAD-`, `CAS2-`, `DQ11`, `DQ9`, `DQ8`,
  `SYSRST-` and `graphic/ICAS-` on tile 4. The new `RDCAD-` path crosses
  the control path on F.Cu at (138.3622, 171.6154) mm.

Neither lost net has a remaining fragment in RND. Of the seven gains,
  only `T01_/TVG3` has copper in the control. Its 21 segments and four vias
  connect `U22.70`, `U8.45` and `U9.56`. RND also connects `U10.71`.
  Only `T01_/SYSRST-` conflicts with the RND path in the control.
  The [pair record](video-4x-pair.json) gives both groups for each net,
  with the three tile 3 bus pads on tile 4 nets.

These tests exclude a direct copy with all other nets fixed. They do not
identify which search changed the copper first, which paths the router tried
or whether a different path can fit. A trace of the attempts and commits
is still necessary.

#### Repeat the offline check

Use KiCad 10.0.9 Python with `kicad-cli` from the same installation on PATH.
Run [check_netloss.py](check_netloss.py) in this folder. It checks the hashes
of both saved sessions and compares the [geometry record](video-4x-netloss.json).
It uses the distance between segment axes on the same layer, less both radii.
A via is a point on all four layers before the radius adjustment.

The project requires 200 µm. The router adds 1 µm between routed items.
No pair in conflict falls in the extra 1 µm alone. The geometry check covers
tracks and vias only. Negative gaps indicate overlap.

The record uses nanometers and KiCad board coordinates. `by_net_nm` gives
the smallest gap for each net in conflict after the copy. Each entry in
`identical_pieces` gives the other net, layer or via, width or diameter,
and the two X,Y points. A via repeats its center.

Add `--inputs DIR` to check the terminals and run DRC. This needs the original
`video-4x.dsn`, `video-4x.kicad_pcb` (stripped) and `video-4x.kicad_pro`
in DIR. The check verifies all three hashes against the pair record.

It imports both sessions and the nine test copies in a temporary folder.
It checks the open counts and compares the nets in the new KiCad errors
with the geometry results. It uses `--severity-error --all-track-errors`.
Neither check runs the router.

## Windows unit tests

I built `ac735338` from `345e8540` with MinGW GCC 16.2.0, CMake 4.5.1 and Ninja 1.13.2.
All 1,057 C++ cases passed with 6,728,979 assertions. I used seed 81.
The brief checks passed 46 tests. The KiCad workflow checks passed 15 tests.
All 138 options matched the usage text and the README.

The one-expansion test checks the budget before a reverse clearance retry.
It compares the limited parallel session with the wide-batch session at 1, 8 and 16 threads.
This fixes a separate error. The saved reports do not link it to the three losses.

The portal test reopens one net on a routed synthetic board.
It checks that a blocked portal leaves the net open without a stub.

The original portal is at 16,110 µm. The nearest grid row is at 16,100 µm.
That row fails clearance. The workers join at the next legal row.
The test checks the joined copper, the occupancy maps and the unchanged global corridor.
The sessions match at 1, 4, 8 and 16 threads.

The draft keeps both options off. It still needs a trace of the first changed commit
on `video-8x`, the 29-board checks and the synthetic checks in the plan.
These tests give no speed result.

## Trace the next synthetic run

The [diagnostic patch](trace.patch) applies to the source at `ac735338`.
It changes the diagnostic build only. I checked the patch with `git apply --check`,
compiled and linked the trace build, and ran the two reverse clearance unit tests.

Both passed with 216 assertions. The trace had 34 records. It included the barred
cells for both retries.

Apply the patch to a separate source archive for the test. Build the router there.
Use the same `video-8x` DSN, project rules and 16 requested threads for both runs.

Run the default first. Add only `--parallel-endgame` for the second run.
Use ordinary pages and save standard error separately for each run.
Do not use the trace build for speed measurements.

Compare the lines that start with `MC9 ` in order. Each line gives the event, pass,
retry round, net index and number of routed connections. Pass -1 is the endgame.
`TRY` records each second chance candidate before the router decides whether to keep it.
`COMMIT` gives the copper after the decision, with the original copper after a rejection.

A `b` prefix identifies a barred node. A vertical bar starts a connection.
The node suffixes `n` and `v` identify a narrow track and a via padstack.
The final list gives the junctions. Compare the first mismatch in the retained copper
with the previous attempts. A different attempt can leave the same copper in place.

## Offline audit and fixes (20 December 2026)

The audit used the saved synthetic reports. It did not establish the cause of each lost connection.

### Parallel second chance

In pass 2, the router tried some partial gains again before the next batch.
It also used the original boxes to select retries after a trim.
Both decisions used the budget for later batches.

The router now checks copper conflicts with earlier commits before it trims the path.
It postpones partial gains from pass 2 until pass 3.
In pass 3, it retries a partial gain only after a conflict with an earlier commit.
For a rejected path, the box check uses the path after the trim.

### Portal joins

The first version selected sites from static obstacles alone. Global corridors and the extra grid margin limited the searches.
A new search now checks the copper of other nets and uses exact clearance.
The router can move a portal up to 16 cells along the boundary or use another permitted layer.
For a single portal, it can try a second site.

The workers can start at connected copper in the terminal region.
Each worker resets its search state before each fragment.
The router removes loops at the boundary. It checks the via distances, width, connectivity and clearance in both directions.

### Synthetic checks

The WSL Ubuntu build used Clang 18, Release and `KR_WERROR=ON`.
The parallel endgame matched the default sessions and attempt counts for all 400 seeds.
The checks used one and two layers, default and wide net classes, both cleanup modes and two budgets.
A separate check with paged scratch space matched all 120 seeds.

The tests in `tests/test_rnd_endgame.cpp` used seed 77 for a partial gain and seed 230 for a box overlap.
They also checked occupied sites, a connected pad group, a change to B.Cu and a channel that needs exact clearance.
Sessions matched at 1, 4, 8 and 16 threads.
The combined suite passed 344 cases with 110,986 assertions.

The default sessions on `synth_2L_contested`, `synth_2L_wide` and `synth_4L_dense` matched `e59f0390` at all four thread counts.
The coverage tool counted 358 of 379 changed lines in `src/router_endgame.cpp` and 13 of 13 in `src/router_negotiate.cpp`.
Total coverage was 371 of 392 lines (94.64%).

The [21 December checks](../2026-12-21_item81-pc-functional/README.md) include all 29 boards and two synthetic boards.
The PC was in use. These checks do not establish a speed increase.
