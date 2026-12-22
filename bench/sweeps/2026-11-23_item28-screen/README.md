# Item 28: how negotiation converges, and every candidate screened on the 8 demos (2026-11-23)

A screen of counts, not a timing. Every figure here is a routed count, a session hash or an
expansion count: the same on every machine and for every thread count. No time from this run is
reported, and none should be read from `screen.json`.

**Where and how.** Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, Windows 11 Pro,
KiCad 10.0.8), in use, 2026-11-23, 09:50 to 11:05 UTC. The binary is the branch's Clang build at
`00546dc` (`main` `94b14aa` merged in), the one `../2026-11-23_item28-default-path/` timed.
`main` `7e4bbca` (#73, item 13: "the same sessions and expansions" as before it) was merged into
the branch after the screen (`fb5b734`) and was not screened again. The 8 demos were exported by
`tools/ab_bench.py --demos` (`kicad_roundtrip.py prepare`, with each project's rules), and each
variant was run once with `--profile-nets` and `--converge LIST` (`sweep.py`; one round, three or
four variants a group, the groups side by side). With no `--converge` the sessions and the
expansions are those of `main` on all 8 boards (the default-path run, and this one's "(none)" row
against it).

**Files.**

- `screen.md`: the table below, made by `gen.py` from the runs; `screen.json`: one row per
  variant and board (routed, expansions, searches, session hash, whether the session is the
  default's).
- `default-per-pass.md`: the per-pass record of the default on all 8 demos
  (`tools/convergence.py --markdown`).
- `default-tail-small-boards.txt`: `tools/convergence.py --last 5` on the five boards that end
  with few nets in conflict (which nets, where, for how long, at what cost);
  `default-tail-large-boards.txt`: the summary lines of the same for interf_u, coldfire and video
  (their tails name 34 to 254 nets each and are not kept here).
- `sweep.py`, `gen.py`: what ran, with the PC's paths.

## What the per-pass record shows

| board | routed | passes | negotiation exp | pass 1 | last pass | last/first | nets in the last pass | in conflict at the end |
|---|---|---|---|---|---|---|---|---|
| pic_programmer | 125/125 | 17 | 4,948,442 | 471,811 | 211,852 | 0.45 | 3 | 2 |
| StickHub | 231/233 | 40 | 5,964,413 | 284,358 | 16,862 | 0.06 | 2 | 2 |
| complex_hierarchy | 112/112 | 9 | 911,873 | 222,856 | 6,788 | 0.03 | 1 | 0 |
| ecc83-pp | 20/20 | 2 | 51,968 | 30,284 | 21,684 | 0.72 | 6 | 0 |
| multichannel_mixer-unrouted | 160/200 | 10 | 3,858,093 | 408,249 | 40,881 | 0.10 | 3 | 0 |
| interf_u | 198/200 | 19 | 21,761,753 | 884,247 | 1,342,471 | 1.52 | 43 | 41 |
| kit-dev-coldfire-xilinx_5213 | 526/543 | 16 | 106,811,839 | 5,720,383 | 5,636,417 | 0.99 | 67 | 68 |
| video | 1360/1471 | 15 | 510,705,762 | 20,046,706 | 34,618,249 | 1.73 | 222 | 227 |

- **pic_programmer's tail is a few large nets rerouted whole.** From pass 9 on, 2 to 4 nets are
  in conflict per pass, yet each pass costs 145,000 to 212,000 expansions (31% to 45% of pass 1),
  and the most expensive net takes 40% to 58% of its pass. The nets are GND,
  `/pic_sockets/VCC_PIC`, `/DATA-RB7` and once `/CLOCK-RB6`, each 6 to 13 vertices in conflict
  inside one patch of about 22 by 27 cells. They do not trade the same cells: none of the 11 entries of
  the last five passes is at the cells of an earlier pass. GND is in conflict for 14 passes in a
  row. This is what `tail-partial` and `big-partial` aim at, and why they cut its expansions most.
- **StickHub never converges.** `+1V8` and `+3.3V` are in conflict in all 40 passes; in the last
  five, in one small region (x 124 to 136, y 253 to 270 in cells), each pass at different cells; the
  pass limit ends negotiation and the endgame leaves 231/233. The last passes are cheap
  (17,000 to 140,000 expansions); its cost is the count of passes.
- **interf_u, coldfire and video are not converging when negotiation stops.** Their last pass
  costs 1.52x, 0.99x and 1.73x their first; 34, 53 and 187 nets are in conflict in every one of
  the last five passes; almost nothing is repeated at the same cells (0, 2 and 0 entries).
  Nothing that acts only once few nets are left (`handoff`, `tail-partial`) ever acts on them.
- complex_hierarchy, multichannel_mixer and ecc83-pp reach no conflict at all.

## The candidates

The bar (plan item 28, **Done when**): pic_programmer at most 2,987,956 expansions (half of
5,975,912; half of today's 5,311,093 would be 2,655,546) with 125/125, no demo routing fewer,
coldfire's and video's expansions not higher, 0 new DRC. "same" is the default's session;
"same routes" is its session with other expansions; otherwise the change in routed connections
(when there is one) and the expansions as a multiple of the default's.

| `--converge` | pic | StickHub | complex | ecc83 | mixer | interf_u | coldfire | video | verdict |
|---|---|---|---|---|---|---|---|---|---|
| (none) | 125/125, 5,311,093 | 231/233, 6,632,984 | 112/112, 1,020,459 | 20/20, 51,968 | 160/200, 5,026,043 | 198/200, 57,178,706 | 526/543, 192,475,837 | 1360/1471, 715,031,871 | today |
| `order` | 0.988x | -1, 1.402x | same routes, 1.000x | same | 0.979x | -3, 0.904x | +2, 1.203x | -2, 1.175x | not kept: fewer routed on StickHub, interf_u, video; more expansions on coldfire, video; pic not halved |
| `two-phase` | 0.991x | -1, 0.986x | 1.023x | same | same | -6, 0.995x | +8, 1.107x | +2, 0.976x | not kept: fewer routed on StickHub, interf_u; more expansions on coldfire; pic not halved |
| `handoff=2` | 0.815x | 1.004x | 1.016x | same | same | same | same | same | not kept: pic not halved |
| `handoff=4` | 0.723x | 0.948x | 0.967x | same | 0.986x | same | same | same | not kept: pic not halved |
| `handoff=8` | 0.569x | -12, 0.869x | 0.670x | 0.726x | 0.970x | same | same | same | not kept: fewer routed on StickHub; pic not halved |
| `tail-partial=4` | 0.747x | 0.904x | same routes, 1.050x | same | 0.963x | same | same | same | not kept: pic not halved |
| `tail-partial=8` | 0.611x | 1.144x | 0.947x | 1.012x | 0.949x | same | same | same | not kept: pic not halved |
| `big-partial=8` | 0.507x | -9, 2.205x | 0.864x | same | 0.946x | -4, 0.922x | +5, 1.337x | +8, 1.318x | not kept: fewer routed on StickHub, interf_u; more expansions on coldfire, video |
| `big-partial=16` | 0.573x | -10, 1.165x | 0.864x | same | 0.903x | -4, 0.922x | +5, 1.337x | +16, 1.580x | not kept: fewer routed on StickHub, interf_u; more expansions on coldfire, video; pic not halved |
| `spread` | 0.875x | -1, 1.147x | 0.980x | same | same | -4, 0.939x | +2, 0.943x | +3, 1.008x | not kept: fewer routed on StickHub, interf_u; more expansions on video; pic not halved |
| `decay` | 0.849x | -8, 1.200x | 1.040x | same routes, 0.998x | 0.829x | -2, 0.827x | +6, 1.066x | -12, 1.218x | not kept: fewer routed on StickHub, interf_u, video; more expansions on coldfire, video; pic not halved |
| `soft-margin` | 0.719x | -3, 0.763x | 0.783x | same routes, 0.993x | 0.754x | -2, 0.790x | +11, 0.859x | +34, 1.326x | not kept: fewer routed on StickHub, interf_u; more expansions on video; pic not halved |
| `handoff=4,tail-partial=4` | 0.723x | 0.948x | 0.967x | same | 0.986x | same | same | same | not kept: pic not halved |
| `handoff=4,tail-partial=8` | 0.613x | -1, 0.868x | 0.793x | 1.012x | 0.972x | same | same | same | not kept: fewer routed on StickHub; pic not halved |
| `handoff=6` | 0.618x | -1, 0.928x | 0.670x | 0.726x | 0.970x | same | same | same | not kept: fewer routed on StickHub; pic not halved |
| `soft-margin,tail-partial=4` | 0.609x | -3, 0.763x | 0.743x | same routes, 0.993x | 0.753x | -2, 0.790x | +11, 0.859x | +34, 1.326x | not kept: fewer routed on StickHub, interf_u; more expansions on video; pic not halved |
| `handoff=4,soft-margin` | 0.609x | -3, 0.763x | 0.674x | same routes, 0.993x | 0.743x | -2, 0.790x | +11, 0.859x | +34, 1.326x | not kept: fewer routed on StickHub, interf_u; more expansions on video; pic not halved |
| `tail-partial=4,big-partial=32` | 0.548x | -2, 1.210x | same routes, 1.050x | same | 0.963x | -3, 1.209x | +5, 1.337x | -2, 1.359x | not kept: fewer routed on StickHub, interf_u, video; more expansions on coldfire, video |
| `tail-partial=12` | 0.518x | -7, 1.136x | 0.947x | 1.012x | 0.949x | same | same | same | not kept: fewer routed on StickHub |
| `tail-partial=16` | 0.486x | -4, 0.713x | 0.947x | 1.012x | 0.910x | same | same | same | not kept: fewer routed on StickHub |
| `handoff=5` | 0.723x | -1, 0.928x | 0.758x | same | 0.970x | same | same | same | not kept: fewer routed on StickHub; pic not halved |
| `handoff=2,tail-partial=8` | 0.611x | 1.144x | 0.919x | 1.012x | 0.972x | same | same | same | not kept: pic not halved |
| `handoff=3,tail-partial=8` | 0.613x | -1, 0.866x | 0.890x | 1.012x | 0.972x | same | same | same | not kept: fewer routed on StickHub; pic not halved |
| `handoff=2,tail-partial=12` | 0.518x | -7, 1.136x | 0.919x | 1.012x | 0.935x | same | same | same | not kept: fewer routed on StickHub |

**No candidate is kept.** Every one that halves pic_programmer (`tail-partial=12`,
`tail-partial=16`, `big-partial=8`, `tail-partial=4,big-partial=32`, `handoff=2,tail-partial=12`)
loses 2 to 9 of StickHub's connections, and the `big-partial` ones also lose interf_u's and
raise coldfire's and video's expansions by a third or more. Every one that loses nothing on any
board (`handoff=2`, `handoff=4`, `tail-partial=4`, `tail-partial=8` and their pairs
`handoff=4,tail-partial=4` and `handoff=2,tail-partial=8`) stops short of the halving: the best,
`tail-partial=8`, takes pic_programmer to 3,247,528 (0.611x), leaves interf_u, coldfire and
video byte-identical, and costs StickHub 14% more expansions. Since nothing is kept, no DRC was
run and no time was taken.

**A lead for the completeness items, not for this one.** `soft-margin` routes 11 more of
coldfire's connections (537/543, with 14% fewer expansions) and 34 more of video's (1394/1471,
with 33% more), but 3 fewer of StickHub's and 2 fewer of interf_u's. Its routes were not checked
by KiCad's DRC. It is recorded here for item 39 or 14 to read, as a hypothesis.

**How far from fastroute.** Nothing is kept, so pic_programmer is where it was. fastroute's
0.54 s was timed on a cloud machine (record 0013, where we took 4.4 s) and is not compared with
the PC's 0.77 s (`../2026-11-23_item28-default-path/`). The best candidate that loses nothing,
`tail-partial=8`, cuts 39% of the expansions; its time was not measured.
