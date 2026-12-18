# Item 81 — the first MC9 route changes

[PR #262](../2026-12-16_mc9-rnd-switches/tables.md) found three boards with fewer connections after the parallel endgame.
The counter showed two deferred conflicts on `interf_u`.
It showed zero on the other two boards.

## First difference on each board

The serial endgame selects the net with the fewest connections.
It then gives priority to the largest conflict count.
The negotiation order breaks a tie.
The old parallel endgame selected nets with separate copper areas.
It committed the results by net index.
A net with a lower priority can take a path before the next serial net.

| Board | First difference in the endgame | Serial order | Old waves |
|---|---|---:|---:|
| `interf_u` | Wave 1 deferred `/MA4`. It committed `/PC-A11` before `/MA5`. | 198 | 197 |
| `kit-dev-coldfire-xilinx_5213` | Wave 3 committed `/ALLPST` before `/PST3`. | 534 | 533 |
| `orangecrab_ext_pll` | Wave 1 committed `RAM_WE#` after `RAM_D11`. The serial order selected `RAM_D8` next. | 547 | 544 |

The table gives final KiCad connection counts from #262.
The traces show the first different decision.
They do not prove that one decision alone caused each final loss.

- On `interf_u`, the serial order kept `/8MH-OUT` complete. Wave 2 lost its connection.
  Wave 5 deferred `/WR-` and kept `/MA4`. The serial order gave `/WR-` priority.
  The default second chance recovered `/PROG-` on a retry in pass 1.
  The old waves left it open.

- On coldfire, wave 3 lost the connection on `/ALLPST`. The serial order kept it at step 8.
  Wave 19 kept one of the two connections on `/QSPI_DIN`. The serial order kept two at step 22.
  Both endgames finished with 525 connections. Only the default router completed the board.

- On `orangecrab_ext_pll`, wave 1 removed the connection on `RAM_WE#` and one on `Net-(C29-Pad2)`.
  The serial endgame did not need to touch these nets.
  The router counted 536 connections after the serial endgame and 533 after the old waves.
  The final router counts were 552 and 549 of 740. The KiCad scores exclude five connections.

## Controls

[The trace data](traces.json) contain the events from commit `8f44be78` with [this diagnostic patch](trace.patch).
The patch does not change the production binary.
The prefixes `i`, `c` and `o` identify the three boards in table order.

| Suffix | Options | Control |
|---|---|---|
| `def` | Default | Serial endgame and wide-batch second chance |
| `pe` | `--parallel-endgame` | Old MC9 waves in both phases |
| `sc` | `--parallel-endgame` | `MC9_WIDE_SC=1` selects only the default second chance |

All six `def` and `pe` session hashes match #262.
On each board, `sc` produced the same session as `pe`.
A change to the second chance alone did not recover the lost connections.

The events use tab separators.

- `PICK` gives the wave number and the selected nets.
- `EG` gives the serial step or wave, net, previous conflict count, retained connections and board total.
- `DEFER` gives the wave and the rejected net.
- `WIDE` gives the initial pass, current pass and candidate nets.
- `SC` adds the wave number before those nets.
- `KEEP` gives the initial pass, current pass, net, retained connections and board total for the primary second chance attempts.
  The trace excludes the separate reverse-clearance retry loop.

## Replay of the traces

Use a separate checkout at `8f44be78`.
Apply the diagnostic patch with `git apply --unidiff-zero`.
Build the Release binary.
Use the DSN files from #262 and the options from `project_rules` in `tools/kicad_roundtrip.py`.

Use `--threads 32`.
Set the control variable only for its row.
Collect the events from standard error.
Compare the session SHA-256 values with the trace data.

Lee's PC used an AMD Ryzen 9 9950X3D2 with 16 cores and 32 threads.
The build used AMD Clang 24.0.0git, Ninja and Release options `-O3 -DNDEBUG -ffp-contract=off`.
The trace binary SHA-256 was `2a147812cc5d1134559bd8d34366a69106b3eba5da51d26c7fa92aaaa78ed3d4`.
The PC was in use. All runs used ordinary pages. These results give no speed data.

## Check of the change

Commit `80d40080` changed only the opt-in endgame and its regression test.
The test failed before the change. The old code first committed net 1 on the synthetic board.
The serial order first selected net 23.
The revised endgame matched each serial decision and the final session.

The MC9 tests check clearance with `verify_routes()` and continuity with `copper_connected()`.
They also compare sessions and work at different thread counts.
The [LLVM counts](coverage.tsv) cover 37 of 39 executable lines that changed in `src/router_endgame.cpp`.
The two lines without hits handle a final conflict after the search window check.
The coverage build used Clang with `-fprofile-instr-generate -fcoverage-mapping -O1 -g` on this file.
The test filter was `[rnd_endgame]`.

## First portal control on synthetic `video-4x`

The [phase data](portals-10.0.8.json) separate portal guidance from the choice of endgame.
All three runs requested 32 threads. The scratch limit gave each run nine workers.
The board has 5,832 connections.

| Run | Global routing | Portals | Endgame | KiCad | Routed | New DRC |
|---|---|---:|---|---|---:|---:|
| `global` from #262 | Yes | 0 | Default | 10.0.9 | 5,520 | 0 |
| `control` | Yes | 492 | Default | 10.0.8 | 5,513 | 0 |
| `old` from #262 | Yes | 492 | Old waves | 10.0.9 | 5,462 | 0 |

The control used `--global-route --rnd-decompose` and `MC9_SERIAL=1` in the diagnostic build.
It kept the four regions and all 492 portals. It used zero MC9 waves.
The control and the old waves had the same search counts and expansion counts in each phase before the endgame.

Global routing alone used 25,117,257 global expansions. The portals changed this count to 20,101,549.
The first negotiation pass also changed from 5,992 to 5,981 searches.

With the default endgame, portal guidance lost seven connections.
With these portals, the old waves lost 51 more.
These differences apply to this sequence of changes. They do not predict a fixed loss for a different endgame.

The router and KiCad counts agree on all three runs.
The control had 183 DRC errors before and after routing. No new error appeared.

## Earlier checks with KiCad 10.0.8

The [results](results-10.0.8.json) give the binary, input and session hashes for each run.
The input hash covers the DSN.
The router used the project rules from #262 and ordinary pages.
The original DSN files retain the same header for all thread counts.
The PC was in use.

I used the signed KiCad 10.0.8 Windows package in a separate directory.
Its SHA-256 was `5652b9ed52fca4aa63ec2ec61c8bfd4fab4f6a2fbfdb441def2972b0e9b2dfc7`.
I checked the versions of `pcbnew`, `kicad-cli` and each DRC report.

I used the import, DRC, new violation and score functions in `tools/kicad_roundtrip.py`.
The reference scores came from #262 with KiCad 10.0.9.

With `--rnd-decompose`, the three boards recovered all five lost connections at 16 threads.
The coldfire and orangecrab sessions matched the default sessions in #262.
The `interf_u` session used 85 vias. The default session used 86.

## Qualification with KiCad 10.0.9

Lee specified KiCad 10.0.9 for all further checks.
The results above retain their original versions.
The new checks verify the version of `kicad-cli`, the version of the `pcbnew` module and the version in each DRC report.
Both tools use the installation at `C:\Program Files\KiCad\10.0\bin`.
The router executable and its options stay the same.

The [new runs](results.json) include fresh routes for all three boards with `--rnd-decompose` at 16 threads.
Each session hash, search count and expansion count matched the earlier run.
KiCad 10.0.9 gave the same connection counts and zero new DRC violations.
The orangecrab board retained 205 original errors.

I imported the control session again with KiCad 10.0.9.
The [portal comparison](portals.json) now uses KiCad 10.0.9 for all cases.
The control kept 5,513 connections and all 183 original DRC errors. It added no errors.
The seven lost connections still prevent qualification of this portal control.

## Second chance on incomplete nets

The [first change](results.json) reached 25 of the 29 boards at 16 threads.
The same build repeated the three boards from #262 at eight threads.
The session hashes, search counts and expansion counts on those boards agreed at both thread counts.

This check exposed a new loss on `fb_t2q_human`.
KiCad scored 116 of 139 connections. The default router completed 118.
Two other boards, `fb_t2q_fresh` and `fb_t2q_pairs`, each gained one connection.
These gains do not compensate for a loss on another board.
I stopped the check of this build and changed the second chance.

The [diagnostic patch for `80d40080`](second-chance.patch) records [three runs](second-chance.json) on `fb_t2q_human`.
The suffixes and trace fields follow the first control above.
All three runs made the same 47 endgame decisions.
The first change and the default router each kept 102 connections at that point.

In pass 1, wave 2 kept `SDQS0P` before wave 4 kept `SDQ12`.
The default batch kept these nets in the opposite order.
Wave 5 then kept `SA3`. The default batch kept `SCS0` at the same count of 105.
The parallel second chance deferred no conflicts on this board.

With the first change, the router completed 116 connections.
The control with only the default second chance restored 118 connections and the default session hash.
Each session hash matches the hash from its KiCad check.

Commit `672b6319` separates the search order from the commit order.
A batch takes all incomplete nets in a hard pass or up to 16 in a penalised pass.
Soft keep-away partners use different batches.
Spatial waves within a batch use the same copper.
The router then checks the results in batch order and retries conflicts.

A synthetic two-layer board with 25 nets reproduced a loss with the first change.
The default router completed 34 connections. The first change completed 33.
The second change completed all 34 and matched the default session.
The test checks clearance and connectivity and compares the sessions at 1, 8 and 16 threads.

The [new LLVM counts](batch-coverage.tsv) cover 111 of the 113 executable lines that changed from `8f44be78`.
The MC9 tests missed two lines for a final conflict.
CTest first reported 1,013 passes. I excluded the live results from that run because I did not hold the shared lock.
After the extra budget checks, all 960 offline C++ cases passed.
The 26 MC9 tests passed with 7,816 assertions.

The budget test puts two incomplete nets in separate batches with a soft keep-away rule.
With zero budget, the router must record both denials in pass 2.
With one expansion available, both seeded searches start and spend zero expansions.
The first whole-net search in pass 3 spends the budget. The router denies the next batch.

One CTest case ran a temporary coldfire board while another worker ran `ulx3s`.
The tests used different files. No item 81 board result came from this CTest case.
The results exclude all times.

## Small regression gate

The [gate results](small-gate.json) use the executable from `672b6319` and KiCad 10.0.9.
The merge of `5e76d9db` changed only documents.
I checked the five demos and the three synthetic rule cases from the `kicad-roundtrip` job.
The default router passed `tools/ci_regression.py`. All eight cases had zero new DRC violations.

I ran `tools/determinism.py` with project rules for the default router, `--rnd-decompose` and `--parallel-endgame`.
Each check compared two runs at 32 threads with one run at one thread.
All 24 checks matched the session hash, routed count, search count and expansion count.
The opt-in switches gave the same results as each other.
Only `interf_u` changed its session from the default.

## Checks of both changes

The [batch results](batch.json) use router commit `672b6319`.
I used the input files and project rules from #262 for each board that it tested.
The checks compare the DSN and project file hashes before the comparison of the sessions.
The default reference comes from #262 except where the table specifies a different reference.
The PC was in use. All checks used ordinary pages and KiCad 10.0.9.

I rebuilt the executable at `a02a4641` after the merge of `9ef908fa`.
Only two bytes in the linker timestamp differed at offsets 128 and 129.
The checks kept the executable from `672b6319` throughout.

The new second chance restored both lost connections on `fb_t2q_human` and matched the default session.
The `interf_u` session kept 198 connections and used 83 vias. The default session used 86.

The synthetic `video-4x` run with `--rnd-decompose` used four regions and selected 492 portals.
The router used nine workers with a request for 16 threads.
Without `--global-route`, the tree affects wave selection. The router does not use the portals as corridor waypoints.
KiCad counted 183 errors before and after the run.

| Synthetic board | Options | Reference | Reference count | Routed | New DRC |
|---|---|---|---:|---:|---:|
| `video-4x` | `--rnd-decompose` | Default | 5,650 | 5,653 | 0 |
| `video-4x` | `--rnd-decompose --global-route` | `--global-route` | 5,520 | 5,513 | 0 |
| `video-8x` | `--rnd-decompose` | Default at `672b6319` | 11,197 | 11,194 | 0 |

## All 29 benchmark boards

The table compares the [default and RND runs in #262](../2026-12-16_mc9-rnd-switches/results.json) with the new RND run at 16 requested threads.
The connection counts come from KiCad 10.0.9.

The last column compares the session SHA-256 with the default.
The waves and expansions refer to the new RND run.
The PC was in use. The figures exclude all times.

All 29 boards matched their default counts. KiCad counted 6,735 of 7,523 connections in each set.
The router counted 6,848 in each set. It includes connections to pads outside the board.

No board had a new DRC violation. The verifier rejected no net.
The new RND run used 5,176,301,474 expansions against 5,101,172,977 by default.

The new order recovered the five losses on the three boards from #262.
It also lost the 13 gains that the old waves made on seven other boards.
These seven boards now match the default sessions.
Only the session on `interf_u` changed from the default.

None of these boards triggered a region split.
The test used `--rnd-decompose`. It did not repeat all the combinations from #262.
Both switches select the same endgame. The separate small checks above exercise each switch.

| Suite | Board | Total | Default | #262 RND | RND | New DRC | Waves | Expansions | Default SES |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| demos | StickHub | 226 | 222 | 222 | 222 | 0 | 21 | 8840897 | Yes |
| demos | complex_hierarchy | 112 | 112 | 112 | 112 | 0 | 0 | 1029658 | Yes |
| demos | ecc83-pp | 20 | 20 | 20 | 20 | 0 | 0 | 51955 | Yes |
| demos | interf_u | 200 | 198 | 197 | 198 | 0 | 40 | 35277166 | No |
| demos | kit-dev-coldfire-xilinx_5213 | 534 | 534 | 533 | 534 | 0 | 55 | 253359970 | Yes |
| demos | multichannel_mixer-unrouted | 160 | 160 | 160 | 160 | 0 | 0 | 4342918 | Yes |
| demos | pic_programmer | 125 | 125 | 125 | 125 | 0 | 0 | 3247439 | Yes |
| demos | video | 1458 | 1432 | 1432 | 1432 | 0 | 181 | 1054117361 | Yes |
| krt | cap_chain | 4 | 4 | 4 | 4 | 0 | 0 | 3252 | Yes |
| krt | esp_prog | 46 | 45 | 45 | 45 | 0 | 6 | 880948 | Yes |
| krt | fb_t2q_fresh | 139 | 115 | 117 | 115 | 0 | 103 | 156926755 | Yes |
| krt | fb_t2q_human | 139 | 118 | 121 | 118 | 0 | 133 | 128389833 | Yes |
| krt | fb_t2q_pairs | 139 | 115 | 117 | 115 | 0 | 103 | 156926755 | Yes |
| krt | fb_t2q_pairs2 | 139 | 118 | 120 | 118 | 0 | 104 | 117297234 | Yes |
| krt | flat_hierarchy | 127 | 127 | 127 | 127 | 0 | 0 | 5283358 | Yes |
| krt | glasgow_revC | 811 | 742 | 743 | 742 | 0 | 107 | 224697007 | Yes |
| krt | haasoscope_pro_max_test | 544 | 334 | 334 | 334 | 0 | 295 | 2045448329 | Yes |
| krt | lvds_converter_dualclk | 54 | 54 | 54 | 54 | 0 | 0 | 1547820 | Yes |
| krt | orangecrab_ext_pll | 735 | 547 | 544 | 547 | 0 | 220 | 250819170 | Yes |
| krt | qfn_csi_underpad_diff | 4 | 4 | 4 | 4 | 0 | 0 | 1511886 | Yes |
| krt | qfn_diffpair_escape | 1 | 1 | 1 | 1 | 0 | 0 | 4 | Yes |
| krt | qfn_interior_pads | 3 | 3 | 3 | 3 | 0 | 0 | 38 | Yes |
| krt | qfn_underpad_coupling | 0 | 0 | 0 | 0 | 0 | 0 | 0 | Yes |
| krt | rp2350_fpga_eensy_prePlane | 227 | 181 | 182 | 181 | 0 | 60 | 109600380 | Yes |
| krt | sonde_u | 66 | 66 | 66 | 66 | 0 | 0 | 1221785 | Yes |
| krt | splitflap_driver | 201 | 201 | 201 | 201 | 0 | 0 | 9764432 | Yes |
| krt | tigard | 290 | 290 | 290 | 290 | 0 | 0 | 16381098 | Yes |
| krt | ulx3s | 827 | 689 | 691 | 689 | 0 | 339 | 582164333 | Yes |
| krt | watchy | 192 | 178 | 178 | 178 | 0 | 27 | 7169693 | Yes |

## Portal guidance fails the quality requirement

The `new` run in the [phase data](portals.json) uses both RND and global routing at 16 threads.
The control and both wave implementations use the same 492 portals.
All three runs agree on searches and expansions in each phase before the endgame.
The new router produced the exact session of the control with the default endgame.
The endgame changes recovered the difference of 51 connections. They did not recover the other seven.

The [net counts](portal-nets.json) explain the difference of seven.
Against global routing alone, 165 nets lost 189 connections and 157 nets gained 182.
Of these nets, 151 became incomplete and 150 became complete.
The table in the file gives the missing connections on each net that changed.
The router counts agree with the KiCad totals in all four runs.

The portal waypoints change the coarse corridors before negotiation starts.
The test shows a change across many nets. It does not identify a single illegal portal.
The production router uses the waypoints for guidance. It does not route independent copper fragments and join them at the portals.
This combination fails the no-loss requirement with zero new DRC violations.

Another worker ran `python_visual_report` during this route.
That test used other demo boards and separate temporary files.
The DSN, board and project bytes matched the inputs from #262.
The router wrote its own session and report. The session matched the independent control byte for byte.

The visual report test finished before the import and both DRC checks.
Both KiCad 10.0.9 reports identified the correct boards and listed 183 violations.
The comparison found no new violations. The results exclude all times.

## Synthetic `video-8x` reference

The default router from `672b6319` ran at 32 requested threads with eight workers.
The synthetic board SHA-256 was `a5960e6a84aa336b0d17e7ae2c4f24459399739bfc385e2554b934366fea69cb`.
KiCad 10.0.9 counted 11,197 of 11,664 connections. The router counted 11,196.
The board had 215 DRC errors before and after the run. The comparison found no new error.

The stripped DRC report stops at 499 open items. This list cannot supply the total.
The score uses KiCad connectivity before and after the route.

I checked the total independently with `parse_dsn_sexpr` from `tools/native_roundtrip_check.py`.
The DSN contains 16,368 pins on 4,704 nets.
Each net needs one fewer connection than its pin count. This gives 11,664 connections.

The [open connections](video-8x-opens.json) identify the difference.
The routed DRC report lists 467 unconnected items. The router reports 468 missing connections.
Both reports identify 401 incomplete nets.

I compared the net names after I converted `{slash}` in the DSN names to `/`.
Only `T08_+5V` differed. KiCad counted three missing connections on it and the router counted four.
The quality check compares each count with its own reference.

## RND fails the quality requirement on synthetic `video-8x`

At 16 requested threads, the router used eight workers, eight regions and 1,048 portals.
The global router was off. The portals did not guide any coarse corridor.

KiCad scored 11,194 connections. The router counted 11,193.
Both counts fell by three. The difference on `T08_+5V` stayed the same.
KiCad 10.0.9 found 215 DRC errors before and after the run and no new error.

The [phase and net data](split-changes.json) compare RND alone with the default on both synthetic boards.
The first 23 phases match on searches, expansions, coarse expansions and conflict counts.
The first difference in work occurs in the endgame.
Both runs on `video-8x` processed 1,227 nets with conflicts and kept the clean parts of 545.
The RND endgame discarded 1,401 results and the second chance deferred 99.

On `video-8x`, 12 nets lost 13 connections and 10 nets gained 10.
The net `T08_//PCWR` lost two. Each net change agrees with the routed KiCad reports.
Both runs kept the same 215 violation signatures.
On `video-4x`, one net lost one connection and four nets gained four.

The phase totals do not establish the first different route on `video-8x`.
The next diagnostic needs the net and the candidate copper at each commit and each reverse clearance retry.
The quality loss alone prevents qualification. The shared PC cannot supply a speed result.

## Live checks before the C10 change

The [test results](live-27d23095.json) cover 343 cases in seven groups.
The binaries came from `27d23095`. The test files came from `831c1fbf`.
I compared the hashes of both binaries before the checks.

I held the shared lock until the last child process in each group stopped.
All 343 cases passed without skips. These results replace the earlier live CTest results.

Each group checked the KiCad CLI and the Python module for version 10.0.9.
The tests used `KR_REQUIRE_LIVE=1` and the full paths to `hyperroute` and `kr_tests`.
For the Linux demo paths, the launcher used the Windows demo directory.
The IPC tests used a separate copy of `kicad-python` 0.9.3.

The plugin test ran without the editor.
The launcher intercepted only the call to register the action at import.
It checked the registration argument and restored the original method.
The tests used the actual board reader, writer and live route function.
I did not check the editor window.

## Check against C10

I merged `2b7a1377` into the branch at `1298b516`.
The [C10 results](c10.json) identify the router, test binary and KiCad harness by SHA-256.
I kept the earlier results separate.
The PC was in use. The checks used ordinary pages and exclude all times.

The [small gate](small-gate-c10.json) passed on five demos and three synthetic rule cases.
I checked the default router, RND and the parallel endgame separately.
All 24 checks matched the session hash, routed count, expansion count and search count at 1 and 32 threads.
The two switches gave the same results on these cases.

For the 29 boards I used `--rnd-decompose --threads 16` with the same project rules as before.
Each group checked the CLI and the Python module for KiCad 10.0.9.
Both DRC reports for each board identified version 10.0.9.
I compared violation signatures and their counts before and after each route.
All boards kept the same violations. No board had a new violation.

The [C10 reference](../2026-12-17_c10-final-access/results.json) supplies the default counts, session hashes and expansions from `pc/0027` and `krt-boards/0020`.
The DSN bodies matched after I excluded the first line with the file path.
The board, project and rule files matched those from the previous RND checks.
The last column compares the session SHA-256 with the C10 default.

KiCad counted 6,743 of 7,523 connections in each set. The router counted 6,856 in each set.
The counts matched on each board. The verifier rejected no net.

Only `interf_u` changed its session. It used 83 vias against 86 by default.
RND used 5,184,258,051 expansions. The default used 5,109,129,554.

C10 ran its recovery after vias on ten boards.
RND kept the eight additional connections from C10.
It kept two each on `video`, `ulx3s` and `haasoscope_pro_max_test` and one each on `glasgow_revC` and `orangecrab_ext_pll`.
None of the 29 boards triggered a region split.

| Suite | Board | Total | Default | RND | New DRC | Default expansions | RND expansions | Default SES |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| demos | StickHub | 226 | 222 | 222 | 0 | 8840897 | 8840897 | Yes |
| demos | complex_hierarchy | 112 | 112 | 112 | 0 | 1029658 | 1029658 | Yes |
| demos | ecc83-pp | 20 | 20 | 20 | 0 | 51955 | 51955 | Yes |
| demos | interf_u | 200 | 198 | 198 | 0 | 32889047 | 35277166 | No |
| demos | kit-dev-coldfire-xilinx_5213 | 534 | 534 | 534 | 0 | 251654514 | 253359970 | Yes |
| demos | multichannel_mixer-unrouted | 160 | 160 | 160 | 0 | 4342918 | 4342918 | Yes |
| demos | pic_programmer | 125 | 125 | 125 | 0 | 3247439 | 3247439 | Yes |
| demos | video | 1458 | 1434 | 1434 | 0 | 1003230893 | 1057598784 | Yes |
| krt | cap_chain | 4 | 4 | 4 | 0 | 3252 | 3252 | Yes |
| krt | esp_prog | 46 | 45 | 45 | 0 | 880948 | 880948 | Yes |
| krt | fb_t2q_fresh | 139 | 115 | 115 | 0 | 155665937 | 157028325 | Yes |
| krt | fb_t2q_human | 139 | 118 | 118 | 0 | 127439869 | 128496714 | Yes |
| krt | fb_t2q_pairs | 139 | 115 | 115 | 0 | 155665937 | 157028325 | Yes |
| krt | fb_t2q_pairs2 | 139 | 118 | 118 | 0 | 117590150 | 117715859 | Yes |
| krt | flat_hierarchy | 127 | 127 | 127 | 0 | 5283358 | 5283358 | Yes |
| krt | glasgow_revC | 811 | 743 | 743 | 0 | 221899740 | 224777824 | Yes |
| krt | haasoscope_pro_max_test | 544 | 336 | 336 | 0 | 2043969527 | 2045963913 | Yes |
| krt | lvds_converter_dualclk | 54 | 54 | 54 | 0 | 1547820 | 1547820 | Yes |
| krt | orangecrab_ext_pll | 735 | 548 | 548 | 0 | 249558079 | 251805884 | Yes |
| krt | qfn_csi_underpad_diff | 4 | 4 | 4 | 0 | 1511886 | 1511886 | Yes |
| krt | qfn_diffpair_escape | 1 | 1 | 1 | 0 | 4 | 4 | Yes |
| krt | qfn_interior_pads | 3 | 3 | 3 | 0 | 38 | 38 | Yes |
| krt | qfn_underpad_coupling | 0 | 0 | 0 | 0 | 0 | 0 | Yes |
| krt | rp2350_fpga_eensy_prePlane | 227 | 181 | 181 | 0 | 109520446 | 109617208 | Yes |
| krt | sonde_u | 66 | 66 | 66 | 0 | 1221785 | 1221785 | Yes |
| krt | splitflap_driver | 201 | 201 | 201 | 0 | 9764432 | 9764432 | Yes |
| krt | tigard | 290 | 290 | 290 | 0 | 16381098 | 16381098 | Yes |
| krt | ulx3s | 827 | 691 | 691 | 0 | 578768234 | 584310898 | Yes |
| krt | watchy | 192 | 178 | 178 | 0 | 7169693 | 7169693 | Yes |

The [live results](live-c10.json) cover all 350 cases in 23 entries at `1298b516`.
All passed without skips. Each group held the shared lock until the last child process stopped.
I used the same headless plugin setup as before C10.
The Release build also passed 982 offline C++ tests, 45 brief tests and 123 option checks.

## Check against item 172

I merged `b8630592` into the branch at `509c8294`.
The [results](v172.json) use the same 29 input files and options as the C10 check.
I checked each DSN body against the [item 172 reference](../2026-12-17_glasgow-transition/results.json).
The reference uses `pc/0028` and `krt-boards/0021`.
The checks used ordinary pages on the shared PC and exclude all times.

KiCad 10.0.9 counted 2,805 of 2,835 connections on the demos and 3,940 of 4,688 on the KRT boards.
RND matched all 29 default counts. The router counted 6,857 connections in each set.
The checks found zero new violations. The verifier rejected no net.

Only `interf_u` had a different session from its default.
RND used 5,184,245,498 expansions. The default used 5,109,117,001.

These three rows replace the C10 rows above for the item 172 comparison.
The other 26 boards kept their session hashes, connection counts and expansions in each configuration.

| Suite | Board | Total | Default | RND | New DRC | Default expansions | RND expansions | Default SES |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| krt | glasgow_revC | 811 | 745 | 745 | 0 | 221876514 | 224754598 | Yes |
| krt | haasoscope_pro_max_test | 544 | 336 | 336 | 0 | 2043978323 | 2045972709 | Yes |
| krt | ulx3s | 827 | 691 | 691 | 0 | 578770111 | 584312775 | Yes |

The [small gate](small-gate-v172.json) passed on all eight cases.
All 24 determinism checks passed at 1 and 32 threads.
The Release build passed 987 offline C++ tests, 45 brief tests and 123 option checks.

The [live results](live-v172.json) cover 351 cases in 23 entries. All passed without skips.
The checks used the same lock and headless plugin setup as the C10 checks.

The separate Windows run of `test_tools.py` passed 256 cases and skipped seven.
The live checks covered the two cases that needed KiCad.
Four other cases need POSIX process control. One needs an executable script as the router.

## Synthetic split checks on 18 December 2026

The [results](v172.json) use the router from `509c8294` and the harness at `cd98137d`.
The two commits differ only in documents and results.
The tests used the same DSNs and project rules as the earlier runs.
I checked the KiCad CLI, the Python module and each DRC report for version 10.0.9.
The PC was in use. The checks exclude all times.

The table gives the results at 16 requested threads.
Each row kept the original violation signatures and their counts.
KiCad and the router agreed on every net in each comparison.
The [changes by net and phase](split-v172.json) compare each run with its control.
A positive change means that the router completed more connections on that net.

| Synthetic board | Options | Workers | Connections | Vias | Expansions | New DRC |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `video-4x` | Default | 9 | 5,650/5,832 | 4,810 | 5,638,682,057 | 0 |
| `video-4x` | RND | 9 | 5,659/5,832 | 4,837 | 6,408,665,363 | 0 |
| `video-4x` | Global routing | 9 | 5,520/5,832 | 4,574 | 2,936,128,846 | 0 |
| `video-4x` | Global routing and RND | 9 | 5,513/5,832 | 4,887 | 3,846,582,361 | 0 |
| `video-8x` | Default | 8 | 11,197/11,664 | 10,761 | 8,849,250,835 | 0 |
| `video-8x` | RND | 8 | 11,194/11,664 | 10,714 | 9,908,450,351 | 0 |

RND used four regions and 492 portals on synthetic `video-4x`.
Without global routing, ten nets gained one connection each. Only `T01_/buspci.sch/P_AD23` lost one.
The first 23 phases matched the default on searches, expansions, coarse expansions and conflicts.
The first difference in work occurred in the endgame.

The [comparison with `672b6319`](split-history.json) shows six more connections with RND alone.
The new recovery after vias used 377 searches and 10,629,657 expansions. The old run had no such phase.
The phase counts matched through the layer change reroute.

With global routing, the first difference in work occurred in the global route phase.
The portals changed the coarse expansions from 25,117,257 to 20,101,549.
The final routes gained 182 connections on 157 nets and lost 189 on 165 nets.
The loss of seven still fails the quality requirement.

The global route session without portals matched the earlier session.
With portals, the session differed from the earlier portal control on two nets, `T02_GND` and `T02_/X_DONE`.
The layer change reroute used 32 fewer expansions. The final session had one more via.
The open connections on each net stayed the same.

On synthetic `video-8x`, RND used eight regions and 1,048 portals without global routing.
The first 23 phases again matched the default. The endgame was the first phase with different work.

Ten nets gained ten connections. Twelve nets lost 13 connections. The net `T08_//PCWR` lost two.
The loss of three still fails the quality requirement.

Both sessions on synthetic `video-8x` matched their respective sessions from `672b6319`.
After item 172, the router and KiCad both counted three opens on `T08_+5V` in each session.

The old router counted four. Only the count changed on this net.
The default had 467 opens on 401 nets. RND had 470 opens on 404 nets.

The stripped DRC list cannot supply the total.
The checks used the connectivity score and the 11,664 connections from the DSN.
The first different commit on this board remains unknown.
The phase totals alone cannot identify it.

RND gave the same session SHA-256 at 1, 8 and 16 requested threads on each synthetic board.
Searches, expansions, vias, connection counts and work after via reduction also matched.
The router used 1, 8 and 9 workers on synthetic `video-4x`.
It used 1, 8 and 8 workers on synthetic `video-8x`.
KiCad 10.0.9 found zero new violations in all ten runs.

## Check after item 97 on 18 December 2026

Commit `51cc898c` includes main at `617713f7`.
The [29 results](v97.json) use the same DSN files and project rules as the item 172 checks.
I compared the DSN bodies with the [item 97 controls](../2026-12-18_item97-geometry/results.json).
The comparison excludes the export path on the first line.
Each group checked the KiCad CLI and Python module for version 10.0.9.
I checked this version in both DRC reports for each board.

RND matched all 29 default counts and 28 default sessions at 16 requested threads.
KiCad scored 6,745 of 7,523 connections in each set. The router counted 6,857 in each set.
KiCad retained all 977 violations and found no new violation.
Only `interf_u` changed its session against the default. RND used 83 vias there against 86.

Every RND session matched the RND run at `509c8294`.
The searches, expansions, vias, connection counts and work after via reduction also matched on all 29 boards.
RND used 5,184,245,498 expansions against 5,109,117,001 by default.
The PC was in use. The checks exclude all times.

The [small gate](small-gate-v97.json) passed all eight regression cases and 24 determinism checks.
The Release build passed 996 offline C++ tests.
The 26 MC9 tests passed 7,816 assertions.
All 46 brief tests, 15 workflow tests and 123 option checks passed.

The [live checks](live-v97.json) covered 195 cases in 11 entries. All passed without skips.
They used the same headless plugin setup and the same lock as the C10 checks.

The Windows run of `test_tools.py` used KiCad Python 10.0.9 and `KR_REQUIRE_LIVE=1`.
It passed 262 cases and skipped five. Four need POSIX process control. One needs an executable script as the router.

## Checks after items 91, 173 and 105 on 18 December 2026

Commit `62696d29` includes main at `9ae50b88`.
The Release build passed 1,003 offline C++ tests.
The 26 MC9 tests passed 7,816 assertions.
All 46 brief tests, 15 workflow tests and 133 option checks passed.

The [small gate](small-gate-v91.json) passed all eight regression cases and 24 determinism checks.
The export path on the first line changed in each DSN. All eight DSN bodies matched the item 97 checks.
All session hashes, searches, expansions and connection counts matched the previous checks for the same options.

The [live checks](live-v91.json) passed 118 cases without skips.
They covered via conversion, board edges, incremental routes, power planes, native boards, fabrication rules and the Copperhead microboards.
The checks used the same lock and KiCad 10.0.9 version checks as the item 97 tests.

The [board results](v91.json) cover each switch separately on all 29 boards.
I also used the two switches together on `interf_u`, `kit-dev-coldfire-xilinx_5213`, `orangecrab_ext_pll` and `fb_t2q_human`.
Each run requested 16 threads and used the same inputs and rules as the previous checks.
The PC was in use. The checks exclude all times.

Both switches gave the same sessions, searches, expansions, vias and connection counts on each board.
The two switches together matched each switch alone on all four boards.
The 29 RND sessions also matched the runs at `51cc898c`.
No board in this set triggered a region split.

Each switch matched all 29 default counts and 28 default sessions.
Only `interf_u` differed from the default. It used 83 vias against 86.
KiCad counted 6,745 of 7,523 connections in each full set. The router counted 6,857.

All 62 runs kept the original violation signatures and their counts. KiCad 10.0.9 found zero new violations.

## Separate checks for the region tree at `62696d29`

The [nine synthetic runs](v91.json) used the same Release binary as the 62 runs above.
The harness at `e634be36` differs from `62696d29` only in documents and results.
The checks used KiCad 10.0.9, ordinary pages and 16 requested threads on the shared PC.
The router used nine workers on synthetic `video-4x` and eight on synthetic `video-8x`.
Each run kept every original violation and added none.

| Synthetic board | Options | Regions | Portals | Connections | Vias | Expansions |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `video-4x` | Default | 0 | 0 | 5,650/5,832 | 4,810 | 5,638,682,057 |
| `video-4x` | Parallel endgame | 0 | 0 | 5,659/5,832 | 4,837 | 6,440,051,839 |
| `video-4x` | RND | 4 | 492 | 5,659/5,832 | 4,837 | 6,408,665,363 |
| `video-4x` | Both switches | 4 | 492 | 5,659/5,832 | 4,837 | 6,408,665,363 |
| `video-4x` | Global routing | 0 | 0 | 5,520/5,832 | 4,574 | 2,936,128,846 |
| `video-4x` | Global routing and RND | 4 | 492 | 5,513/5,832 | 4,887 | 3,846,582,361 |
| `video-8x` | Default | 0 | 0 | 11,197/11,664 | 10,761 | 8,849,250,835 |
| `video-8x` | Parallel endgame | 0 | 0 | 11,194/11,664 | 10,714 | 10,385,818,651 |
| `video-8x` | RND | 8 | 1,048 | 11,194/11,664 | 10,714 | 9,908,450,351 |

The [phase and net comparisons](split-v91.json) matched all three comparisons from `509c8294`.
Each of the six common runs kept its previous session, connection counts, vias, searches and expansions.
I did not repeat the 1 and 8 thread runs on this build.

Without global routing, the parallel endgame alone gave the same session as RND on each board.
Both switches together also matched RND on synthetic `video-4x`.
The tree changed the work in the endgame.
Without the tree, the endgame needed 36 more searches and 31,386,476 more expansions on the smaller board.
It needed 598 more searches and 477,368,300 more expansions on the larger board.

The loss of three connections on synthetic `video-8x` occurs even without the tree or portals.
The next check must compare the copper at each commit and each reverse clearance retry in the shared parallel path.
The loss of seven with global routing on synthetic `video-4x` also persists.
Both switches stay off by default. These results give no speed comparison.

## Check after items 100 and 101 on 18 December 2026

Commit `2e4c9978` includes main at `d3527a1a`.
The new checks for net limits and the new layout reuse option do not apply to the MC9 commands.
The changes did not touch either endgame or the KiCad harness.

The Release build passed 1,027 offline C++ tests, 46 brief tests, 15 workflow tests and 136 option checks.
The [small gate](small-gate-sync81.json) passed all eight regression cases and 24 determinism checks.
The eight DSN bodies and all session hashes, scores, searches and expansions matched the checks at `62696d29`.
The [live checks](live-sync81.json) passed 70 cases without skips.
They covered via conversion, placement, incremental routes and native boards.

The [four RND checks](sync81.json) used the same DSNs and 16 requested threads.
Each matched its session, counts, vias, searches and expansions from `62696d29`.
KiCad 10.0.9 found zero new violations.
The other 25 boards and the synthetic split cases retain their results and hashes from `62696d29`.
The PC was in use. These checks exclude all times.
