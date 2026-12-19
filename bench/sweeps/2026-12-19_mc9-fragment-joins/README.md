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
It keeps the original global routing inputs, including user guides.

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
The check gives no timing result. The next section gives the repeat on the same build.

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
number, X and Y in nanometres, separated by colons.

The sessions differ in 175 net blocks. The same 175 nets have different track
segments after import. Of these, 75 also have different vias. I compared segments
by net, layer, width and endpoints. I ignored order and direction. I compared
vias by net, position, diameter, drill, layer span and type. A split segment
counts as a change even if the copper covers the same area.

The first 25 phases through negotiation pass 20 have the same counts for searches,
expansions, coarse expansions and nets in batches. The first difference in these
counts is in the endgame. The 580 portal searches added no connections.
The final sessions do not show which operation first changed the copper.

The PC was in use. One controller held `route.lock` with `FileShare.None` across
both runs. It found no other router before either launch. It waited for the
control to exit before it started RND. After RND exited, the controller detected
`kr_tests.exe` (PID 32136), released the lock and returned 1. Item 104 reported
two synthetic routing tests during the reservation. The lock did not exclude
these tests. The exact overlap is unknown. Ignore the times in the reports.

This pair covers only the synthetic 4× board at 16 requested threads.
It does not test the 8× case, the 29 standard boards, determinism across
thread counts or the speed target.

## Windows unit tests

I built `ac735338` from `345e8540` with MinGW GCC 16.2.0, CMake 4.5.1 and Ninja 1.13.2.
All 1,057 C++ cases passed with 6,728,979 assertions. I used seed 81.
The brief checks passed 46 tests. The KiCad workflow checks passed 15 tests.
All 138 options matched the usage text and the README.

The one-expansion test checks the budget before a reverse clearance retry.
It compares the limited parallel session with the wide-batch session at 1, 8 and 16 threads.
This fixes a separate error. The saved reports do not link it to the three losses.

The portal test reopens one net after routing a synthetic board.
It checks that a blocked portal leaves the net open without a stub.
The original portal is at 16,110 µm. The nearest grid row is at 16,100 µm.
That row fails clearance. The workers join at the next legal row.
The test checks the joined copper, the occupancy maps and the unchanged global corridor.
The sessions match at 1, 4, 8 and 16 threads.

The draft keeps both options off. It still needs a trace of the first changed commit
on `video-8x`, the 29-board checks and the synthetic checks in the plan.
No timing claim follows from these tests.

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
Do not use the trace build for timing.

Compare the lines that start with `MC9 ` in order. Each line gives the event, pass,
retry round, net index and number of routed connections. Pass -1 is the endgame.
`TRY` records each second chance candidate before the router decides whether to keep it.
`COMMIT` gives the copper after the decision, including the original copper after a rejection.
A `b` prefix identifies a barred node. A vertical bar starts a connection.
The node suffixes `n` and `v` identify a narrow track and a via padstack.
The final list gives the junctions. Compare the first mismatch in the retained copper
with the preceding attempts. A different attempt can leave the same copper in place.
