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
