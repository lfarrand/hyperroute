# kicad-pcb-workflow second review, 22 December 2026

The first review (Phase T, items 116 to 126) read the source and used web search. This one adds a deep research report.
The source did not change after the first review. We used its lessons to test our DC load check and found two gaps.
[Phase AQ](../../PLAN.md#phase-aq-2026-12-22-inputs-of-the-dc-load-check-items-324-and-325) adds items 324 and 325. Item 289 now uses Freerouting 2.6.0.

## Sources and scope

Parallel CLI ran [this prompt](PROMPT.txt) on `ultra` as `trun_a9856c0370424028817313d8a515f4e1`.
[REPORT.md](REPORT.md) is the reply as received, without the spaces at the ends of four lines. The prompt names neither this project nor its author.

We read [kicad-pcb-workflow](https://github.com/hminhphi/kicad-pcb-workflow/tree/7d457ccd2f8246f9cb9e9ef71db79e9de0bae45d) at
`7d457ccd2f8246f9cb9e9ef71db79e9de0bae45d` (29 November 2026, MIT). It has two commits, no release, no issue and no pull request.
Its companion `hminhphi/kicad-power` is still at `12bd2987`. None of the seven forks has a new commit.
We copied no code and ran none of its scripts.

## Test 1: several pads with one number

The upstream current check takes all pads with the same reference and number as one terminal. `--dc-cases` refuses them.
`set_terminals` in [`src/dc_cases.cpp`](../../../src/dc_cases.cpp) stops when the count of matching pads is not 1.

We counted such pads on the 11 KiCad demo boards and the 21 KRT boards that are smaller than 8 MB.
**172 terminals (522 pads) share a reference, a pad number and a net.** Some examples:

| Board | Terminal | Pads | Net |
|---|---|---|---|
| RoyalBlue54L Feather | `U5-41` | 18 | GND |
| RoyalBlue54L Feather | `U2-33` | 11 | GND |
| CM5_MINIMA | `J101-1` | 4 | GND |
| video | `P1-2` | 4 | GND |
| StickHub | `J7-MP` | 2 | GND |

A case with `U5-41` and a case with `J7-MP` both stop with "missing or ambiguous pad".
Thus the ground pad below a chip, which often carries the largest current, can not be a load.

## Test 2: an old zone fill

The guide tells the user to supply a board with saved zone fills. The command does not check them.
We put one 1 mm track of a different net across the ground pour and did not refill the zones.
Then we refilled a copy with KiCad 10.0.9. Each case takes 1 A from GND at one pad, with a 250 µm solver grid.

| Board and terminal | Saved fill | Old fill, new track | After the refill | No fill |
|---|---|---|---|---|
| ecc83, `R4-2` to `P3-2` | 8.805 mV | **8.808 mV, exit 0** | exit 4: no copper path | exit 4: no copper path |
| StickHub, `J1-4` to `C38-2` | 5.069 mV | **5.068 mV, exit 0** | 9.317 mV | exit 4: no copper path |

- With the old fill, the command gives no warning. On ecc83 it reports a voltage drop for a path that does not exist.
- On StickHub the correct drop is 1.84 times the reported drop.
- With no fill, the message does not say that the zone has no fill.
- `--audit-board` reports `complete-clean` for the first ecc83 board and `drc-failed` for the board with the old fill. The DC command does not use that result.

Limits: we tested two boards and one kind of change. RoyalBlue54L did not complete in 60 seconds on a busy PC, so it gives no figure.
The binary came from an item 246 branch build. That branch does not change the two code paths above.

## Claims that we checked

- **Freerouting 2.6.0 is available.** The [release](https://github.com/freerouting/freerouting/releases/tag/v2.6.0) is dated 25 November 2026. Version 2.5.0 is dated 5 October 2026.
- **Its author reports a large gain.** For 1,142 PCBench boards with planes, the notes give 63.8% to 90.2% completely routed and 63.5% to 90.0% clean.
  The time increased from 6,457 to 13,463 seconds. These are the figures of the author. We did not repeat them.
- **Its jar needs Java 25.** All 1,188 of its own class files have version 69. With Java 21, our bench reports only "router exited with 1".
  With JDK 25 the same command completes. KiCad 10.0.9 counts 20 of 20 connections on ecc83-pp (7 s, no new violation)
  and 125 of 125 on pic_programmer (34 s, 26 new violations: 20 for track width and 6 for clearance). The PC was busy, so the times are only a guide.
- **A track lock is between the width and the layer in the file.** Our reader does not depend on the field order.
- **The upstream lesson about the DRC exit code is not exact.** `kicad-cli pcb drc` gives exit code 5 for violations only with `--exit-code-violations`.
- **The limit of 18 passes is not general.** The report describes a minimum of 8 passes and a stop after 10 passes without a gain.
- **KiCAD-MCP-Server 2.10.0 is available** (3 December 2026).

We did not check the report's statements about IPC-2152, the semiconductor guides and the other projects.

## What became an item

- **324. Several pads with one number as one DC terminal.** Test 1 is the evidence.
- **325. Check the zone fills before a DC result.** Test 2 is the evidence.
- **289 (changed).** The comparison names Freerouting 2.6.0 or a later release. It also repeats the comparison on our 29 boards.
  The last records with Freerouting used 2.5.0. Lee asked for the newest version of each tool on 22 December 2026.

## What did not become an item

- **Automatic selection of "structural" nets to route first.** The author reports 31 open connections before and 13 to 15 after, on one board, without a control.
  The report found no controlled study. Item 245 gives a bus a crossing order, and item 275 lets the user state an order.
  `AGENTS.md` lists the `order` schedule of item 28 as ruled out. This is not new evidence.
- **One via for each ground pin, one layer for a pour and a tie below 10 mm.** The report found no standard with these limits.
- **Trouting and kicad-route.** Trouting (MIT, 0.5.1) predicts zone fills. kicad-route (MIT) checks that a route changes no other board data.
  We did not run them. Examine Trouting as one more router when item 289 starts.
- **The KiCad 10.0.9 corrections to the DSN export.** All open items already use 10.0.9. Item 223 compares our export with it.
- **An editor that overwrites a script's change.** `--pcb-out` can not replace the input, and the plugin checks the board digest.
