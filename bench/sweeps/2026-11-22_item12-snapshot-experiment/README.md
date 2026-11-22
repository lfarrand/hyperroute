# Plan item 12: the snapshot-batch experiment, first schedules (2026-11-22)

Item 12 opens with an experiment and a stop rule: route the nets of a negotiation pass several
at a time whatever their windows, against the maps as they stood, and stop with a recorded no-go
if no schedule ends within 10% of today's expansions with no fewer connections routed.

This is that experiment for the first two kinds of schedule: a fixed group size, and a group
size that halves as the passes go on. Pull request #63, `--snapshot-batch N` and
`--snapshot-halve-every P` (off by default), on a cloud machine. Everything is in A* expansions
and the router's own routed counts, which are the same on every machine and for any thread
count. **No run here was imported into KiCad or checked by its DRC**: the routed counts are the
router's, and a schedule would need the full round trip before anything was built on it.

## Result

**No schedule tried is inside the stop rule on all three boards the item names, and the ones
that keep the routing give up the parallelism.**

- **Groups that stay large lose connections or cost far more.** Groups of 8 throughout: video
  loses 21 connections and coldfire 11. Groups of 32 throughout: interf_u loses 11, coldfire 11,
  and the small boards take 1.8x to 4.4x the expansions. Nets routed without sight of each other
  settle on the same cells, pass after pass: the count of nets left in conflict stops falling.
- **Halving the group as the passes go on keeps the routing.** Groups of 8 halved every 2
  passes: video 1362 routed (2 more than today) for 1.07x the expansions, interf_u the same 194
  for 1.02x, both inside the rule; coldfire 521, 4 fewer, for 0.93x, outside it. Groups of 32
  halved every 2 passes: coldfire 530 (5 more) for 1.15x, interf_u 195 (1 more) for 0.75x, video
  the same 1360 for 1.31x.
- **But a halving schedule is sequential after a few passes**, and a board's work is spread
  evenly over its 15 to 25 passes. Replayed net by net (`tools/ready_set.py` on `--profile-nets`
  reports of these runs), the speed-up such a schedule could give on negotiation, with workers
  to spare, is:

  | board | schedule | negotiation, 8 workers | negotiation, any number | whole run, any number |
  |---|---|---:|---:|---:|
  | `interf_u` | groups of 8, halved every 2 passes | 1.25x | 1.25x | 1.05x |
  | `interf_u` | groups of 32, halved every 2 passes | 1.24x | 1.25x | 1.15x |
  | `coldfire` | groups of 8, halved every 2 passes | 1.31x | 1.31x | 1.15x |
  | `coldfire` | groups of 32, halved every 2 passes | 1.41x | 1.43x | 1.24x |

  Item 12's bar is 5x on video's negotiation at 8 threads. These schedules cannot come near it.
- **The first pass is free.** Every schedule leaves the same number of nets in conflict after
  pass 1 as the default does (video 344, coldfire 174, interf_u 94): in the first pass the cost
  of sharing is zero, so a net's route should not depend on the others'. If that holds route for
  route (only the counts were compared here), that pass could be routed all at once with the
  same result. It is 4% of video's negotiation work.

## What this does and does not settle

It does not close item 12. Two schedules the item lists are not tried yet, and both attack the
cause seen here (nets of one group choosing the same cells):

1. **Nets that share a congested region put in different groups.** Only nets likely to contend
   are kept apart; the rest share a group whatever their windows.
2. **Route ahead and keep the result only if nothing it read has changed** (the item's exact
   schedule, on the change stamp of item 23). The result is the sequential run's, so the stop
   rule is met by construction and the question becomes how often a result is thrown away.

It does say that a fixed or shrinking group size alone is a no-go.

## Every run

| board | schedule | routed | change | expansions | against default | negotiation's | passes | nets in conflict after the last pass | inside the stop rule |
|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| `pic_programmer` | default (batches of disjoint windows) | 125/125 |  | 5,975,912 | 1.00x | 1.00x | 17 | 2 |  |
| `pic_programmer` | groups of 1 | 125/125 | +0 | 5,975,912 | 1.00x | 1.00x | 17 | 2 | yes |
| `pic_programmer` | groups of 2 | 125/125 | +0 | 10,114,425 | 1.69x | 1.69x | 23 | 5 | no |
| `pic_programmer` | groups of 4 | 125/125 | +0 | 6,003,116 | 1.00x | 0.95x | 12 | 8 | yes |
| `pic_programmer` | groups of 8 | 125/125 | +0 | 5,333,219 | 0.89x | 0.81x | 9 | 12 | yes |
| `pic_programmer` | groups of 32 | 125/125 | +0 | 10,794,245 | 1.81x | 1.79x | 19 | 10 | no |
| `pic_programmer` | groups of 32, halved every 2 passes | 125/125 | +0 | 7,794,383 | 1.30x | 1.31x | 17 | 3 | no |
| `pic_programmer` | groups of 32, halved every 4 passes | 125/125 | +0 | 10,560,913 | 1.77x | 1.81x | 23 | 4 | no |
| `complex_hierarchy` | default (batches of disjoint windows) | 112/112 |  | 1,234,017 | 1.00x | 1.00x | 9 | 0 |  |
| `complex_hierarchy` | groups of 1 | 112/112 | +0 | 1,263,648 | 1.02x | 1.03x | 9 | 0 | yes |
| `complex_hierarchy` | groups of 2 | 112/112 | +0 | 1,714,275 | 1.39x | 1.49x | 12 | 2 | no |
| `complex_hierarchy` | groups of 4 | 112/112 | +0 | 2,349,429 | 1.90x | 1.87x | 11 | 6 | no |
| `complex_hierarchy` | groups of 8 | 112/112 | +0 | 2,490,590 | 2.02x | 2.06x | 13 | 5 | no |
| `complex_hierarchy` | groups of 32 | 112/112 | +0 | 3,416,870 | 2.77x | 2.74x | 15 | 13 | no |
| `complex_hierarchy` | groups of 32, halved every 2 passes | 112/112 | +0 | 1,907,816 | 1.55x | 1.59x | 11 | 0 | no |
| `complex_hierarchy` | groups of 32, halved every 4 passes | 112/112 | +0 | 2,885,640 | 2.34x | 2.46x | 21 | 0 | no |
| `multichannel` | default (batches of disjoint windows) | 160/200 |  | 5,776,850 | 1.00x | 1.00x | 11 | 0 |  |
| `multichannel` | groups of 1 | 160/200 | +0 | 5,776,850 | 1.00x | 1.00x | 11 | 0 | yes |
| `multichannel` | groups of 2 | 160/200 | +0 | 6,518,914 | 1.13x | 1.08x | 12 | 11 | no |
| `multichannel` | groups of 4 | 160/200 | +0 | 10,360,006 | 1.79x | 1.91x | 24 | 7 | no |
| `multichannel` | groups of 8 | 160/200 | +0 | 14,116,330 | 2.44x | 2.60x | 24 | 6 | no |
| `multichannel` | groups of 32 | 160/200 | +0 | 25,119,216 | 4.35x | 5.38x | 40 | 9 | no |
| `multichannel` | groups of 32, halved every 2 passes | 160/200 | +0 | 7,286,086 | 1.26x | 1.34x | 14 | 0 | no |
| `multichannel` | groups of 32, halved every 4 passes | 160/200 | +0 | 10,456,997 | 1.81x | 2.03x | 24 | 0 | no |
| `StickHub` | default (batches of disjoint windows) | 231/233 |  | 6,672,479 | 1.00x | 1.00x | 40 | 2 |  |
| `StickHub` | groups of 1 | 229/233 | -2 | 7,444,307 | 1.12x | 0.84x | 25 | 11 | no |
| `StickHub` | groups of 2 | 226/233 | -5 | 46,465,911 | 6.96x | 0.70x | 16 | 22 | no |
| `StickHub` | groups of 4 | 217/233 | -14 | 14,861,799 | 2.23x | 0.88x | 21 | 21 | no |
| `StickHub` | groups of 8 | 226/233 | -5 | 16,274,684 | 2.44x | 0.46x | 10 | 26 | no |
| `StickHub` | groups of 32 | 224/233 | -7 | 20,349,725 | 3.05x | 0.60x | 11 | 29 | no |
| `StickHub` | groups of 32, halved every 2 passes | 229/233 | -2 | 10,637,218 | 1.59x | 1.07x | 25 | 10 | no |
| `StickHub` | groups of 32, halved every 4 passes | 225/233 | -6 | 22,141,754 | 3.32x | 1.46x | 29 | 21 | no |
| `interf_u` | default (batches of disjoint windows) | 194/200 |  | 64,308,313 | 1.00x | 1.00x | 17 | 44 |  |
| `interf_u` | groups of 4, halved every pass | 193/200 | -1 | 55,083,106 | 0.86x | 1.32x | 22 | 40 | no |
| `interf_u` | groups of 8 | 194/200 | +0 | 78,082,259 | 1.21x | 1.06x | 17 | 56 | no |
| `interf_u` | groups of 8, halved every 2 passes | 194/200 | +0 | 65,742,941 | 1.02x | 0.88x | 15 | 38 | yes |
| `interf_u` | groups of 32 | 183/200 | -11 | 71,284,978 | 1.11x | 0.85x | 17 | 55 | no |
| `interf_u` | groups of 32, halved every 2 passes | 195/200 | +1 | 48,348,720 | 0.75x | 1.64x | 26 | 40 | yes |
| `coldfire` | default (batches of disjoint windows) | 525/542 |  | 293,620,764 | 1.00x | 1.00x | 20 | 66 |  |
| `coldfire` | groups of 4, halved every pass | 522/542 | -3 | 349,786,742 | 1.19x | 1.44x | 29 | 69 | no |
| `coldfire` | groups of 8 | 514/542 | -11 | 238,840,593 | 0.81x | 0.97x | 16 | 79 | no |
| `coldfire` | groups of 8, halved every 2 passes | 521/542 | -4 | 273,214,711 | 0.93x | 0.99x | 18 | 71 | no |
| `coldfire` | groups of 32 | 514/542 | -11 | 353,436,033 | 1.20x | 1.73x | 26 | 85 | no |
| `coldfire` | groups of 32, halved every 2 passes | 530/542 | +5 | 336,434,652 | 1.15x | 1.43x | 28 | 71 | no |
| `video` | default (batches of disjoint windows) | 1360/1471 |  | 1,121,643,719 | 1.00x | 1.00x | 18 | 212 |  |
| `video` | groups of 8 | 1339/1471 | -21 | 1,043,188,547 | 0.93x | 0.88x | 17 | 238 | no |
| `video` | groups of 8, halved every 2 passes | 1362/1471 | +2 | 1,198,331,410 | 1.07x | 1.05x | 18 | 208 | yes |
| `video` | groups of 32, halved every 2 passes | 1360/1471 | +0 | 1,465,554,321 | 1.31x | 1.51x | 25 | 217 | no |

"Inside the stop rule" is: expansions at most 1.10x the default's and no fewer routed.
Groups of 1 are the sequential run, the same as `--batch-size 1`; they differ from the default
on complex_hierarchy and StickHub because the default's batches are not the sequential order.

## Files and how to repeat

- `results.json`: every row above with the nets left in conflict after each pass.
- A run: `hyperroute --input B.dsn --output B.ses --report B.json --snapshot-batch 8
  --snapshot-halve-every 2` with the board's rule options; `conflict_nets` in each
  `negotiate N` phase of the report is the count per pass.
- The replay: add `--profile-nets`, then `python3 tools/ready_set.py B.json`; the "batches" rule
  is the schedule as it ran.
