# Plan item 12: the snapshot-batch experiment (2026-11-22)

Item 12 opens with an experiment and a stop rule: route the nets of a negotiation pass several
at a time whatever their windows, against the maps as they stood, and stop with a recorded no-go
if no schedule ends within 10% of today's expansions with no fewer connections routed.

This is that experiment, on pull request #63, with `--snapshot-batch N`,
`--snapshot-halve-every P` and `--snapshot-apart M` (all off by default), on a cloud machine.
Everything is in A* expansions and the router's own routed counts, which are the same on every
machine and for any thread count. **No run here was imported into KiCad or checked by its
DRC**: the routed counts are the router's.

## Result

**A no-go against the item's bar. No schedule is inside the stop rule on all three boards the
item names, and no schedule that keeps the routing could give more than about 1.4x on
negotiation, where the bar is 5x.**

Three kinds of schedule were run and a fourth estimated:

1. **A fixed group size** (the next N nets as they come). Large groups lose connections or cost
   far more: groups of 8 lose 21 connections on video and 11 on coldfire; groups of 32 lose 11
   on interf_u and take 1.8x to 4.4x the expansions on the small boards. Nets routed without
   sight of each other settle on the same cells pass after pass, and the count of nets left in
   conflict stops falling.
2. **A group size that halves as the passes go on.** Groups of 8 halved every 2 passes keep the
   routing on video (2 more routed, 1.07x the expansions) and interf_u (the same, 1.02x) and
   lose 4 connections on coldfire. But such a schedule is sequential after a few passes, and a
   board's work is spread evenly over its 15 to 25 passes.
3. **Contending nets kept apart** (`--snapshot-apart`): two nets share a group only if the
   boxes of the routes they hold do not overlap, whatever their windows. This is the schedule
   that converges like today's: interf_u the same 194 routed for 0.55x to 0.86x the expansions,
   coldfire 525 to 528 (today 525) for 0.80x to 0.86x. video: 8 fewer routed with margin 0, and
   8 more for 1.15x the expansions with margin 4. StickHub loses 2 to 7.
4. **The exact schedule** (route a net ahead of its turn and keep the result only if nothing it
   read has changed) was not built. Its best case was replayed from sequential runs
   (`tools/ready_set.py`, rule "exact", from each net's read region and its route's box before
   and after): 1.23x on interf_u's negotiation, 1.08x on coldfire's, 1.03x on pic_programmer's,
   with workers to spare. The cells a net's searches read are most of its window, and other
   nets' routes move inside them all the time.

**What each schedule could give**, replayed net by net from `--profile-nets` reports of the runs
themselves (speed-up of negotiation over one worker with workers to spare; the whole run in
brackets):

| board | schedule | nets a group | negotiation (whole run) |
|---|---|---:|---|
| `interf_u` | today's batches | 1.24 | 1.03x (1.01x) |
| `interf_u` | groups of 8, halved every 2 passes | | 1.25x (1.05x) |
| `interf_u` | groups of 32, contending nets apart (margin 0) | 2.56 | 1.36x (1.11x) |
| `interf_u` | groups of 32, contending nets apart (margin 4) | 2.56 | 1.38x (1.20x) |
| `coldfire` | today's batches | 1.26 | 1.02x (1.01x) |
| `coldfire` | groups of 32, halved every 2 passes | | 1.43x (1.24x) |
| `coldfire` | groups of 32, contending nets apart (margin 0) | 1.76 | 1.16x (1.09x) |
| `coldfire` | groups of 32, contending nets apart (margin 4) | 1.70 | 1.15x (1.09x) |

So the schedules split two ways. Those that route nets side by side in number lose the routing;
those that keep the routing route few nets side by side. On these boards the nets of a pass do
contend: that is what the pass is for.

## Three things found on the way

- **Today's batching is not free on coldfire.** One net at a time (`--batch-size 1`) routes
  coldfire with 0.66x the expansions for one connection fewer (524), where the batches buy at
  most 1.02x from the cores. It is not a rule: on video one net at a time loses 16 connections
  for 1.07x, and on interf_u it costs 1.12x. The routing of these boards is sensitive to the
  order nets see each other in, by more than any of these schedules gains from threads.
- **Keeping contending nets apart changes the routing for the better on two boards**, with no
  thread involved: coldfire 3 more connections for 0.80x the expansions, interf_u the same
  connections for 0.55x to 0.86x. It is worse on StickHub and mixed on video, so it is not a
  default as it stands. Every figure is the router's own count: none has been through KiCad.
- **The first pass is free.** Every schedule leaves the same number of nets in conflict after
  pass 1 as the default does (video 344, coldfire 174, interf_u 94): in the first pass the cost
  of sharing is zero, so a net's route should not depend on the others'. If that holds route
  for route (only the counts were compared), that pass could be routed all at once with the
  same result. It is 4% of video's negotiation work.

## What this settles and what it leaves

- By the item's rule the experiment ends in a no-go: the item's "Done when" (5x on video's
  negotiation at 8 threads, expansions within 10%, routed counts not lower) is out of reach of
  every schedule here, by a factor of more than three.
- Not run: the bus-like synthetic board the item also names; "small nets kept out of the first
  pass"; KiCad's DRC on any of it.
- The item's status is left "in progress" for Lee to close or redirect: the keep-apart schedule
  is a candidate for a different aim (fewer expansions on the large boards), which is not this
  item's.

## Every run

| board | schedule | routed | change | expansions | against default | negotiation's | passes | nets in conflict after the last pass | inside the stop rule |
|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| `pic_programmer` | default (batches of disjoint windows) | 125/125 |  | 5,975,912 | 1.00x | 1.00x | 17 | 2 |  |
| `pic_programmer` | one net at a time (`--batch-size 1`) | 125/125 | +0 | 5,975,912 | 1.00x | 1.00x | 17 | 2 | yes |
| `pic_programmer` | groups of 1 | 125/125 | +0 | 5,975,912 | 1.00x | 1.00x | 17 | 2 | yes |
| `pic_programmer` | groups of 2 | 125/125 | +0 | 10,114,425 | 1.69x | 1.69x | 23 | 5 | no |
| `pic_programmer` | groups of 4 | 125/125 | +0 | 6,003,116 | 1.00x | 0.95x | 12 | 8 | yes |
| `pic_programmer` | groups of 8 | 125/125 | +0 | 5,333,219 | 0.89x | 0.81x | 9 | 12 | yes |
| `pic_programmer` | groups of 32 | 125/125 | +0 | 10,794,245 | 1.81x | 1.79x | 19 | 10 | no |
| `pic_programmer` | groups of 32, halved every 2 passes | 125/125 | +0 | 7,794,383 | 1.30x | 1.31x | 17 | 3 | no |
| `pic_programmer` | groups of 32, halved every 4 passes | 125/125 | +0 | 10,560,913 | 1.77x | 1.81x | 23 | 4 | no |
| `pic_programmer` | groups of 8, contending nets apart (margin 4) | 125/125 | +0 | 6,439,167 | 1.08x | 1.08x | 17 | 2 | yes |
| `pic_programmer` | groups of 32, contending nets apart (margin 0) | 125/125 | +0 | 5,899,459 | 0.99x | 0.98x | 15 | 2 | yes |
| `pic_programmer` | groups of 32, contending nets apart (margin 4) | 125/125 | +0 | 6,439,167 | 1.08x | 1.08x | 17 | 2 | yes |
| `pic_programmer` | groups of 32, contending nets apart (margin 12) | 125/125 | +0 | 6,422,332 | 1.07x | 1.07x | 17 | 2 | yes |
| `complex_hierarchy` | default (batches of disjoint windows) | 112/112 |  | 1,234,017 | 1.00x | 1.00x | 9 | 0 |  |
| `complex_hierarchy` | one net at a time (`--batch-size 1`) | 112/112 | +0 | 1,263,648 | 1.02x | 1.03x | 9 | 0 | yes |
| `complex_hierarchy` | groups of 1 | 112/112 | +0 | 1,263,648 | 1.02x | 1.03x | 9 | 0 | yes |
| `complex_hierarchy` | groups of 2 | 112/112 | +0 | 1,714,275 | 1.39x | 1.49x | 12 | 2 | no |
| `complex_hierarchy` | groups of 4 | 112/112 | +0 | 2,349,429 | 1.90x | 1.87x | 11 | 6 | no |
| `complex_hierarchy` | groups of 8 | 112/112 | +0 | 2,490,590 | 2.02x | 2.06x | 13 | 5 | no |
| `complex_hierarchy` | groups of 32 | 112/112 | +0 | 3,416,870 | 2.77x | 2.74x | 15 | 13 | no |
| `complex_hierarchy` | groups of 32, halved every 2 passes | 112/112 | +0 | 1,907,816 | 1.55x | 1.59x | 11 | 0 | no |
| `complex_hierarchy` | groups of 32, halved every 4 passes | 112/112 | +0 | 2,885,640 | 2.34x | 2.46x | 21 | 0 | no |
| `complex_hierarchy` | groups of 8, contending nets apart (margin 4) | 112/112 | +0 | 1,254,944 | 1.02x | 1.02x | 9 | 0 | yes |
| `complex_hierarchy` | groups of 32, contending nets apart (margin 0) | 112/112 | +0 | 1,254,944 | 1.02x | 1.02x | 9 | 0 | yes |
| `complex_hierarchy` | groups of 32, contending nets apart (margin 4) | 112/112 | +0 | 1,254,804 | 1.02x | 1.02x | 9 | 0 | yes |
| `complex_hierarchy` | groups of 32, contending nets apart (margin 12) | 112/112 | +0 | 1,264,086 | 1.02x | 1.03x | 9 | 0 | yes |
| `multichannel` | default (batches of disjoint windows) | 160/200 |  | 5,776,850 | 1.00x | 1.00x | 11 | 0 |  |
| `multichannel` | one net at a time (`--batch-size 1`) | 160/200 | +0 | 5,776,850 | 1.00x | 1.00x | 11 | 0 | yes |
| `multichannel` | groups of 1 | 160/200 | +0 | 5,776,850 | 1.00x | 1.00x | 11 | 0 | yes |
| `multichannel` | groups of 2 | 160/200 | +0 | 6,518,914 | 1.13x | 1.08x | 12 | 11 | no |
| `multichannel` | groups of 4 | 160/200 | +0 | 10,360,006 | 1.79x | 1.91x | 24 | 7 | no |
| `multichannel` | groups of 8 | 160/200 | +0 | 14,116,330 | 2.44x | 2.60x | 24 | 6 | no |
| `multichannel` | groups of 32 | 160/200 | +0 | 25,119,216 | 4.35x | 5.38x | 40 | 9 | no |
| `multichannel` | groups of 32, halved every 2 passes | 160/200 | +0 | 7,286,086 | 1.26x | 1.34x | 14 | 0 | no |
| `multichannel` | groups of 32, halved every 4 passes | 160/200 | +0 | 10,456,997 | 1.81x | 2.03x | 24 | 0 | no |
| `multichannel` | groups of 8, contending nets apart (margin 4) | 160/200 | +0 | 5,776,850 | 1.00x | 1.00x | 11 | 0 | yes |
| `multichannel` | groups of 32, contending nets apart (margin 0) | 160/200 | +0 | 5,776,850 | 1.00x | 1.00x | 11 | 0 | yes |
| `multichannel` | groups of 32, contending nets apart (margin 4) | 160/200 | +0 | 5,776,850 | 1.00x | 1.00x | 11 | 0 | yes |
| `multichannel` | groups of 32, contending nets apart (margin 12) | 160/200 | +0 | 5,776,850 | 1.00x | 1.00x | 11 | 0 | yes |
| `StickHub` | default (batches of disjoint windows) | 231/233 |  | 6,672,479 | 1.00x | 1.00x | 40 | 2 |  |
| `StickHub` | one net at a time (`--batch-size 1`) | 229/233 | -2 | 7,444,307 | 1.12x | 0.84x | 25 | 11 | no |
| `StickHub` | groups of 1 | 229/233 | -2 | 7,444,307 | 1.12x | 0.84x | 25 | 11 | no |
| `StickHub` | groups of 2 | 226/233 | -5 | 46,465,911 | 6.96x | 0.70x | 16 | 22 | no |
| `StickHub` | groups of 4 | 217/233 | -14 | 14,861,799 | 2.23x | 0.88x | 21 | 21 | no |
| `StickHub` | groups of 8 | 226/233 | -5 | 16,274,684 | 2.44x | 0.46x | 10 | 26 | no |
| `StickHub` | groups of 32 | 224/233 | -7 | 20,349,725 | 3.05x | 0.60x | 11 | 29 | no |
| `StickHub` | groups of 32, halved every 2 passes | 229/233 | -2 | 10,637,218 | 1.59x | 1.07x | 25 | 10 | no |
| `StickHub` | groups of 32, halved every 4 passes | 225/233 | -6 | 22,141,754 | 3.32x | 1.46x | 29 | 21 | no |
| `StickHub` | groups of 8, contending nets apart (margin 4) | 224/233 | -7 | 19,949,021 | 2.99x | 0.58x | 14 | 13 | no |
| `StickHub` | groups of 32, contending nets apart (margin 0) | 229/233 | -2 | 11,588,988 | 1.74x | 0.80x | 24 | 10 | no |
| `StickHub` | groups of 32, contending nets apart (margin 4) | 224/233 | -7 | 19,949,021 | 2.99x | 0.58x | 14 | 13 | no |
| `StickHub` | groups of 32, contending nets apart (margin 12) | 228/233 | -3 | 8,724,754 | 1.31x | 0.59x | 16 | 16 | no |
| `interf_u` | default (batches of disjoint windows) | 194/200 |  | 64,308,313 | 1.00x | 1.00x | 17 | 44 |  |
| `interf_u` | one net at a time (`--batch-size 1`) | 194/200 | +0 | 72,254,583 | 1.12x | 1.02x | 17 | 45 | no |
| `interf_u` | groups of 4, halved every pass | 193/200 | -1 | 55,083,106 | 0.86x | 1.32x | 22 | 40 | no |
| `interf_u` | groups of 8 | 194/200 | +0 | 78,082,259 | 1.21x | 1.06x | 17 | 56 | no |
| `interf_u` | groups of 8, halved every 2 passes | 194/200 | +0 | 65,742,941 | 1.02x | 0.88x | 15 | 38 | yes |
| `interf_u` | groups of 32 | 183/200 | -11 | 71,284,978 | 1.11x | 0.85x | 17 | 55 | no |
| `interf_u` | groups of 32, halved every 2 passes | 195/200 | +1 | 48,348,720 | 0.75x | 1.64x | 26 | 40 | yes |
| `interf_u` | groups of 8, contending nets apart (margin 4) | 190/200 | -4 | 75,367,565 | 1.17x | 1.37x | 21 | 43 | no |
| `interf_u` | groups of 32, contending nets apart (margin 0) | 194/200 | +0 | 55,260,475 | 0.86x | 1.11x | 19 | 41 | yes |
| `interf_u` | groups of 32, contending nets apart (margin 4) | 194/200 | +0 | 35,328,960 | 0.55x | 1.12x | 20 | 36 | yes |
| `interf_u` | groups of 32, contending nets apart (margin 12) | 191/200 | -3 | 64,198,292 | 1.00x | 0.86x | 14 | 49 | no |
| `coldfire` | default (batches of disjoint windows) | 525/542 |  | 293,620,764 | 1.00x | 1.00x | 20 | 66 |  |
| `coldfire` | one net at a time (`--batch-size 1`) | 524/542 | -1 | 194,105,170 | 0.66x | 0.76x | 14 | 71 | no |
| `coldfire` | groups of 4, halved every pass | 522/542 | -3 | 349,786,742 | 1.19x | 1.44x | 29 | 69 | no |
| `coldfire` | groups of 8 | 514/542 | -11 | 238,840,593 | 0.81x | 0.97x | 16 | 79 | no |
| `coldfire` | groups of 8, halved every 2 passes | 521/542 | -4 | 273,214,711 | 0.93x | 0.99x | 18 | 71 | no |
| `coldfire` | groups of 32 | 514/542 | -11 | 353,436,033 | 1.20x | 1.73x | 26 | 85 | no |
| `coldfire` | groups of 32, halved every 2 passes | 530/542 | +5 | 336,434,652 | 1.15x | 1.43x | 28 | 71 | no |
| `coldfire` | groups of 32, contending nets apart (margin 0) | 528/542 | +3 | 235,117,660 | 0.80x | 0.95x | 20 | 62 | yes |
| `coldfire` | groups of 32, contending nets apart (margin 4) | 525/542 | +0 | 254,022,551 | 0.86x | 1.06x | 21 | 71 | yes |
| `video` | default (batches of disjoint windows) | 1360/1471 |  | 1,121,643,719 | 1.00x | 1.00x | 18 | 212 |  |
| `video` | one net at a time (`--batch-size 1`) | 1344/1471 | -16 | 1,199,661,845 | 1.07x | 1.02x | 18 | 210 | no |
| `video` | groups of 8 | 1339/1471 | -21 | 1,043,188,547 | 0.93x | 0.88x | 17 | 238 | no |
| `video` | groups of 8, halved every 2 passes | 1362/1471 | +2 | 1,198,331,410 | 1.07x | 1.05x | 18 | 208 | yes |
| `video` | groups of 32, halved every 2 passes | 1360/1471 | +0 | 1,465,554,321 | 1.31x | 1.51x | 25 | 217 | no |
| `video` | groups of 32, contending nets apart (margin 0) | 1352/1471 | -8 | 1,418,994,508 | 1.26x | 1.41x | 24 | 229 | no |
| `video` | groups of 32, contending nets apart (margin 4) | 1368/1471 | +8 | 1,292,430,772 | 1.15x | 1.07x | 19 | 208 | no |

"Inside the stop rule" is: expansions at most 1.10x the default's and no fewer routed.
Groups of 1 are the sequential run, the same as `--batch-size 1`; they differ from the default
on some boards because the default's batches are not the sequential order.

## Files and how to repeat

- `results.json`: every row above with the nets left in conflict after each pass.
- A run: `hyperroute --input B.dsn --output B.ses --report B.json --snapshot-batch 32
  --snapshot-apart 4` with the board's rule options; `conflict_nets` in each `negotiate N` phase
  of the report is the count per pass.
- The replay: add `--profile-nets`, then `python3 tools/ready_set.py B.json`; the "batches" rule
  is the schedule as it ran. For the exact schedule's ceiling, replay a `--batch-size 1` run and
  read the "exact" rule.
