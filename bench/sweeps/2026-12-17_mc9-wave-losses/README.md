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
