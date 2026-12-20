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

### Clearance on the saved paths

I used KiCad 10.0.9 to check the pad groups again. Then I copied one complete
net from the session that connected it to the session that left it open.
I replaced all copper for that net and kept the other nets in place.
I started each test with a fresh copy. Each test closed one open connection.
**All nine copies failed clearance.** Neither original session added a DRC error.

A piece is one straight track segment or one through via. The table gives
the smallest gap to other routed nets in the original connected session.
It also gives the number of pieces that fail clearance after the copy,
the number of other nets in conflict and the new KiCad errors on that test board.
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
- Neither lost net has a remaining fragment in RND. Of the seven gains,
  only `T01_/TVG3` has copper in the control. Its 21 segments and four vias
  connect `U22.70`, `U8.45` and `U9.56`. RND also connects `U10.71`.
  Only `T01_/SYSRST-` conflicts with the RND path in the control.
  The [pair record](video-4x-pair.json) gives both groups for each net,
  including the three tile 3 bus pads on tile 4 nets.

These tests exclude a direct copy with all other nets fixed. They do not
identify which search changed the copper first, which paths the router tried
or whether a different path would fit. A trace of the attempts and commits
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

The record uses nanometres and KiCad board coordinates. `by_net_nm` gives
the smallest gap for each conflicting net after the copy. Each entry in
`identical_pieces` gives the other net, layer or via, width or diameter,
and the two X,Y points. A via repeats its centre.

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

## Offline audit and fixes (20 December 2026)

I reviewed `src/router_endgame.cpp`, `src/router_negotiate.cpp` and `src/rnd_tree.cpp`
against the saved reports for `video-8x` and `video-4x`. The audit found defects in
both mechanisms and fixed them without changing default routing. Both options stay off
by default.

### Parallel second chance (`1,065` vs `1,116` net attempts on `video-8x`)

Two defects in `second_chance_parallel` caused the parallel path to spend more
penalised budget and retry nets that the default `wide_batch` path did not retry:

1. **Pass-2 partial re-queue.** After `keep_clean_part()` kept a clean subset of a net
   in penalised pass 2, `second_chance_parallel` immediately re-queued that net for
   another full search in pass 2. On large multi-pad nets, these extra pass-2 searches
   used budget before later pass-2 chunks ran, which cut total second-chance attempts
   on `video-8x` (`1,065` against `1,116`) and dropped connections at the end of the
   budget. In the fix, `second_chance_parallel` re-queues a partial gain only in pass 3
   and only when the rejected candidate had an exact copper conflict with an earlier
   net accepted in the same batch.
2. **Pre-trim bounding-box retries.** `second_chance_parallel` captured the candidate's
   widened bounding box before `keep_clean_part()` could trim it, then re-queued any
   rejected net whose pre-trim box overlapped an earlier commit. A net whose candidate
   hit only pre-existing copper still retried whenever its box overlapped an unrelated
   commit. These extra retries used shared budget and increased `total_expansions()`.
   In the fix, `second_chance_parallel` checks exact copper conflict (`conflicts_in`)
   against earlier commits in the batch before `keep_clean_part()`, and checks
   bounding-box overlap against accepted boxes only on the post-trim box, which matches
   `wide_batch`.

Both parallel endgame and parallel second-chance worker lambdas now also reset
`heur_mono_valid`, `fheur_mono_valid` and `route_pad` before each task.

### Portal fragment joins (`0` gains across 580 searches on `video-4x`)

Five defects in `repair_rnd_fragments` and `join_rnd_connection` prevented the 580
searches on `video-4x` from closing an open connection:

1. **Static-only portal site selection.** `join_rnd_connection` checked only static
   legality (`static_and_wire_ok` and `exact_ok`) on `{0, -1, +1}` cells of `pt.layer`.
   At the end of routing, routed copper already occupied those cells, so the leg search
   failed immediately in hard mode. The fix excludes the net's own stamp, checks dynamic
   occupancy and exact copper clearance (`track_occupancy(..., exact_only=true)` and
   `vertex_exact_conflict`), searches alternate legal signal layers and outward seam
   shifts up to 16 cells, and keeps up to two distinct candidates for single-portal
   chains.
2. **Margin map over-approximation.** Portal joins ran with `exact_hard_ = false`, so
   they used the padded `count_m_` map that had already rejected the same open
   connections in second chance passes 0 and 1. The fix sets `exact_hard_ = true`
   (matching `starved_clear_pass`) and clears `penalised_` and `want_clean_` through an
   RAII guard.
3. **Active global corridors.** `global_on_` stayed enabled during portal joins, which
   pulled leg searches toward pad-to-pad global corridors instead of seam portals. The
   fix disables `global_on_` inside `repair_rnd_fragments`.
4. **Single-pin endpoints and tight leaf clips.** Leg endpoints used only single-pin
   terminals (`plan.terms[a]` and `plan.terms[b]`) instead of all legal grid nodes on
   the already-routed components `before[a]` and `before[b]` inside their terminal
   leaves, and leaf clips could exclude seam-straddling terminals or shifted portals.
   The fix collects all legal nodes of each routed component inside its leaf and expands
   `cx.clip` only enough to include the leg endpoints.
5. **Stale worker state and seam-line loops.** `route_leg` left `cx.route_pad` and
   related flags unreset across worker tasks, and adjacent leaves sharing nodes along
   the seam caused self-intersection rejections. The fix resets worker search state for
   each leg and erases simple seam-line loops during splicing while keeping all via,
   width, connectivity and two-way clearance checks.

### Synthetic checks and coverage (WSL Ubuntu, `clang++-18`, Release, `-DKR_WERROR=ON`)

- **400-seed contested differential probe** (`1` and `2` layers, default and wide net
  classes, `cleanup` off and on, unlimited and 40k budgets): `0` of `400` sessions
  differed between `--parallel-endgame` and default `wide_batch` (`0` lost, `0` gained,
  `0` `batched_nets` differences). A 120-seed paged-scratch probe also matched `0/120`
  differences.
- **Catch2 regression tests** in `tests/test_rnd_endgame.cpp`:
  - `second_chance_parallel` matches default `wide_batch` sessions, routed counts and
    `batched_nets` on both contested cases (`seed = 77` pass-2 partial re-queue and
    `seed = 230` pre-trim bounding-box retry) and stays bit-identical across `1`, `4`,
    `8` and `16` threads.
  - `repair_rnd_fragments` skips dynamically occupied seam cells, taps an already-routed
    multi-pad component, falls back to `B.Cu` when `F.Cu` is walled off at the seam,
    and closes an exact-clearance channel live during `run()` (`"RND portal joins added 1 connections"`),
    with `copper_connected()`, zero `verify_routes()` errors and bit-identical sessions
    across `1`, `4`, `8` and `16` threads.
  - Suites `[rnd_endgame],[rnd_tree],[golden],[cli],[router]` passed: **344 test cases,
    110,986 assertions, zero warnings**.
- **Default-mode parity vs `origin/main` (`e59f0390`)**: three synthetic boards
  (`synth_2L_contested`, `synth_2L_wide`, `synth_4L_dense`) produced byte-identical
  `.ses` output against `origin/main` across `1`, `4`, `8` and `16` threads.
- **Changed-line C++ coverage (`llvm-cov-18`)** vs `origin/main`: `358/379` (`94.46%`)
  in `src/router_endgame.cpp` and `13/13` (`100.00%`) in `src/router_negotiate.cpp`,
  for **`371/392` (`94.64%`)** overall.

Live `video-4x`, `video-8x`, 29-board KiCad 10.0.9 checks and exclusive-PC Step M2
timing were not run in this pass because they require `route.lock` and an exclusive PC
slot. Item 81 stays `in progress` until those PC checks run.
