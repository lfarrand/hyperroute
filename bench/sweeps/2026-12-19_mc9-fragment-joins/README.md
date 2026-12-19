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
The check gives no timing result. Repeat the control and the RND run on the same build.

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
