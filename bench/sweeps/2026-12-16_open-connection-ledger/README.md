# The 788 open connections on 29 boards

Item 41, first part of [Step C10 and the evidence for Step K2](../../../docs/NEXT_STEPS.md).
The 16 December 2026 default run on `d59a3ce9` reproduced **2,803/2,835** on the eight
KiCad demos and **3,932/4,688** on the 21 [KRT boards](../../corpus/krt/README.md).
All 29 matched their records board by board, with **zero new KiCad DRC violations**.
The PC was in use. This sweep makes no speed claim and changes no router, record or baseline.

- **Demos.** Existing options complete StickHub and interf_u separately. Eight of video's
  26 opens close in probes without losing a connection on another net. The other 18 can
  each be connected, but the runs that show this leave other connections open. No run
  completed video. The [demo ledger](#the-32-open-demo-connections) gives the pads,
  blockers, losses and a repair to try for each row.
- **KRT.** Take **fine-pitch access blocked by other nets** next, starting at U3 on
  `haasoscope_pro_max_test`. It accounts for 80 of the 278 fine-pitch rows. Congestion
  ranks third. The four `fb_t2q_*` boards account for 85 of the 162 congestion rows.
- **Pad access.** The grouped report counts **599 of 788** (24 demo, 575 KRT).
  Counting by cause before separating stripped pours gives 600. Two KRT opens remain
  [unknown](#two-unknowns) and appear in the totals.

[Demo rows](ledger_demos.csv) · [KRT rows](ledger_krt.csv) · [Replay](#replay) ·
[Record checks](#agreement-with-the-records)

## Causes by board

Each row in [ledger_demos.json](ledger_demos.json) and [ledger_krt.json](ledger_krt.json)
represents one on-board connection KiCad counts open. Use `board` and `n` within a suite to
identify it. One net can have several opens. The table includes both copies of the identical
`fb_t2q_fresh` and `fb_t2q_pairs` board file, as the benchmark does.

| Board | Routed | Open | `no-terminal` | `boxed-in` | `fine-pitch` | `congestion` | `no-blocker` | unknown |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| interf_u | 198/200 | 2 | 0 | 0 | 0 | 2 | 0 | 0 |
| StickHub | 222/226 | 4 | 0 | 0 | 3 | 1 | 0 | 0 |
| video | 1,432/1,458 | 26 | 0 | 0 | 22 | 1 | 3 | 0 |
| **8 demos** | **2,803/2,835** | **32** | **0** | **0** | **25** | **4** | **3** | **0** |
| esp_prog | 45/46 | 1 | 1 | 0 | 0 | 0 | 0 | 0 |
| fb_t2q_fresh | 115/139 | 24 | 0 | 0 | 0 | 24 | 0 | 0 |
| fb_t2q_human | 118/139 | 21 | 0 | 0 | 0 | 21 | 0 | 0 |
| fb_t2q_pairs | 115/139 | 24 | 0 | 0 | 0 | 24 | 0 | 0 |
| fb_t2q_pairs2 | 118/139 | 21 | 0 | 0 | 0 | 16 | 5 | 0 |
| glasgow_revC | 742/811 | 69 | 0 | 49 | 17 | 0 | 2 | 1 |
| haasoscope_pro_max_test | 334/544 | 210 | 0 | 97 | 110 | 0 | 3 | 0 |
| orangecrab_ext_pll | 547/735 | 188 | 0 | 102 | 75 | 11 | 0 | 0 |
| rp2350_fpga_eensy_prePlane | 181/227 | 46 | 21 | 7 | 12 | 6 | 0 | 0 |
| ulx3s | 689/827 | 138 | 0 | 6 | 64 | 60 | 7 | 1 |
| watchy | 178/192 | 14 | 14 | 0 | 0 | 0 | 0 | 0 |
| **21 KRT boards** | **3,932/4,688** | **756** | **36** | **261** | **278** | **162** | **17** | **2** |
| **All 29** | **6,735/7,523** | **788** | **36** | **261** | **303** | **166** | **20** | **2** |

Complete, with no row above (15): ecc83-pp, pic_programmer, multichannel_mixer-unrouted, complex_hierarchy, kit-dev-coldfire-xilinx_5213, cap_chain, flat_hierarchy, lvds_converter_dualclk, qfn_csi_underpad_diff, qfn_diffpair_escape, qfn_interior_pads, qfn_underpad_coupling, sonde_u, splitflap_driver, tigard.

[gap_report.py](../../../tools/gap_report.py) matched 787 connections to a pad explanation
by endpoint. One had no match. No explanation was left over. KiCad and the router agreed
on open counts by net except on `+3V3` on glasgow_revC.

| Cause | How the tool assigns it |
|---|---|
| `no-terminal` | The router found no grid terminal for the pad. |
| `boxed-in` | Its static search found no path even when allowed to cross other nets' routed copper. |
| `fine-pitch` | The search found a path blocked by other nets. The estimated gap to the nearest different-numbered pad on this footprint is below one default track width plus two clearances. |
| `congestion` | The same kind of blocked path, with a gap at or above that threshold. |
| `no-blocker` | The search found a path with zero forward and reverse conflicts and an empty blocker list. |
| Unknown (`indeterminate`) | The endpoint match or the geometry needed to classify it was missing. |

The router directly explains 317 rows. The tool infers 469 from geometry and leaves two
unknown. No row has `reverse-only` or `limit` as its cause. The gap is a local estimate.
It cannot prove that the pad has no other exit, or that a clean route will survive import.
For example, a resume reduced the two `boxed-in` opens on `/T8F49I2X/PIN.5` on
`rp2350_fpga_eensy_prePlane` to one.

## How many are pad-access cases?

| Suite | No terminal | Boxed in | Fine pitch | Pad access | Congestion group | Stripped pour | Other | Open |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Demos | 0 | 0 | 24 | **24** | 6 | 2 | 0 | 32 |
| KRT | 36 | 261 | 278 | **575** | 179 | 0 | 2 | 756 |
| All | 36 | 261 | 302 | **599** | 185 | 2 | 2 | 788 |

`--grouped` sets aside connections on stripped pours first. Both are on StickHub's
`+1V8`. U1-28 is `fine-pitch` and C13-1 is `congestion`. This explains the one-row
difference between 599 grouped and 600 by cause (36 + 261 + 303). Of the 599, 297
fail a terminal or static search and 302 have paths blocked by routed copper. The
congestion group includes `no-blocker`.

## The 32 open demo connections

All 32 have a path in the router's final explanation search when it may cross other
nets. None has physical evidence of impossibility. All three demos ship connected
with their pours. The benchmark strips the pours. Two opens are on a stripped net and
12 more have such a net in the way, so the shipped boards alone cannot settle the
tracks-only question.

A **screen** runs the benchmark with existing options. A **probe** uses a previous
session as the router's starting point in the same strip, export, route, import
and KiCad DRC sequence.
The local probe removes the target net and its
listed blockers and keeps the other nets. The **all** probe removes all open nets
and all their blockers together.
A **resume** removes nothing.

The local column gives the new board score followed by changes in open counts.
Negative means fewer opens. **Bold** marks an improvement on the target net without
a loss on any other net or a new violation. The last column counts opens on that net
after the separate all-net probe. Zero there can coincide with losses elsewhere.
Blocker counts are conflicting path vertices and vertices put in conflict on the other
net. The table shows up to four blockers. The CSV lists them all. Row numbers here run
across boards. The CSV's `n` restarts on each board.

| # | Board | Net | Pad | Footprint | Gap/needed (µm) | Cause | Blockers (forward/reverse cells) | Local reroute and change in opens | Opens after all-net probe |
|---:|---|---|---|---|---:|---|---|---|---:|
| 1 | StickHub | `/U7D-` | U1-37 | LQFP-48_7x7mm_P0.5mm | 200/450 | `fine-pitch` | `+3.3V` (9/9) | 210: this net -1, `+3.3V` +13 | 0 |
| 2 | StickHub | `/U3D-` | U1-13 | LQFP-48_7x7mm_P0.5mm | 200/450 | `fine-pitch` | `GND` (7/8), `/U3D+` (6/6) | 222: this net +0 | 1 |
| 3 | StickHub | `+1V8` | C13-1 | 1005_C | 500/450 | `congestion`, stripped pour | `+3.3V` (10/9) | 211: this net -2, `+3.3V` +13 | 0 |
| 4 | StickHub | `+1V8` | U1-28 | LQFP-48_7x7mm_P0.5mm | 200/450 | `fine-pitch`, stripped pour | `+3.3V` (10/9) | 211: this net -2, `+3.3V` +13 | 0 |
| 5 | interf_u | `/PC-A5` | BUS1-57 | BUS_PC | 762/908 | `congestion` | `/PC-A4` (10/9), `/PC-A3` (6/6) | 197: this net +1 | 0 |
| 6 | interf_u | `/DONE` | U9-L11 | PGA120 | 1140/908 | `congestion` | `/LED1` (1/4), `GND` (1/1) | **199: this net -1** | 0 |
| 7 | video | `/IRQ_SRL` | U24-134 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/SELECT-` (9/9), `/buspci.sch/P_INTA#` (7/9), `/DQ16` (7/6), `/ADR5` (7/1), 1 more | 1,432: this net +0 | 0 |
| 8 | video | `/buspci.sch/EA9` | U11-113 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/X_IRQ` (7/8), `/DQ21` (1/15), `/PTRDY-` (1/10), `/DQ1` (1/8) | 1,432: this net -1, `/X_IRQ` +1 | 0 |
| 9 | video | `/DQ1` | U24-22 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/DQ2` (11/9), `+5V` (9/9) | 1,428: this net +1, `+5V` +1, `/DQ2` +2 | 0 |
| 10 | video | `/DQ1` | U10-93 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/DQ4` (9/9), `/DQ2` (8/7) | 1,431: this net +1 | 0 |
| 11 | video | `/DQ5` | U10-97 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/DQ6` (7/6), `/DQ7` (5/1) | 1,430: this net -1, `/DQ6` +3 | 2 |
| 12 | video | `/DQ12` | U4-6 | SOIC-20W_7.5x12.8mm_P1.27mm | 670/600 | `congestion` | `/DQ14` (25/24), `/DQ10` (9/9) | 1,432: this net -1, `/DQ14` +1 | 0 |
| 13 | video | `/graphic/HDOUT` | U24-7 | PQFP-160_28x28mm_P0.65mm | 250/600 | `no-blocker` | none (98.6 mm, 6 vias) | **1,433: this net -1** | 0 |
| 14 | video | `/graphic/HDREFOUT` | U24-6 | PQFP-160_28x28mm_P0.65mm | 250/600 | `no-blocker` | none (98.7 mm, 6 vias) | **1,433: this net -1** | 1 |
| 15 | video | `/TVG6` | U10-68 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/TVR6` (9/9), `+5V` (7/6) | 1,429: this net -1, `+5V` +4 | 0 |
| 16 | video | `/TVG4` | U10-70 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/SYSRST-` (11/1), `/TVG7` (7/6), `/TVB6` (4/1), `/TVR3` (2/1) | **1,433: this net -1** | 0 |
| 17 | video | `/TVG3` | U10-71 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/TVG2` (9/9), `+5V` (7/6) | 1,429: this net -1, `+5V` +4 | 0 |
| 18 | video | `/TVG1` | U10-73 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `+5V` (8/7) | 1,428: this net -1, `+5V` +5 | 1 |
| 19 | video | `/TVR5` | U10-60 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/TVR6` (10/14), `/TVR4` (2/1), `/TVG7` (1/15) | **1,433: this net -1** | 2 |
| 20 | video | `/TVR1` | U10-64 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/TVR6` (9/9) | 1,432: this net +0 | 0 |
| 21 | video | `/TVR0` | U10-65 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/TVR6` (9/9), `/TVR3` (1/12) | **1,433: this net -1** | 1 |
| 22 | video | `/CSYNC-OUT` | U24-13 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/DQ15` (9/9), `/PCA0` (9/9), `/PTBURST` (9/9), `/PTNUM1` (9/9), 3 more | 1,430: this net -1, `GND` +1, `/PTNUM1` +2 | 0 |
| 23 | video | `/CLKCDA` | U22-79 | TQFP-100_14x14mm_P0.5mm | 200/600 | `fine-pitch` | `+5V` (7/6) | 1,429: this net -1, `+5V` +4 | 0 |
| 24 | video | `/BT812_WR-` | U23-70 | PQFP-100_14x20mm_P0.65mm | 250/600 | `fine-pitch` | `/WRAM-` (13/9), `/MXA4` (12/10), `/CAS0-` (9/9), `/pal-ntsc.sch/VAF` (7/7) | 1,430: this net +0, `/MXA4` +1, `/WRAM-` +1 | 0 |
| 25 | video | `/F_PALIN` | U24-43 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/TVB5` (9/10), `/TVB1` (8/7), `/TVG7` (7/6), `/DQ15` (1/16), 5 more | **1,433: this net -1** | 0 |
| 26 | video | `/BE-2` | U11-62 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/DQ3` (9/11), `/RDFIFO-` (9/9), `/BE-1` (9/9), `/DQ5` (7/7), 5 more | 1,425: this net -1, `/DQ5` -1, `/BE-3` +1, `/DQ6` +1, `/IRQ-` +1, `GND` +1, `/BE-1` +2, `/DQ4` +3 | 0 |
| 27 | video | `/ADR4` | U11-66 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/BE-3` (16/16), `/ADR5` (10/15), `+5V` (8/8), `/ADR3` (7/7), 6 more | 1,427: this net -1, `GND` +1, `/DQ15` +2, `+5V` +3 | 0 |
| 28 | video | `/PTWR` | U23-16 | PQFP-100_14x20mm_P0.65mm | 250/600 | `fine-pitch` | `/PTATN-` (9/9), `GND` (8/12), `/PTBE-2` (4/1), `/BE-3` (1/15), 1 more | 1,429: this net -1, `/PTADR-` +2, `GND` +2 | 1 |
| 29 | video | `/PTBE-1` | U23-21 | PQFP-100_14x20mm_P0.65mm | 250/600 | `fine-pitch` | `/PTBE-2` (15/12), `/PTBE-0` (3/1), `/PTBE-3` (3/1) | 1,428: this net +0, `/PTBE-0` +2, `/PTBE-2` +2 | 1 |
| 30 | video | `/PTBE-1` | U24-157 | PQFP-160_28x28mm_P0.65mm | 250/600 | `fine-pitch` | `/PTBE-0` (19/19), `/PTRDY-` (9/9), `/graphic/CSIO-` (8/8) | 1,432: this net -2, `/PTBE-0` +2 | 1 |
| 31 | video | `/ADR6` | U23-39 | PQFP-100_14x20mm_P0.65mm | 250/600 | `fine-pitch` | `/ADR3` (9/9), `+5V` (1/9), `/DQ15` (1/9), `/DQ14` (1/9), 1 more | 1,429: this net -1, `+5V` +2, `/PTNUM1` +2 | 0 |
| 32 | video | `/X_CLK` | U23-86 | PQFP-100_14x20mm_P0.65mm | 250/600 | `no-blocker` | none (46.3 mm, 2 vias) | 1,431: this net +1 | 0 |

### StickHub, rows 1 to 4

`--converge spread --repair-bar-locked` routes **226/226** with 61 vias, 577 tracks,
4,958,437 expansions and zero new DRC violations. It closes `/U7D-`, `/U3D-` and both
`+1V8` opens with tracks. `--portfolio 16` produces the same session (winner index 11,
`spread-repair`, SHA-256 prefix `79fb9a1b787fb448`). Spread alone gives 223 and
barring locked copper alone leaves the default session unchanged at 222.

Try the spread history update in [negotiation](../../../src/router_negotiate.cpp) with
[repair around locked nets](../../../src/router_repair.cpp) as a conditional second
candidate. Keep the original if that candidate trades away another connection.
The 29-board results below show why this pair cannot simply become the default.

### interf_u, rows 5 and 6

`--repair-bar-locked` routes **200/200** with 94 vias, 1,097 tracks, 31,465,869
expansions and zero new DRC violations (SHA-256 prefix `bd10eeff6bea5c16`).
`/DONE` also closes in isolation. The `/PC-A5` probe alone loses a connection.
In [GridRouter::repair_net](../../../src/router_repair.cpp), the option bars locked
nets during search. The default search can cross one and undo the move afterwards.
Try the barred search on that rollback, with the original result retained on failure.
The `--portfolio 16` winner leaves `/PC-A8` open. Resuming that session reaches 200/200.

### video, rows 7 to 32

The default run routed **1,432/1,458**. Negotiation used 733,268,361 expansions and
the second chance used 134,865,053. Repair stopped at its shared work budget without
a search. Barring locked nets alone produced identical session bytes.
[Step C3](../2026-12-13_c3-item39-starved-budget/README.md) examined this budget.

**Eight distinct opens close without another net losing a connection.** A resume
reaches 1,435 and closes rows 13, 18 and 32 together. Six individual probes close
13, 14, 16, 19, 21 and 25. Row 13 is common to both. The probes do not establish
that all eight can close together.

**Each of the other 18 belongs to a net that reaches zero opens in at least one probe.**
The cost is displaced opens. The all-net probe alone reroutes 73 nets and drops
the board to 1,431. A net with two opens counts as complete only when both are
gone. In particular, row 30's local probe closes both `/PTBE-1` opens, including
row 29, and the all-net probe closes both `/DQ1` opens.

| Rows | What to try and where | Evidence and limit |
|---|---|---|
| 13, 14, 18, 32 | After the last copper change, try a bounded final connection search using the tree and checks in [explain_net](../../../src/router.cpp). Recheck the new copper before committing it. | 13, 14 and 32 have no blocker. Row 18 closes on resume with `+5V` left in place. |
| 16, 19, 21, 25 | Reserve work for the small blocker sets in [repair](../../../src/router_repair.cpp) within the [existing budget](../../../src/router_internal.hpp). | Each local probe gains one. No joint result was measured. |
| 8, 11, 12, 29, 30 | Repair the target and the displaced bus line as a pair in `repair_net`. Keep the original branch until both trees reconnect. | The successful target probes displace `/X_IRQ`, `/DQ6`, `/DQ14` and `/PTBE-0` respectively. Use row 30 for both `/PTBE-1` pads. |
| 15, 17, 22, 23, 26, 27, 28, 31 | Preserve the supply tree outside the conflict region and reroute only the affected branches in [regional repair](../../../src/router_repair.cpp). | The target closes locally, but each trial loses at least one `+5V` or `GND` connection. Some also lose signal connections. |
| 7, 9, 10, 20, 24 | Compare the successful all-net paths with the local blockers and enlarge the [repair window](../../../src/router_repair.cpp) to include the next displaced branch. | The all-net probe completes `/IRQ_SRL`, `/DQ1`, `/TVR1` and `/BT812_WR-`. Their individual probes do not. |

These are proposed repairs. The acceptance test for each is a net gain with no new
violation, no newly open net and no dependence on the diagnostic flag. No router
change was tried here.

### Two-board option screens

Expansions here include the final `explain` search. An equals sign means the
session SHA-256 equals the default session's. The table includes the default row.

| Options | StickHub | Expansions | Open | interf_u | Expansions | Open | New DRC |
|---|---:|---:|---|---:|---:|---|---:|
| (default) | 222/226 | 8,980,890 | `+1V8` x2, `/U3D-`, `/U7D-` | 198/200 | 33,986,714 | `/DONE`, `/PC-A5` | 0 |
| `--no-wide-batch` | 223/226 | 3,760,146 | `+1V8` x2, `/U3D-` | 197/200 | 30,701,375 | `/MA15`, `/PC-A3` x2 | 0 |
| `--no-escape-planner` | 222/226 = | 8,980,890 | `+1V8` x2, `/U3D-`, `/U7D-` | 198/200 = | 33,986,714 | `/DONE`, `/PC-A5` | 0 |
| `--no-wide-batch --no-escape-planner` | 223/226 | 3,760,146 | `+1V8` x2, `/U3D-` | 197/200 | 30,701,375 | `/MA15`, `/PC-A3` x2 | 0 |
| `--portfolio 8` | 225/226 | 7,013,213 | `+5V` | 199/200 | 45,937,598 | `/PC-A8` | 0 |
| `--portfolio 16` | **226/226** | 4,958,437 | none | 199/200 | 45,937,598 | `/PC-A8` | 0 |
| `--repair-bar-locked` | 222/226 = | 7,976,890 | `+1V8` x2, `/U3D-`, `/U7D-` | **200/200** | 31,465,869 | none | 0 |
| `--repair-rounds 5` | 222/226 = | 8,980,890 | `+1V8` x2, `/U3D-`, `/U7D-` | 198/200 = | 33,986,714 | `/DONE`, `/PC-A5` | 0 |
| `--repair-bar-locked --repair-rounds 5` | 222/226 = | 7,976,890 | `+1V8` x2, `/U3D-`, `/U7D-` | **200/200** | 31,465,869 | none | 0 |
| `--converge spread` | 223/226 | 4,533,871 | `+1V8` x2, `/U3D-` | 196/200 | 56,252,543 | `/CS1-`, `/MA5`, `/PC-A7` x2 | 0 |
| `--converge spread --repair-bar-locked` | **226/226** | 4,958,437 | none | 195/200 | 48,484,603 | `/CS1-`, `/MA5`, `/PC-A7` x2, `/PC-A8` | 0 |
| `--converge spread --repair-rounds 5` | 223/226 | 4,533,871 | `+1V8` x2, `/U3D-` | 196/200 | 56,252,543 | `/CS1-`, `/MA5`, `/PC-A7` x2 | 0 |
| `--converge spread --repair-bar-locked --repair-rounds 5` | **226/226** | 4,958,437 | none | 195/200 | 48,484,603 | `/CS1-`, `/MA5`, `/PC-A7` x2, `/PC-A8` | 0 |
| `--pres-growth 1.5 --hist-increment 0.7` | 224/226 | 5,966,017 | `+1V8` x2 | 199/200 | 45,527,174 | `/PC-A8` | 0 |
| `--pres-growth 1.5 --hist-increment 0.7 --repair-bar-locked` | 225/226 | 7,013,213 | `+5V` | 199/200 | 45,937,598 | `/PC-A8` | 0 |

### Demo probes

Each DSN body matched its source after removing the first line, which holds the
export path. All probes finished and passed the new-violation check.

| Board | Start | Resume | Pad probes that close with nothing lost | All open nets and the nets in their way | Probes | New DRC | DSN equals the benchmark's |
|---|---:|---:|---:|---:|---:|---:|---|
| StickHub | 222/226 | 222/226 | 0 of 4 | 225/226 (6 nets) | 6 | 0 | yes |
| interf_u | 198/200 | 198/200 | 1 of 2 | 198/200 (6 nets) | 4 | 0 | yes |
| video | 1,432/1,458 | 1,435/1,458 | 6 of 26 | 1,431/1,458 (73 nets) | 28 | 0 | yes |
| interf_u after `--portfolio 16` | 199/200 | 200/200 | 1 of 1 | 200/200 (1 net) | 3 | 0 | yes |

### Two repair settings on all 29 boards

| Board | Default | `--repair-bar-locked` | New DRC | `--converge spread --repair-bar-locked` | New DRC |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 20/20 | 20 = | 0 | 20 = | 0 |
| interf_u | 198/200 | **200 (+2)** | 0 | 195 (-3) | 0 |
| pic_programmer | 125/125 | 125 = | 0 | 125 | 0 |
| StickHub | 222/226 | 222 = | 0 | **226 (+4)** | 0 |
| multichannel_mixer-unrouted | 160/160 | 160 = | 0 | 160 | 0 |
| complex_hierarchy | 112/112 | 112 = | 0 | 112 = | 0 |
| kit-dev-coldfire-xilinx_5213 | 534/534 | 534 = | 0 | 534 | 0 |
| video | 1,432/1,458 | 1,432 = | 0 | 1,428 (-4) | 0 |
| **8 boards** | **2,803/2,835** | **2,805 (+2)** | **0** | **2,800 (-3)** | **0** |

| Board | Default | `--repair-bar-locked` | New DRC | `--converge spread --repair-bar-locked` | New DRC |
|---|---:|---:|---:|---:|---:|
| cap_chain | 4/4 | 4 = | 0 | 4 = | 0 |
| esp_prog | 45/46 | 45 = | 0 | 45 = | 0 |
| fb_t2q_fresh | 115/139 | 113 (-2) | 0 | 121 (+6) | 0 |
| fb_t2q_human | 118/139 | 118 | 0 | 117 (-1) | 0 |
| fb_t2q_pairs | 115/139 | 113 (-2) | 0 | 121 (+6) | 0 |
| fb_t2q_pairs2 | 118/139 | 120 (+2) | 0 | 117 (-1) | 0 |
| flat_hierarchy | 127/127 | 127 = | 0 | 127 = | 0 |
| glasgow_revC | 742/811 | 744 (+2) | 0 | 736 (-6) | 0 |
| haasoscope_pro_max_test | 334/544 | 334 = | 0 | 336 (+2) | 0 |
| lvds_converter_dualclk | 54/54 | 54 = | 0 | 54 | 0 |
| orangecrab_ext_pll | 547/735 | 547 = | 0 | 547 | 0 |
| qfn_csi_underpad_diff | 4/4 | 4 = | 0 | 4 | 0 |
| qfn_diffpair_escape | 1/1 | 1 = | 0 | 1 = | 0 |
| qfn_interior_pads | 3/3 | 3 = | 0 | 3 = | 0 |
| qfn_underpad_coupling | 0/0 | 0 = | 0 | 0 = | 0 |
| rp2350_fpga_eensy_prePlane | 181/227 | 181 = | 0 | 174 (-7) | 0 |
| sonde_u | 66/66 | 66 = | 0 | 66 = | 0 |
| splitflap_driver | 201/201 | 201 = | 0 | 201 | 0 |
| tigard | 290/290 | 290 = | 0 | 290 | 0 |
| ulx3s | 689/827 | 689 = | 0 | 699 (+10) | 0 |
| watchy | 178/192 | 178 = | 0 | 178 = | 0 |
| **21 boards** | **3,932/4,688** | **3,932 (+0)** | **0** | **3,941 (+9)** | **0** |

Barring locked nets alone gains two overall, but loses two each on `fb_t2q_fresh`
and `fb_t2q_pairs`. Adding spread gains six overall and loses three on interf_u,
four on video, six on glasgow_revC, seven on rp2350 and one each on `fb_t2q_human`
and `fb_t2q_pairs2`. Neither setting preserves all board counts.

## KRT causes and the next Step K2 fix

| Rank | Cause | Open | Share | Boards with that cause | [K1](../2026-12-13_k1-krt-cause-ledger/README.md) |
|---:|---|---:|---:|---|---:|
| 1 | `fine-pitch` | 278 | 36.8% | haasoscope 110, orangecrab 75, ulx3s 64, glasgow 17, rp2350 12 | 80 |
| 2 | `boxed-in` | 261 | 34.5% | orangecrab 102, haasoscope 97, glasgow 49, rp2350 7, ulx3s 6 | 666 |
| 3 | `congestion` | 162 | 21.4% | four fb_t2q boards 85, ulx3s 60, orangecrab 11, rp2350 6 | 68 |
| 4 | `no-terminal` | 36 | 4.8% | rp2350 21, watchy 14, esp_prog 1 | 202 |
| 5 | `no-blocker` | 17 | 2.2% | ulx3s 7, fb_t2q_pairs2 5, haasoscope 3, glasgow 2 | 29 |
| 6 | Unknown | 2 | 0.3% | glasgow 1, ulx3s 1 | 0 |
| | **Total** | **756** | | | **1,045** |

K2 addressed boxed-in pads (#168), missing terminals (#198) and fine pitch (#235).
The suite now has 289 fewer opens than K1. These counts describe two different
routings. They do not track individual pads from one cause to another. The four
`fb_t2q_*` files account for 90 opens including five `no-blocker` rows.

**Take the fine-pitch rows first.** On `haasoscope_pro_max_test`, U3 alone accounts
for 80 opens of this kind. Its 800 µm pitch leaves an estimated 400 µm gap for
a track and clearances requiring 600 µm. `GND` blocks 46 of those 80 paths.
Test a bounded repair that keeps the rest of the ground tree fixed and moves a
nearby branch to free the pad exit. Start with a failing U3 case in
[try_regional_multitree_repair](../../../src/router_repair.cpp). Require KiCad
to confirm both the freed pad and the displaced branch at the existing rules.
The benefit still needs to be measured.

### Pad location and geometry

The first table estimates depth in pad pitches from the nearest edge of the box of
pad centres in footprint coordinates. This approximates ball rows on a regular array.
The next table groups by cause, board, part, pad count and geometry and lists groups
of five or more. The last shows the width plus two clearances by board.

| Cause | Open | Pad in the outer row of its part | Pad behind the outer row | Row not measured |
|---|---:|---:|---:|---:|
| `no-terminal` | 36 | 17 | 19 | 0 |
| `boxed-in` | 261 | 97 | 159 | 5 |
| `fine-pitch` | 278 | 153 | 125 | 0 |
| `congestion` | 162 | 98 | 64 | 0 |
| `no-blocker` | 17 | 10 | 7 | 0 |
| `indeterminate` | 2 | 0 | 0 | 2 |

| Cause | Board | Part | Footprint | Pads | Pitch (um) | Gap (um) | Needed (um) | Open |
|---|---|---|---|---:|---:|---:|---:|---:|
| `no-terminal` | rp2350_fpga_eensy_prePlane | U2 | amemb-WLCSP-49_3x3mm_Layout7x7_P0.4mm_Ball0.25mm | 49 | 400 | 200 | 600 | 19 |
| `no-terminal` | watchy | U4 | QFN-56-1EP_7x7mm_P0.4mm_EP5.6x5.6mm | 57 | 400 | 200 | 600 | 12 |
| `boxed-in` | haasoscope_pro_max_test | U1 | IC_MT53D512M16D1DS-046_WT_D | 200 | 650 | 300 | 600 | 90 |
| `boxed-in` | orangecrab_ext_pll | U3 | csBGA_132 | 285 | 500 | 270 | 600 | 51 |
| `boxed-in` | glasgow_revC | U30 | BGA-121_9.0x9.0mm_Layout11x11_P0.8mm_Ball0.4mm_Pad0.35mm_NSMD | 121 | 800 | 450 | 600 | 19 |
| `boxed-in` | orangecrab_ext_pll | J1 | Feather_PinHeader_1x12 | 12 | 2540 | 540 | 600 | 8 |
| `boxed-in` | glasgow_revC | J5 | PinHeader_2x22_P1.27mm_Vertical__SMD | 46 | 1270 | 510 | 600 | 6 |
| `boxed-in` | haasoscope_pro_max_test | U2 | QFN-76-1EP_9x9mm_P0.4mm_EP5.81x6.31mm | 77 | 400 | 200 | 600 | 5 |
| `fine-pitch` | haasoscope_pro_max_test | U3 | BGA-529_23x23_19.0x19.0mm | 529 | 800 | 400 | 600 | 80 |
| `fine-pitch` | orangecrab_ext_pll | U3 | csBGA_132 | 285 | 500 | 270 | 600 | 31 |
| `fine-pitch` | ulx3s | U1 | BGA-381_pitch0.8mm_dia0.4mm | 389 | 800 | 400 | 600 | 23 |
| `fine-pitch` | haasoscope_pro_max_test | U2 | QFN-76-1EP_9x9mm_P0.4mm_EP5.81x6.31mm | 77 | 400 | 200 | 600 | 19 |
| `fine-pitch` | ulx3s | U2 | TSOP54 | 54 | 800 | 240 | 600 | 19 |
| `fine-pitch` | haasoscope_pro_max_test | U1 | IC_MT53D512M16D1DS-046_WT_D | 200 | 650 | 300 | 600 | 10 |
| `fine-pitch` | ulx3s | U9 | ESP32 | 36 | 1270 | 370 | 600 | 9 |
| `fine-pitch` | ulx3s | U8 | MAX1112x-TQFN-28-1EP_5x5mm_Pitch0.5mm | 32 | 500 | 200 | 600 | 7 |
| `fine-pitch` | glasgow_revC | U30 | BGA-121_9.0x9.0mm_Layout11x11_P0.8mm_Ball0.4mm_Pad0.35mm_NSMD | 121 | 800 | 450 | 600 | 6 |
| `fine-pitch` | orangecrab_ext_pll | U4 | BGA-96_9.0x13.0mm_Layout2x3x16_P0.8mm | 96 | 800 | 400 | 600 | 5 |
| `fine-pitch` | rp2350_fpga_eensy_prePlane | J1 | USB_C_Receptacle_HRO_TYPE-C-31-M-12-Edge_Silkscreen_Removed | 22 | 500 | 200 | 600 | 5 |
| `fine-pitch` | ulx3s | U6 | FT231X-QFN-20-1EP_4x4mm_P0.5mm_EP2x2mm | 21 | 500 | 250 | 600 | 5 |
| `congestion` | ulx3s | J2 | Socket_Strip_Angled_2x20 | 40 | 2540 | 813 | 600 | 20 |
| `congestion` | fb_t2q_fresh | U1 | Allwinner-H3 | 347 | 650 | 371 | 100 | 18 |
| `congestion` | fb_t2q_human | U1 | Allwinner-H3 | 347 | 650 | 371 | 254 | 18 |
| `congestion` | fb_t2q_pairs | U1 | Allwinner-H3 | 347 | 650 | 371 | 100 | 18 |
| `congestion` | fb_t2q_pairs2 | U1 | Allwinner-H3 | 347 | 650 | 371 | 300 | 15 |
| `congestion` | ulx3s | J1 | Socket_Strip_Angled_2x20 | 40 | 2540 | 813 | 600 | 12 |
| `congestion` | orangecrab_ext_pll | J2 | Feather_PinHeader_1x16 | 16 | 2540 | 540 | 600 | 5 |
| `no-blocker` | fb_t2q_pairs2 | U1 | Allwinner-H3 | 347 | 650 | 371 | 300 | 5 |

Groups smaller than 5 account for `no-terminal` 5, `boxed-in` 82, `fine-pitch` 59, `congestion` 56, `no-blocker` 12, `indeterminate` 2.

| Board | Open | One track and two clearances (um): open pads |
|---|---:|---|
| esp_prog | 1 | 600: 1 |
| fb_t2q_fresh | 24 | 100: 24 |
| fb_t2q_human | 21 | 254: 21 |
| fb_t2q_pairs | 24 | 100: 24 |
| fb_t2q_pairs2 | 21 | 300: 21 |
| glasgow_revC | 69 | none: 1, 600: 68 |
| haasoscope_pro_max_test | 210 | 600: 210 |
| orangecrab_ext_pll | 188 | 600: 188 |
| rp2350_fpga_eensy_prePlane | 46 | 600: 46 |
| ulx3s | 138 | 600: 138 |
| watchy | 14 | 600: 14 |

Seven incomplete boards use 200 µm width and 200 µm clearance and account for
666 opens, including all 575 KRT pad-access rows. Six lack a project file and
glasgow_revC sets these values in its project. The four fb_t2q boards use
different rules. The earlier [boxed-in sweep](../2026-12-13_k2-boxed-in/README.md)
examines the tighter pitch at haasoscope U1 and orangecrab U3. Together these parts
still have 141 boxed-in rows. A static search failure alone cannot establish that
every such connection is physically impossible.

### Which nets block the paths?

| Board | Cause | Open | Nets most often in the way (open pads they block) | Nets in the way |
|---|---|---:|---|---:|
| fb_t2q_fresh | `congestion` | 24 | `/DDR3 16x1/SCKP` 11, `VCC-DRAM` 9, `/DDR3 16x1/SDQ4` 9, `GND` 7 | 30 |
| fb_t2q_human | `congestion` | 21 | `/DDR3 16x1/SCS0` 9, `/DDR3 16x1/SCKP` 8, `/DDR3 16x1/SVREF` 8, `VCC-DRAM` 7 | 28 |
| fb_t2q_pairs | `congestion` | 24 | `/DDR3 16x1/SCKP` 11, `VCC-DRAM` 9, `/DDR3 16x1/SDQ4` 9, `GND` 7 | 30 |
| fb_t2q_pairs2 | `congestion` | 16 | `/DDR3 16x1/SCKP` 7, `/DDR3 16x1/SDQ3` 5, `GND` 4, `/DDR3 16x1/SA6` 4 | 26 |
| glasgow_revC | `fine-pitch` | 17 | `+3V3` 7, `GND` 5, `/~{FPGA_RESET}` 3, `/~{ALERT}` 3 | 36 |
| haasoscope_pro_max_test | `fine-pitch` | 110 | `GND` 67, `/fpga_adc/lvds_rx4_9_N` 11, `/fpga_adc/lvds_rx4_2_P` 11, `/fpga_adc/lvds_rx3_3_P` 10 | 46 |
| orangecrab_ext_pll | `congestion` | 11 | `P3.3V` 10, `GND` 8, `/sheetIO/A0` 2, `/sheetIO/A2` 2 | 14 |
| orangecrab_ext_pll | `fine-pitch` | 75 | `GND` 26, `ECP5_VREF` 16, `/sheetHyperRAM/RAM_VDD` 14, `P1.35V` 11 | 37 |
| rp2350_fpga_eensy_prePlane | `congestion` | 6 | `/RP2354A/FPGA.~{STATUS}` 2, `GND` 1, `/T8F49I2X/B` 1, `/RP2354A/FPGA.~{RESET}` 1 | 7 |
| rp2350_fpga_eensy_prePlane | `fine-pitch` | 12 | `+3V3` 6, `GND` 5, `Net-(D2-A)` 5, `Net-(D2-K)` 5 | 11 |
| ulx3s | `congestion` | 60 | `GND` 31, `+2V5` 18, `GN27` 13, `2V5_3V3` 8 | 37 |
| ulx3s | `fine-pitch` | 64 | `GND` 30, `+3V3` 17, `+2V5` 11, `OLED_MOSI` 8 | 37 |

`GND` appears on 133 of the 278 fine-pitch rows. A row can have several blockers.
Repair reported its work budget exhausted on all nine boards with fine-pitch
or congestion rows. The ledger does not measure the benefit of a larger budget.

### Resume with no copper removed

| Board | Benchmark | Resume | Change | New DRC | Open connections changed (causes of the net's rows) |
|---|---:|---:|---:|---:|---|
| esp_prog | 45/46 | 45 | +0 | 0 | no change |
| fb_t2q_fresh | 115/139 | 115 | +0 | 0 | no change |
| fb_t2q_human | 118/139 | 118 | +0 | 0 | no change |
| fb_t2q_pairs | 115/139 | 115 | +0 | 0 | no change |
| fb_t2q_pairs2 | 118/139 | 119 | +1 | 0 | `/DDR3 16x1/SA1` -1 (no-blocker) |
| glasgow_revC | 742/811 | 745 | +3 | 0 | `+3V3` -2 (boxed-in, indeterminate, no-blocker), `/IO_Banks/VIOB` -1 (no-blocker) |
| haasoscope_pro_max_test | 334/544 | 337 | +3 | 0 | `/fpga_adc/lvds_rx1_2_P` -1 (no-blocker), `/fpga_ddr/VDD2` -1 (fine-pitch, no-blocker), `GND` -1 (boxed-in, fine-pitch, no-blocker) |
| orangecrab_ext_pll | 547/735 | 548 | +1 | 0 | `P1.1V` -1 (boxed-in, congestion, fine-pitch) |
| rp2350_fpga_eensy_prePlane | 181/227 | 185 | +4 | 0 | `+3V3` -1 (fine-pitch, no-terminal), `/RP2354A/FPGA.~{CS}` -1 (fine-pitch), `/T8F49I2X/PIN.12` -1 (congestion), `/T8F49I2X/PIN.5` -1 (boxed-in) |
| ulx3s | 689/827 | 694 | +5 | 0 | `GN20` -1 (no-blocker), `GP6` -1 (no-blocker), `GPDI_SDA` -1 (no-blocker), `SDRAM_A5` -1 (no-blocker), `SDRAM_nCS` -1 (no-blocker) |
| watchy | 178/192 | 178 | +0 | 0 | no change |
| **11 boards** |  |  | **+17** | **0** |  |

The 11 KRT resumes gained 17 connections. At least eight are on nets whose open
rows were all `no-blocker`. A net with several causes does not tell us which
individual open disappeared. Together with the three video gains this gives **20
additional connections with zero new violations** across the 14 incomplete boards.
The other 15 were already complete and needed no resume.

### Alternative settings on the 11 incomplete KRT boards

| Board | Default | `--escape-lanes` | New DRC | `--fab-tier standard` | New DRC | `--fab-tier advanced` | New DRC |
|---|---:|---:|---:|---:|---:|---:|---:|
| esp_prog | 45/46 | 45 | 0 | 45 = | 0 | 45 = | 0 |
| fb_t2q_fresh | 115/139 | 118 (+3) | 0 | 128 (+13) | 0 | 130 (+15) | 0 |
| fb_t2q_human | 118/139 | 117 (-1) | 0 | 129 (+11) | 0 | 131 (+13) | 0 |
| fb_t2q_pairs | 115/139 | 118 (+3) | 0 | 128 (+13) | 0 | 130 (+15) | 0 |
| fb_t2q_pairs2 | 118/139 | 122 (+4) | 0 | 118 = | 0 | 127 (+9) | 0 |
| glasgow_revC | 742/811 | 731 (-11) | 0 | 761 (+19) | 316 | 755 (+13) | 373 |
| haasoscope_pro_max_test | 334/544 | 341 (+7) | 0 | 454 (+120) | 698 | 461 (+127) | 698 |
| orangecrab_ext_pll | 547/735 | 494 (-53) | 0 | 587 (+40) | 605 | 593 (+46) | 698 |
| rp2350_fpga_eensy_prePlane | 181/227 | 181 = | 0 | 191 (+10) | 328 | 201 (+20) | 353 |
| ulx3s | 689/827 | 686 (-3) | 0 | 744 (+55) | 433 | 738 (+49) | 582 |
| watchy | 178/192 | 178 = | 0 | 188 (+10) | 298 | 188 (+10) | 316 |
| **11 boards** | **3,182/3,938** | **3,131 (-51)** | **0** | **3,473 (+291)** | **2678** | **3,499 (+317)** | **3020** |

| Options | Boards | Routed | Open | `no-terminal` | `boxed-in` | `fine-pitch` | `congestion` | `no-blocker` | unknown | New DRC | Nets stepped down |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| (default) | 11 | 3,182/3,938 | 756 | 36 | 261 | 278 | 162 | 17 | 2 | 0 | 0 |
| `--escape-lanes` | 11 | 3,131/3,938 | 807 | 37 | 323 | 274 | 155 | 14 | 4 | 0 | 0 |
| `--fab-tier standard` | 11 | 3,473/3,938 | 465 | 3 | 133 | 213 | 102 | 12 | 2 | 2678 | 278 |
| `--fab-tier advanced` | 11 | 3,499/3,938 | 439 | 3 | 92 | 249 | 89 | 6 | 0 | 3020 | 339 |

`--escape-lanes` loses 51 connections, including 53 on orangecrab. The two
`--fab-tier` settings allow smaller sizes. Their higher counts fail the original
rules on six boards each. Standard adds 1,450 clearance, 1,194 track-width and
34 solder-mask bridge violations. Advanced adds 1,783, 1,194 and 43 respectively.
Neither is a clean route. A further HDI screen stopped after six of 11 results,
with new violations on five. It is excluded from the comparison.

## Two unknowns

1. **glasgow_revC, `+3V3`.** KiCad lists five open connections and the router
   reports four. The unmatched edge links a 0.1000 mm In2.Cu track and a
   0.9000 mm B.Cu track. In the session the In2.Cu stub begins at a bend in
   the B.Cu wire at (86.2, 98.8) mm with no via at that coordinate. There is
   no pad explanation for this edge. Trace the layer transition through export,
   import and the router's connectivity accounting before assigning a cause.
2. **ulx3s, `/usb/ANT_433MHz` at AE1-1.** The search names `+3V3`, `+2V5` and
   `CLK_25MHz` as blockers. AE1 has one pad. With no neighbouring pad to measure,
   the tool cannot separate `fine-pitch` from `congestion`.

## What changed since Step C1?

[Step C1](../2026-12-13_c1-demo-cause-ledger/README.md) counted 43 demo opens
at `pc/0015` (29 fine-pitch, eight no-blocker and six congestion). Of today's 32,
25 are on nets with no open then. Six match the same net and explained pad
in both runs. These are StickHub `+1V8` at C13-1 and U1-28 and video `/DQ12` at U4-6,
`/CSYNC-OUT` at U24-13, `/CLKCDA` at U22-79 and `/BT812_WR-` at U23-70.
The remaining row, video `/TVR1`, changed from U22-83 to U10-64.

## Agreement with the records

The comparison uses [pc/0026](../../history/pc/0026_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-windows_69c26b7.json)
and [krt-boards/0019](../../history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json)
at `69c26b7`. The new run used `--explain-unrouted`. Its final diagnostic
phase moves no copper and is shown separately. Each board matched connections,
routed count, via and track counts, new DRC and expansions by routing phase.
Session hashes identify this run. Equal counts alone cannot show identical geometry.

| Board | Connections | Routed | Record | Open | Vias | Tracks | New DRC | Routing expansions | Explain expansions | Session SHA-256 (first 16) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| ecc83-pp | 20 | 20 | 20 | 0 | 0 | 36 | 0 | 51,955 | 0 | `5ac6e1e20abe4863` |
| interf_u | 200 | 198 | 198 | 2 | 86 | 1,048 | 0 | 32,889,047 | 1,097,667 | `acfec6d2b7447ee7` |
| pic_programmer | 125 | 125 | 125 | 0 | 4 | 334 | 0 | 3,247,439 | 0 | `345190042fa4d77b` |
| StickHub | 226 | 222 | 222 | 4 | 50 | 553 | 0 | 8,840,897 | 139,993 | `f8c04f4f5d41801b` |
| multichannel_mixer-unrouted | 160 | 160 | 160 | 0 | 38 | 424 | 0 | 4,342,918 | 0 | `bd5b21a2693ccf05` |
| complex_hierarchy | 112 | 112 | 112 | 0 | 1 | 289 | 0 | 1,029,658 | 0 | `14f6a629341c598c` |
| kit-dev-coldfire-xilinx_5213 | 534 | 534 | 534 | 0 | 359 | 2,552 | 0 | 251,654,514 | 0 | `4752d06027cb23f6` |
| video | 1,458 | 1,432 | 1,432 | 26 | 923 | 7,195 | 0 | 999,749,470 | 129,361,080 | `f0e1a4bbf9e704a6` |
| **Total** | **2,835** | **2,803** | **2,803** | **32** | **1,461** | **12,431** | **0** | **1,301,805,898** | **130,598,740** |  |

KiCad and the router agree on 40 off-board connections on multichannel_mixer.
The benchmark excludes them from its 160 on-board connections.

| Board | Connections | Routed | Record | Open | Vias | Tracks | New DRC | Routing expansions | Explain expansions | Session SHA-256 (first 16) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| cap_chain | 4 | 4 | 4 | 0 | 0 | 8 | 0 | 3,252 | 0 | `024ff4874f0030f0` |
| esp_prog | 46 | 45 | 45 | 1 | 14 | 132 | 0 | 880,948 | 0 | `2af46792f43e7e1b` |
| fb_t2q_fresh | 139 | 115 | 115 | 24 | 124 | 786 | 0 | 155,564,367 | 12,913,832 | `e1fd92c3fc4c095a` |
| fb_t2q_human | 139 | 118 | 118 | 21 | 115 | 751 | 0 | 127,332,988 | 10,626,082 | `98089c7208d08750` |
| fb_t2q_pairs | 139 | 115 | 115 | 24 | 124 | 786 | 0 | 155,564,367 | 12,913,832 | `3b735e01b3d17ab3` |
| fb_t2q_pairs2 | 139 | 118 | 118 | 21 | 103 | 662 | 0 | 117,171,525 | 13,811,779 | `f5b9e2c90feec933` |
| flat_hierarchy | 127 | 127 | 127 | 0 | 2 | 330 | 0 | 5,283,358 | 0 | `c98734013d5dfea2` |
| glasgow_revC | 811 | 742 | 742 | 69 | 278 | 2,394 | 0 | 221,818,923 | 18,581,613 | `fa311889f0d0b6b5` |
| haasoscope_pro_max_test | 544 | 334 | 334 | 210 | 169 | 968 | 0 | 2,043,453,943 | 123,963,592 | `a2daa3c66ecda094` |
| lvds_converter_dualclk | 54 | 54 | 54 | 0 | 17 | 158 | 0 | 1,547,820 | 0 | `ec5ed63eec897387` |
| orangecrab_ext_pll | 735 | 547 | 547 | 188 | 143 | 1,438 | 0 | 248,571,365 | 29,211,651 | `3309b8d3655252ed` |
| qfn_csi_underpad_diff | 4 | 4 | 4 | 0 | 3 | 16 | 0 | 1,511,886 | 0 | `83f91e23ce3360f2` |
| qfn_diffpair_escape | 1 | 1 | 1 | 0 | 0 | 1 | 0 | 4 | 0 | `fc071c4d42d217e4` |
| qfn_interior_pads | 3 | 3 | 3 | 0 | 0 | 3 | 0 | 38 | 0 | `8dc7bf63837fe4a9` |
| qfn_underpad_coupling | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | `36097d1896f2e6a7` |
| rp2350_fpga_eensy_prePlane | 227 | 181 | 181 | 46 | 78 | 706 | 0 | 109,503,618 | 6,442,501 | `f862a70937961fae` |
| sonde_u | 66 | 66 | 66 | 0 | 3 | 156 | 0 | 1,221,785 | 0 | `a315ee5c1b6e642b` |
| splitflap_driver | 201 | 201 | 201 | 0 | 96 | 652 | 0 | 9,764,432 | 0 | `9fb9d28264d06396` |
| tigard | 290 | 290 | 290 | 0 | 110 | 890 | 0 | 16,381,098 | 0 | `8b88ca2ed32bc21f` |
| ulx3s | 827 | 689 | 689 | 138 | 259 | 2,063 | 0 | 576,621,669 | 45,586,134 | `cf99e54eb8576bc4` |
| watchy | 192 | 178 | 178 | 14 | 73 | 495 | 0 | 7,169,693 | 0 | `7a25e6d79247e5c3` |
| **Total** | **4,688** | **3,932** | **3,932** | **756** | **1,711** | **13,395** | **0** | **3,799,367,079** | **274,051,016** |  |

No default run timed out or stopped early. No pin was missing and the verifier
dropped no net. No KiCad open was on a net the router called complete. This last
check cannot detect the different counts within `+3V3` on glasgow_revC.

## Replay

The measured source was `d59a3ce9449e472ba4c964393054fc19edf65c19`. This branch adds
only the sweep folder to it. Use PowerShell 7.3 or newer from the repository root in
the Visual Studio 2026 x64 developer environment. The original Release build used
Ninja, AMD Clang 24.0.0git (`522f87a2aede45bb5060a6a1972ac45945c07138`),
`x86_64-pc-windows-msvc` and `-O3 -DNDEBUG`. The executable SHA-256 was
`a124f84cdc1f2f05e0b1dccc68297504675db61af1de6063f849e6d82c452122`.

The host was Lee's Windows 11 Pro PC, AMD Ryzen 9 9950X3D2, 16 cores and 32
threads. KiCad 10.0.9 supplied Python 3.11.18. The other scripts ran with
Python 3.15.3. The run used ordinary pages, default worker selection and
stripped pours. The 3,600-second outer cap did not fire. Seconds in the raw
files are from an **in use** PC.

### Check the filed rows without routing

```powershell
$O = 'bench/sweeps/2026-12-16_open-connection-ledger'
python tools/hidden.py python "$O/readme_tables.py"
```

This prints the tables, compares both benchmarks with their records and checks
row identities, cause totals and off-board counts.
[bench_demos.json](bench_demos.json) and [bench_krt.json](bench_krt.json)
retain counts, phases, notes, pad explanations and hashes. [condense_bench.py](condense_bench.py)
omits console output and verbose via-search histories. [gaps_demos.json](gaps_demos.json)
and [gaps_krt.json](gaps_krt.json) are the raw reports. The grouped totals are in
[summary_demos.json](summary_demos.json) and [summary_krt.json](summary_krt.json).

### Rebuild and regenerate both ledgers

Use a fresh scratch directory outside the repository. Keep the output folders
for the probes. The commands below leave the filed results untouched.

```powershell
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$O = 'bench/sweeps/2026-12-16_open-connection-ledger'
$W = 'D:/hr-work/item41-replay'
$KP = 'C:/Program Files/KiCad/10.0/bin/python.exe'
$D = 'C:/Program Files/KiCad/10.0/share/kicad/demos'
$R = "$W/build/hyperroute.exe"
$demo = @(
    'ecc83/ecc83-pp', 'interf_u/interf_u', 'pic_programmer/pic_programmer',
    'stickhub/StickHub', 'multichannel/multichannel_mixer-unrouted',
    'complex_hierarchy/complex_hierarchy',
    'kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213', 'video/video'
) | ForEach-Object { "$D/$_.kicad_pcb" }
$source = foreach ($board in $demo) { '--source-board'; $board }
$common = @('--router', $R, '--explain-unrouted', '--route-timeout', '3600')
python tools/hidden.py cmake -S . -B "$W/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=C:/TheRock/build/lib/llvm/bin/clang++.exe
python tools/hidden.py cmake --build "$W/build" --parallel
python tools/hidden.py $KP tools/bench.py @common --demos --out "$W/out-demos" --json "$W/out-demos/bench_demos.json"
python tools/hidden.py $KP tools/bench.py @common --boards bench/corpus/krt --out "$W/out-krt" --json "$W/out-krt/bench_krt.json"
foreach ($suite in 'demos', 'krt') {
    $out = "$W/out-$suite"
    $bench = "$out/bench_$suite.json"
    $boards = if ($suite -eq 'demos') { $source } else { '--boards'; 'bench/corpus/krt' }
    python tools/hidden.py $KP tools/gap_report.py $out --bench-json $bench @boards --grouped --json "$W/gaps_$suite.json" --summary-json "$W/summary_$suite.json"
    python tools/hidden.py python "$O/condense_bench.py" $bench $out "$W/bench_$suite.json"
    python tools/hidden.py $KP "$O/ledger_rows.py" "$W/gaps_$suite.json" $out "$W/ledger_$suite.json" "$W/ledger_$suite.csv"
}
python tools/hidden.py python "$O/readme_tables.py" --data-dir $W agreement-demos agreement-krt causes-by-board
```

### Reproduce the screens and probes

Continue in the same shell. The four `screens_*.json` files specify the exact
options and boards for each run. The loop takes the board names and arguments
from them and recalculates the results. The two fab-tier runs deliberately test
relaxed settings. Expect the new violations above.

```powershell
foreach ($name in 'demos', 'repair_demos', 'repair_krt', 'krt') {
    $suite = if ($name.EndsWith('krt')) { 'krt' } else { 'demos' }
    $cases = Get-Content -Raw -LiteralPath "$O/screens_$name.json" | ConvertFrom-Json
    $collect = @('--screen', 'default', '', "$W/out-$suite/bench_$suite.json")
    foreach ($case in ($cases | Select-Object -Skip 1)) {
        $out = "$W/$name-$($case.screen)"
        $inputs = foreach ($row in $case.boards) {
            if ($suite -eq 'krt') { "bench/corpus/krt/$($row.board).kicad_pcb" }
            else { $demo | Where-Object { [IO.Path]::GetFileNameWithoutExtension($_) -ceq $row.board } }
        }
        $options = $case.router_args -split ' '
        python tools/hidden.py $KP tools/bench.py @common --out $out --json "$out/bench.json" @inputs -- @options
        $collect += @('--screen', $case.screen, $case.router_args, "$out/bench.json")
    }
    python tools/hidden.py python "$O/screen_summary.py" "$W/screens_$name.json" @collect
}
$krt = (Get-Content -Raw -LiteralPath "$W/bench_krt.json" | ConvertFrom-Json) |
    Where-Object { $_.score.unconnected } |
    ForEach-Object { "bench/corpus/krt/$($_.board).kicad_pcb" }
python tools/hidden.py $KP "$O/probe_reroute.py" "$W/out-demos" "$W/probes" $R "$W/probes_demos.json" $demo[3] $demo[1] $demo[7]
python tools/hidden.py $KP "$O/probe_reroute.py" "$W/demos-portfolio-16" "$W/probes-port16" $R "$W/probes_interf_u_portfolio16.json" $demo[1]
python tools/hidden.py $KP "$O/probe_reroute.py" --resume-only "$W/out-krt" "$W/probes-krt" $R "$W/probes_krt_resume.json" @krt
python tools/hidden.py python "$O/readme_tables.py" --data-dir $W
```

Compare the scores, causes, DRC and expansion counts. A new KiCad import assigns
fresh copper UUIDs. Paths and timings also change. Whole JSON file hashes are
therefore unsuitable for comparing independent runs.
