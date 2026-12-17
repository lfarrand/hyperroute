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
U4 has a pitch of 0.8 mm. The board also has 0.4 mm arrays.
The counts alone do not identify which reservations caused the losses.

The [C12 check](../2026-12-16_phase-p-c12-m2-qualification/README.md)
used `--prune-unroutable` separately. It removed 34 nets from negotiation.
KiCad gave 539 of 735 connections, a loss of 8 with zero new DRC violations.
Keep this result separate from the loss of 53 with lanes.
