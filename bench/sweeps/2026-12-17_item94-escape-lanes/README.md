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
rip-up after repeated failures. The second chance pass omits a marked net
when its route count reaches the solo limit. The C12 totals do not identify
the nets that lost connections or the effect of each limit.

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

All 1,013 CTest cases passed. The 14 escape cases passed 2,303 assertions.
The three live KiCad tests passed 140 assertions. The CLI and Python module both gave 10.0.9.
MSVC 19.52 passed the syntax check with `/W4 /WX` on all four changed source files.

GCC 16.2 stopped at `-O3` with `-Werror=stringop-overread` in unchanged `dru_rules.cpp`.
The Release build used `-O1 -DNDEBUG -Wa,-mbig-obj` with warnings as errors.
The 55 selected cases passed 3,075 assertions with coverage on the four changed source files.
Gcov recorded execution on all 61 new lines with counters in the source and header files.
The PC was in use. These checks give no speed result.
