# The completeness gaps, cause by cause (2026-11-22)

Evidence for the plan revision of 2026-11-22 ([docs/PLAN.md](../../../docs/PLAN.md), section 1,
"2026-11-22: the completeness gaps, cause by cause", and items 36 to 41). Lee asked for a plan to
route interf_u, StickHub, multichannel_mixer-unrouted, kit-dev-coldfire-xilinx_5213 and video
completely. This folder says why each connection that is open today is open.

**Nothing here changes the router, and nothing here is a benchmark record or a measurement of
speed.** The runs were made on a 2-core cloud machine shared with other sessions; routed counts,
causes and expansion counts do not depend on the machine, and the seconds in the files mean
nothing.

## How it was made

- `main` at `a29d38c` (build `/tmp/b-gapplan`, GCC, `-DKR_BUILD_TESTS=OFF`), KiCad 10.0.8 and
  its demos. `main` moved to `9ecbdb9` (plan item 11, an option) while this was being made: the
  default routing of the two builds was compared on interf_u and StickHub (identical sessions
  and expansions), and item 11's own record says all 8 are byte-identical.
- `python3 tools/bench.py --demos --route-timeout 1200 --router BUILD/hyperroute
  --explain-unrouted --out DIR --json F.json --md F.md`, which routes each demo with its
  project's rules and scores it with KiCad's count and DRC.
- **video was killed for memory in that run** ("router exited with -9" in
  `runs/default_7boards.md`): every session's shell on the machine shares one memory limit and
  other sessions were routing video at the same time. That is not a router failure. video was
  run again alone (`runs/default_video.*`) and that run is the one used.
- `--explain-unrouted` adds its own searches to the expansion count, so the totals here are a
  few per cent above record `pc/0003`'s (coldfire 199,886,997 against 192,474,031). Compare
  expansions only between two runs of this folder that both have the option.
- The classes come from `scripts/classify.py`; the off-board pads from `scripts/offboard.py`.
  Both use KiCad's Python module (`/usr/bin/python3`).

## Lee's five counts are confirmed

KiCad's count on the routed boards, 0 new DRC violations on each. They are record `pc/0003`'s.

| board | routed (KiCad) | open | new DRC | vias | the router's own count |
|---|---|---|---|---|---|
| interf_u | 198/200 | 2 | 0 | 77 | 198/200 |
| StickHub | 224/226 | 2 | 0 | 65 | 231/233 |
| multichannel_mixer-unrouted | 160/200 | 40 | 0 | 34 | 160/200 |
| kit-dev-coldfire-xilinx_5213 | 516/534 | 18 | 0 | 297 | 525/542 (17 open: it never saw one net, below) |
| video | 1347/1458 | 111 | 0 | 707 | 1360/1471 |
| ecc83-pp, pic_programmer, complex_hierarchy | 20/20, 125/125, 112/112 | 0 | 0 | | |

The router counts some connections KiCad does not (pads KiCad already sees as joined); the open
counts agree on every board but coldfire.

## The classes, and what "shown" means

Each pad the router's report lists as not joined is put in the first class that fits
(`scripts/classify.py` has the tests):

| class | test | shown or inferred |
|---|---|---|
| off the board | the pad's copper is not wholly inside the board outline, by KiCad's polygons | shown |
| lost by the reader | KiCad counts a connection open on a net the router's report does not list, and the reader warns that a pin was not found | shown |
| no blocker | the router's search after the run finds a path with `conflict_cells` 0, `reverse_cells` 0 and no blocker: a legal path it did not take (`AGENTS.md`, "Traps") | shown |
| boxed in | no path even with every other net's routing ignored (`kind` "static") | shown; no pad is in this class |
| fine pitch | a surface-mount pad on a part where a track of the default width does not fit between two neighbouring pads at the default clearance, blocked by other nets | the block is shown; that the pad's position is the cause is inferred |
| congestion | any other pad blocked by other nets | the block is shown; the cause is inferred |

Two of these are split further in the tables: **reverse only** is a pad whose best path has no
conflicting cell of its own (`conflict_cells` 0) and is refused because stamping it would put
other nets' vertices in conflict (`reverse_cells` above 0). **Copper** is a pad with other nets'
copper on its best path. No pad on the five boards is reported with no legal grid terminal (the
grid or an off-grid pad), a time limit or an iteration limit, so those causes are 0, shown.
"A rule the router applies more strictly than KiCad" is not shown anywhere; the reverse-only
class is where it would be, and plan item 40 measures it.

## Cause table

Connections, by KiCad's count. `causes/*.causes.json` has one row per pad.

| cause | interf_u | StickHub | multichannel | coldfire | video | all |
|---|---|---|---|---|---|---|
| a pad off the board | | | 40 | | | 40 |
| lost by the DSN reader | | | | 1 | | 1 |
| no blocker: a clear path, not taken | | | | 1 | 10 | 11 |
| reverse only | | | | 6 | 29 | 35 |
| fine-pitch pad, other nets' copper on the path | | | | 10 | 71 | 81 |
| congestion, other nets' copper on the path | 2 | 2 | | | 1 | 5 |
| boxed in; no grid terminal; time or iteration limit | | | | | | 0 |
| **open** | **2** | **2** | **40** | **18** | **111** | **173** |

Of the 35 reverse-only pads, 28 are fine-pitch pads (22 on video, 6 on coldfire) and 7 are pads
of two PLCC sockets and an SOIC on video. StickHub's two pads are one obstruction (the same 6
cells of +3.3V); the classifier files U1-28 under fine pitch and C13-1 under congestion, and the
table counts both as congestion at the part's corner.

## Board by board

### multichannel_mixer-unrouted: 40 of 40 are pads off the board

`offboard_pads.json`, from `scripts/offboard.py` (the board's outline polygon and each pad's
polygon, intersected). All 8 demos were checked, since Lee's rule (plan decision 30: a pad not
wholly inside the outline is off the board, and its connections are not attempted and not
counted) would change any board that had one.

| board | pads | wholly outside the outline | straddling the outline | outlines, cut-outs |
|---|---|---|---|---|
| ecc83-pp | 33 | 0 | 0 | 1, 0 |
| interf_u | 379 | 0 | 0 | 1, 0 |
| pic_programmer | 247 | 0 | 0 | 1, 0 |
| StickHub | 278 | 0 | 0 | 1, 0 |
| multichannel_mixer-unrouted | 327 | **44**, on 19 parts | 0 | 1, 0 |
| complex_hierarchy | 165 | 0 | 0 | 1, 0 |
| kit-dev-coldfire-xilinx_5213 | 825 | 0 | 0 | 1, 0 |
| video | 2118 | 0 | 0 | 1, 0 |

- The 19 parts: C15 to C21, IC3, R15 to R25. The 44 pads are on 20 nets; 4 of those nets have
  every pad off the board.
- **Each of the 40 connections KiCad counts open on the routed board has an off-board pad at
  one end (16) or at both (24); none has neither.**
- By pads (`scripts/netcount.py`): the sum over nets of pads less one is 200; with the off-board
  pads left out it is 160. The router routes 160.
- By KiCad's own count (`scripts/offscore.py`), with the 44 pads taken off their nets in a copy:
  the stripped board has 160 open connections and the routed board has 0. **By the rule the
  board is complete today and reads 160/160.**
- The router's report gives the same reason for all 44 pads: "outside the board outline".
- Straddling pads: none on any demo, so the choice of counting a straddling pad as off the board
  changes nothing here. The router's present test is the pad's centre, which would call a
  straddling pad with its centre inside "on the board"; plan item 36 changes the test.

### interf_u: 2, both at the PGA

| net | pad | best path | conflicting cells | nets with copper on it |
|---|---|---|---|---|
| /MA10 | U9-C9 | 64.8 mm, no via | 81 (90 in reverse) | /OE- 42, GND 26, /MA0 13 |
| /DONE | U9-L11 | 135.8 mm, 4 vias | 7 (8 in reverse) | /SEL_LPT 5, /PC-A2 2 |

- Each net routes alone on the empty board (`seeded/interf_u.result.json`, stage 1: 2/2), so
  neither pad is boxed in by fixed obstacles.
- **Negative, kept.** With the two nets routed first and kept as fixed copper, then the rest
  routed (`scripts/seeded.py`): 192/200 by KiCad, 0 violations. Worse than 198.
- A larger work budget changes nothing: the board does not reach the budget (below).

### StickHub: 2, at one corner of the QFP

+1V8 at U1-28 and C13-1; KiCad's two open connections are C13-1 to U1-28 and U1-25 to U1-28.
Both pads' best paths are stopped by the same 6 cells of +3.3V. U1's pins 25 and 28 are +1V8 and
pin 26, between them, is +3.3V; the capacitors C4 and C13 (+1V8) and C5 (+3.3V) sit outside.

- +1V8 routes alone on the empty board (7/7).
- **The designer's board routes the corner with tracks**, and the whole board passes KiCad's DRC
  with no violation and nothing open: pin 28 straight out to C13, pin 26 straight out to C5, and
  pin 25 to C4 and on round the outside of C5 to C13 at 0.15 mm. So a legal layout exists at the
  board's rules. Whether it exists on our grid with our margin is not shown.
- **Negative, kept.** +1V8 routed first and kept: 222/226; +3.3V's C5-1 and U1-26 are then
  "boxed in: no path even ignoring other nets' routing", and KiCad reports 13
  `solder_mask_bridge` violations (tracks under the logo on the mask layer).
- `--escape-planner`: 224/226, unchanged (the planner skips this part). A larger budget: unchanged.

### kit-dev-coldfire-xilinx_5213: 18

| cause | connections | which |
|---|---|---|
| lost by the DSN reader | 1 | `Net-(BDM_PORT101-P22-Pad26)`: BDM_PORT101-26 to TA-101 pad 1 |
| no blocker | 1 | GND, C115-2 (8.98 mm, 1 via, no conflict either way) |
| reverse only | 6 | U102 pins 18, 29, 44, 45, 46, 54 |
| fine pitch, copper on the path | 10 | U102 pins 16, 36, 38, 61, 62, 70, 78, 84, 95; U301-46 |

- **The reader.** The DSN has `(pins BDM_PORT101-26 "TA-101"-1)`. The router warns "pin TA-101
  not found" and "pin -1 not found", routes "0/0 connections" when asked for that net alone,
  writes no wire for it, and does not list it as unrouted. No other demo's DSN has a quoted
  reference in a pin.
- U102 is a 100-pin LQFP and U301 a 144-pin TQFP, both 0.5 mm pitch with 0.2 mm between pads.
  The default class is 0.2 mm wide with 0.15 mm clearance, so no track passes between pads.
- **With `--escape-planner`: 532/534, 0 new DRC** (`runs/planner_*`), 416 vias against 297,
  288,426,034 expansions against 199,886,997 (with `--explain-unrouted`'s searches; the routing
  totals `pc/0003` and item 29 use are 287,853,392 against 192,474,031, +49.6%); 175 of 183 fine-pitch pins get an escape, 156 are
  used. Open then: the reader's net, and /DDAT2 at U102-83 (reverse only: 0 cells, 4 in reverse).

### video: 111

| part | footprint | pitch (mm) | pads open | copper on the path | reverse only | no blocker |
|---|---|---|---|---|---|---|
| U24 | PQFP-160 | 0.65 | 29 | 23 | 6 | 0 |
| U22 | TQFP-100 | 0.5 | 27 | 21 | 2 | 4 |
| U11 | PQFP-160 | 0.65 | 17 | 14 | 3 | 0 |
| U23 | PQFP-100 | 0.65 | 15 | 10 | 3 | 2 |
| U10 | PQFP-160 | 0.65 | 13 | 3 | 8 | 2 |
| U8, U9 | PLCC84, PLCC68 (through-hole sockets) | 2.54 | 6 | 0 | 6 | 0 |
| U4, U5 | SOIC-20W | 1.27 | 2 | 1 | 1 | 0 |
| C7, R27 | 1206 | | 2 | 0 | 0 | 2 |
| **all** | | | **111** | **72** | **29** | **10** |

- 101 of the 111 pads are on the five QFPs.
- **Rip-up repair and the second chance after clean-up run no search on this board.** The
  report's phases: second chance 93,834,759 expansions in 1,721 searches; repair 0 and 0;
  clean-up 51,528,215; second chance after clean-up 0 and 0; and the note "rip-up repair
  stopped at its work budget". The budget is `max(65M, 10% of negotiation's)`, and negotiation
  is 510,705,762. On coldfire the same two phases take 33,004,227 and 7,985,700 expansions.
- **With `--escape-planner`: 1365/1458, 0 new DRC** (`runs/planner_video.*`; the third
  attempt, after two were killed for memory on the shared machine): 18 more connections, 1044
  vias against 707, 1,592,498,128 expansions against 805,686,202 (+97.7%); both totals include
  `--explain-unrouted`'s searches after routing, and the routing totals `pc/0003` and item 29
  use are 1,433,824,185 against 715,031,871 (+100.5%). 572 of 695
  fine-pitch pins get an escape and 456 are used. Rip-up repair and the second chance after
  clean-up again run no search. Open then, 93 pads (`causes/video-planner.causes.json`):

  | | copper on the path | reverse only | no blocker | all |
  |---|---|---|---|---|
  | fine-pitch pads | 26 | 50 | 3 | 79 |
  | other pads | 2 | 9 | 3 | 14 |
  | all | 28 | 59 | 6 | 93 |

  By part: U11 37, U24 21, U23 10, U22 9, others 16. The classifier's cross-check names 4
  connections there as "open on nets the router does not list"; they are nets whose names
  KiCad and the DSN spell differently (`//PCRD`, `.../BE0#`), not a disagreement: both count
  93 open.

## What the other routers reached (record 0013, 2026-11-19)

"v" is new DRC violations; 199 is the most KiCad lists of one type.

| board | HyperRoute today | fastroute | Freerouting | pcb-routing | AutoRoute | KiCad Routing Tools |
|---|---|---|---|---|---|---|
| interf_u | 198/200, 0 v | **200, 0 v** | **200, 0 v** | **200, 0 v** | 198, 25 v | 200, 632 v |
| StickHub | 224/226, 0 v | 225, 108 v | 221, 130 v | 225, 0 v | 103, 452 v | 225, 568 v |
| multichannel | 160/200, 0 v | 165, 64 v | 200, 73 v | 160, 0 v | 86, 195 v | 160, 421 v |
| coldfire | 516/534, 0 v | 524, 199 v | not finished | not finished (527, 0 v with options outside its defaults) | 476, 56 v | 534, 842 v |
| video | 1347/1458, 0 v | 1458, 199 v | not finished | refused the board | 1348, 184 v | not finished |

- interf_u: three routers route it completely with no violation. A clean complete routing exists.
- StickHub: no router reaches 226. One reaches 225 cleanly. Which connection each leaves was not
  kept, so nothing here says whether theirs is one of our two.
- multichannel: every count above 160 is copper run to pads off the board, with violations.
- coldfire: the only complete result has 842 violations. The best clean result, 527, is below
  ours with the planner (532).
- video: the only complete result has 199 or more violations. No clean router finishes it.

## Three experiments (none is a change in this pull request)

**A larger work budget** (`runs/budget400M_*`): a local build with `kExtraWorkFloor` raised from
`65'000'000` to `400'000'000` in `src/router_internal.hpp`, nothing else changed.

| board | routed (KiCad) | new DRC | expansions, with the option | against the default run here | what changed |
|---|---|---|---|---|---|
| interf_u | 198/200 | 0 | 58,260,888 | the same | nothing: the budget is not reached |
| StickHub | 224/226 | 0 | 6,637,516 | the same | nothing |
| coldfire | **517/534** | 0 | 206,747,152 | +3.4% | GND C115-2 routed; the second chance after clean-up 7,985,700 to 14,882,148 |
| video | **1359/1458** | 0 | 1,117,027,468 | +38.6% | +12; repair 228,480,544 expansions in 17,207 searches, 5 nets completed; 15 nets gain from a whole-board detour; no "no blocker" pad left; repair still ends at the budget, and the second chance after clean-up still runs 0 searches |

So the connections with a clear path are there to be had, and a larger floor is far too dear a
way to get them.

**Pours kept** (`runs/keep-pours_*`, `--keep-pours`): coldfire 444/478, StickHub 97/128,
interf_u 141/164 with 4 new `starved_thermal` violations. Not an easier measure today.

**The designers' own boards** (`scripts/origdrc.py`, `scripts/nopour.py`; the demos as they
ship): interf_u, StickHub, coldfire and video have nothing open; StickHub, coldfire and video
have no DRC violation and interf_u has 3 (two `starved_thermal`, one `copper_edge_clearance`).
With their pours unfilled, 3, 33, 112 and 218 of their connections are open: those are made by
pours. On the benchmark's stripped boards the router has to make them with tracks.

## What was not obtained, and what is not shown

- Whether StickHub's last connections, and video's, can be routed with no violation at the
  boards' rules. No router does it; that does not show it cannot be done.
- Which of the two conflict tests is right for the 35 reverse-only pads.
- The other routers were not re-run: record 0013 is three days old, and their routed boards
  were not kept, so their paths could not be compared with ours.
- The gates and the test suite of the router were not run: nothing in the router changed.

## Files

| path | what |
|---|---|
| `runs/default_7boards.*`, `runs/default_video.*` | the benchmark at default settings with `--explain-unrouted` (video in the first is the killed run) |
| `runs/default_*.route.json` | the router's reports for the five boards |
| `runs/planner_*` | coldfire and StickHub, and video, with `--escape-planner` |
| `runs/budget400M_*` | the budget experiment |
| `runs/keep-pours_*` | the three boards with their pours kept |
| `causes/*.causes.json` | one row per open pad with its class, part, pitch and blockers |
| `offboard_pads.json` | every pad of the 8 demos that is not wholly inside its outline |
| `seeded/*.result.json` | the failing nets routed first, then the rest |
| `scripts/` | `offboard.py`, `netcount.py`, `offscore.py`, `classify.py`, `seeded.py`, `origdrc.py`, `nopour.py` |

To make a board's cause table again:

```
python3 tools/bench.py --router BUILD/hyperroute --explain-unrouted --out OUT BOARD.kicad_pcb
/usr/bin/python3 scripts/offboard.py offboard.json BOARD.kicad_pcb
/usr/bin/python3 scripts/classify.py NAME OUT/NAME.kicad_pcb OUT/NAME.dsn OUT/NAME.route.json \
    OUT/NAME.routed.drc.json offboard.json NAME.causes.json
```
