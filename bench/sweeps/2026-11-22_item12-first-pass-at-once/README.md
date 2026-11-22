# Plan item 12: the first negotiation pass at once (2026-11-22)

Item 12's experiment ended in a no-go against its bar of 5x
([2026-11-22_item12-snapshot-experiment](../2026-11-22_item12-snapshot-experiment/README.md)).
It also noted that the first pass looked free: every schedule left the same number of nets in
conflict after it. This folder is that note followed up, and one finding about the worker count.

Everything here is from a 2-core cloud machine: sessions, expansions and routed counts, which
are the same on every machine. **No time here is evidence of speed, no run was imported into
KiCad or checked by its DRC (the sessions are `main`'s byte for byte, so there is nothing new
for it to check), and nothing was measured on the PC.**

## What was built

`--first-pass-at-once` (off by default). In the first pass the cost of sharing is 0, so a search
reads nothing of another net's route; the history is written only between passes. The pass's
nets are therefore routed in one run of the worker pool, each exactly as its batch would have
routed it (clipped to its window if the batch holds several nets, unclipped if it is alone), and
then stamped batch by batch in the usual order. A net that left its window is routed again alone
on the routing thread, as before.

## Checked: the same routes and the same work

`main` is `a29d38c`. Boards and router arguments: `/tmp/cmp/dsn/*.dsn` with their `*.args.json`
(the KiCad demos' DSN exports, and two with synthetic class rules).

| board | routed | expansions | passes | runs of the branch compared with `main` at 1 thread | every session, expansion count and routed count the same |
|---|---:|---:|---:|---|---|
| `complex_hierarchy` | 112/112 | 1,020,459 | 9 | default, 2 threads, at once, 1 thread, at once, 2 threads, at once, 8 threads | yes |
| `pic_programmer` | 125/125 | 5,311,093 | 17 | default, 2 threads, at once, 1 thread, at once, 2 threads, at once, 8 threads | yes |
| `multichannel_mixer-unrouted` | 160/200 | 5,026,043 | 10 | default, 2 threads, at once, 1 thread, at once, 2 threads, at once, 8 threads | yes |
| `ecc83-pp` | 20/20 | 51,968 | 2 | default, 2 threads, at once, 1 thread, at once, 2 threads, at once, 8 threads | yes |
| `StickHub` | 231/233 | 6,632,984 | 40 | default, 2 threads, at once, 1 thread, at once, 2 threads, at once, 8 threads | yes |
| `StickHub-rules` | 204/233 | 10,401,143 | 17 | default, 2 threads, at once, 1 thread, at once, 2 threads | yes |
| `interf_u` | 198/200 | 57,178,706 | 19 | default, 2 threads, at once, 1 thread, at once, 2 threads, at once, 8 threads | yes |
| `interf_u-rules` | 177/200 | 50,548,611 | 14 | default, 2 threads, at once, 1 thread, at once, 2 threads, at once, 8 threads | yes |
| `kit-dev-coldfire-xilinx_5213` | 525/542 | 192,474,031 | 16 | default, 2 threads, at once, 1 thread, at once, 2 threads | yes |
| `video` | 1360/1471 | 715,031,871 | 15 | default, 2 threads, at once, 1 thread, at once, 2 threads | yes |

- The whole report was compared too, without the clock's fields: with the option on, every
  phase's expansions, searches, batches, batched nets, solo reroutes, parallel expansions,
  repeats and nets left in conflict are `main`'s on all ten boards.
- **(Changed by the review, below: this count is now the same.)** One count differed, on one
  board: `work.search_table_drops` on video is 4 with the option
  and 3 without (at 1 thread and at 2). The table's keys carry the change stamp of the maps,
  and with the option a first-pass search runs before the pass's earlier batches are stamped,
  so two keys collide that did not before. The table is plan item 23's count of repeated
  searches; no route reads it.
- **Counts of cache misses can differ by one or two at more than one thread** with the option
  (seen after merging `main` `9ecbdb9`: `work.edge_cache_misses` 102,103 against 102,101 on
  StickHub, 89,998 against 89,997 on StickHub-rules, `work.class_disk_misses` 135,855 against
  135,854 on complex_hierarchy; the other boards equal). Nets whose windows overlap now search
  at the same time, and two workers can both fill one slot of a lazily filled cache: the value
  is the same and both count a miss. Without the option, batches have disjoint windows and the
  counts do not move. No route and no expansion count depends on them.
- The 8-thread runs are on 2 cores: they exercise more workers, not more cores.
- After `main` `9ecbdb9` (plan item 11, opt-in) was merged into the branch, the eight smaller
  boards were run again with the merged build, with the option at 1 and 2 threads and without
  it at 2, and coldfire and video with the option at 2 threads: every session and expansion
  count is still that of `a29d38c`. `tools/determinism.py --threads 8 ... -- --first-pass-at-once`
  passes on the five smallest boards (two runs at 8 threads and one at 1). `9ecbdb9` itself was
  not built here as a baseline: that its default routing is `a29d38c`'s is pull request #70's
  statement, and these runs agree with it. With `--global-route` the option does nothing
  (the two were not checked together).

## After the review of `96f711b` (2026-11-22, commit `8fdec3e`)

Three points of the review of pull request #75, each confirmed against the code and fixed
(`review-8fdec3e.json`; the build is `8fdec3e`'s source, a comment apart):

- **Repeats and the search table.** A search's identity carries the change stamp of the maps
  in its window. In the ordinary pass a net of a later batch has the earlier batches' copper
  under its searches; at once nothing was stamped yet. A net of a later batch that was given up
  in its window and routed again alone then lost the repeats the ordinary pass counts
  (`deferred_board` in `tests/test_scheduler.cpp`: 1 found and 2 failed with batches, 0 and 1 at
  once, before the fix), and the table held other keys, which is the extra drop on video
  above. None of the ten boards has a solo reroute in its first pass (the table further down),
  which is why their repeats agreed. The identities are now finished by the routing thread,
  batch by batch, with the earlier batches stamped. Run again: on the eight smaller boards the
  whole report without the clock's fields is the same with the option (1 and 2 threads) as
  without it, bar `workers`; **on video too, at 2 threads, with `search_table_drops` 3 and 3**.
  coldfire was not run again.
- **A run stopped inside the pass** counted every net of the pass in `at_once_nets`, and
  counted, stamped and listed nets that were never started when their batch was partly
  routed. Only started nets now.
- **The batch size capped the workers** even with the option. It no longer does with it.
- **The default is untouched:** without the option, `8fdec3e` gives `96f711b`'s session and
  its whole report (clock apart) on the eight smaller boards at 2 threads; video's session and
  expansions are those recorded above for `main`.

## What it can give: little, and nothing like 5x

The first pass's share of the work (`share.py`, from `main`'s reports at 1 thread; the seconds
are this machine's and are shown only as a share):

| board | pass 1 exp | negotiation exp | all exp | pass 1 / negotiation | pass 1 / all | pass-1 batches | nets | solo reroutes | pass 1 s / negotiation s / all s (this machine) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `complex_hierarchy` | 222,856 | 911,873 | 1,020,459 | 24.4% | 21.8% | 20 | 50 | 0 | 0.11 / 0.44 / 0.62 |
| `pic_programmer` | 471,811 | 4,948,442 | 5,311,093 | 9.5% | 8.9% | 17 | 34 | 0 | 0.21 / 2.14 / 2.46 |
| `multichannel_mixer-unrouted` | 408,249 | 3,858,093 | 5,026,043 | 10.6% | 8.1% | 20 | 79 | 0 | 0.17 / 1.56 / 2.45 |
| `ecc83-pp` | 30,284 | 51,968 | 51,968 | 58.3% | 58.3% | 9 | 9 | 0 | 0.01 / 0.02 / 0.04 |
| `StickHub` | 284,358 | 5,964,413 | 6,632,984 | 4.8% | 4.3% | 34 | 45 | 0 | 0.15 / 2.38 / 2.77 |
| `StickHub-rules` | 288,580 | 4,473,068 | 10,401,143 | 6.5% | 2.8% | 34 | 45 | 0 | 0.30 / 3.57 / 9.76 |
| `interf_u` | 884,247 | 21,761,753 | 57,178,706 | 4.1% | 1.5% | 69 | 110 | 0 | 0.22 / 6.50 / 19.08 |
| `interf_u-rules` | 17,958,726 | 32,571,238 | 50,548,611 | 55.1% | 35.5% | 69 | 110 | 0 | 5.18 / 9.98 / 18.54 |
| `kit-dev-coldfire-xilinx_5213` | 5,718,082 | 106,809,538 | 192,474,031 | 5.4% | 3.0% | 80 | 208 | 0 | 2.91 / 59.05 / 136.52 |
| `video` | 20,046,706 | 510,705,762 | 715,031,871 | 3.9% | 2.8% | 194 | 371 | 0 | 10.67 / 330.59 / 543.72 |

What routing it at once allows, in expansions (`ceiling.py`, from `--profile-nets` runs with the
option): today the pass is a list of batches and each takes as long as its biggest net; at once
it is the pass's nets on W workers, the longest first onto the least loaded. "Negotiation at 8"
and "whole run at 8" are the ceilings with the rest of the run as it is. For coldfire and video
the profile is of a run stopped by `--time-limit-s` after the first pass, and the totals are
`main`'s.

| board | nets | pass 1 | biggest net | today's batches | 2 workers | 4 workers | 8 workers | 16 workers | 32 workers | negotiation at 8 | whole run at 8 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `complex_hierarchy` | 50 | 222,856 | 80,041 (36%) | 1.15x | 2.00x | 2.78x | 2.78x | 2.78x | 2.78x | 1.19x | 1.16x |
| `pic_programmer` | 34 | 471,811 | 93,400 (20%) | 1.06x | 2.00x | 4.00x | 5.05x | 5.05x | 5.05x | 1.08x | 1.08x |
| `multichannel_mixer-unrouted` | 79 | 408,249 | 138,273 (34%) | 1.07x | 2.00x | 2.95x | 2.95x | 2.95x | 2.95x | 1.08x | 1.06x |
| `ecc83-pp` | 9 | 30,284 | 17,751 (59%) | 1.00x | 1.71x | 1.71x | 1.71x | 1.71x | 1.71x | 1.32x | 1.32x |
| `StickHub` | 45 | 284,358 | 92,284 (32%) | 1.01x | 2.00x | 3.08x | 3.08x | 3.08x | 3.08x | 1.03x | 1.03x |
| `StickHub-rules` | 45 | 288,580 | 91,548 (32%) | 1.01x | 2.00x | 3.15x | 3.15x | 3.15x | 3.15x | 1.05x | 1.02x |
| `interf_u` | 110 | 884,247 | 69,636 (8%) | 1.04x | 2.00x | 4.00x | 8.00x | 12.70x | 12.70x | 1.04x | 1.01x |
| `interf_u-rules` | 110 | 17,958,726 | 8,924,865 (50%) | 1.00x | 2.00x | 2.01x | 2.01x | 2.01x | 2.01x | 1.38x | 1.22x |
| `kit-dev-coldfire-xilinx_5213` | 208 | 5,718,082 | 280,678 (5%) | 1.13x | 2.00x | 4.00x | 8.00x | 15.99x | 20.37x | 1.05x | 1.03x |
| `video` | 371 | 20,046,706 | 656,958 (3%) | 1.08x | 2.00x | 4.00x | 8.00x | 16.00x | 30.51x | 1.04x | 1.03x |

- **On video and coldfire the first pass is 4% and 5% of negotiation's expansions**, so at any
  worker count the pass at once allows at most 1.04x and 1.05x on negotiation (1.03x of the
  whole run). The bar of this item is 5x on video's negotiation.
- **It allows most where one pass does most of the work**: `interf_u-rules` (a synthetic board:
  a 1.5 mm clearance class and a wide class), where the first pass is 55% of negotiation, and
  the two smallest demos. On `interf_u-rules` one net is half the pass, so two workers get all
  there is (2.01x on the pass, 1.38x on negotiation, 1.22x on the run).
- These are ceilings in expansions. A time is something else: the first pass's searches are
  short and their set-up is not counted in expansions. **To be measured on the PC.**

## Found on the way: `--threads` does not set the worker count on a large board

Every worker keeps its own search state over the whole grid, and `RouterOptions::max_scratch_mb`
(2048, with no command-line option until now) caps the workers to what fits. Measured with
`--threads 32 --first-pass-at-once --time-limit-s 60`, counting the workers that routed in the
first pass:

| board | grid | workers at `--threads 32` |
|---|---|---:|
| `video` | 3445 x 1181, 4 layers | 4 |
| `kit-dev-coldfire-xilinx_5213` | 1865 x 1085 | 9 |
| `interf_u` | 733 x 687 | 32 |

So on today's `main` a run of video has 4 workers whatever count is asked for, and the earlier
thread sweeps cannot have had many more (what the cap was on their commits was not measured):
plan decision 19's "8 threads" on video has very likely never been 8 workers. This branch adds
`--max-scratch-mb N` and the report's `workers`. Video needs about 0.42 GiB a worker (so about
14 GiB for 32); the PC has 128 GB.

## To measure on the PC

See the pull request's description: the same binary with and without `--first-pass-at-once`,
with `--max-scratch-mb 16384`, on all 8 demos.

## Files

- `results.json`: every run's session hash, expansions, routed count and passes.
- `review-8fdec3e.json`: the runs after the review, with the search table's counts and the
  repeats.
- `run.py`, `cmp.py`, `share.py`, `ceiling.py`: the scripts as run (paths are this machine's).

## On Lee's PC: the scratch budget and the pass at once, in seconds (2026-11-22, 20:00 to 20:36 UTC)

Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, Windows 11 Pro), one build of this branch
at `96f711b` (before the review's fixes above) with Clang 23.1.6, `--threads 32 --large-pages`,
three interleaved rounds, `--require-identical`, the 8 demos (`run12.cmd`;
`pc-ab-scratch-and-at-once.json`, `.md`). Another session's router was running on the PC when
this started and none when it was read; what ran in between was not checked. Seconds are the
median and the range.

- **A**: the defaults. **B**: `--max-scratch-mb 16384`. **C**: B and `--first-pass-at-once`.

| board | A (s) | B (s) | A's time over B's | C (s) | A's time over C's |
|---|---|---|---|---|---|
| video | 165.68 [163.87..167.00] | 163.60 [156.45..172.94] | 1.01x (not resolved) | 160.59 [160.09..166.19] | 1.03x (not resolved) |
| kit-dev-coldfire-xilinx_5213 | 56.56 [56.41..59.22] | 54.86 [54.58..57.32] | 1.03x (not resolved) | 54.18 [53.59..61.81] | 1.04x (not resolved) |
| interf_u | 9.99 [9.97..10.76] | 10.57 [9.96..10.95] | 0.94x (not resolved) | 10.98 [10.43..12.14] | 0.91x (not resolved) |
| StickHub | 2.14 [2.10..2.23] | 2.11 [2.08..2.17] | 1.01x (not resolved) | 2.12 [2.07..2.31] | 1.01x (not resolved) |
| pic_programmer | 1.17 [1.15..1.18] | 1.23 [1.16..1.33] | 0.95x (not resolved) | 1.18 [1.15..1.31] | 0.99x (not resolved) |
| multichannel_mixer-unrouted | 1.06 [1.04..1.11] | 1.06 [1.06..1.16] | 1.00x (not resolved) | 1.04 [1.01..1.14] | 1.02x (not resolved) |
| complex_hierarchy | 0.32 [0.27..0.33] | 0.32 [0.31..0.33] | 0.98x (not resolved) | 0.31 [0.30..1.15] | 1.02x (not resolved) |
| ecc83-pp | 0.03 [0.03..0.05] | 0.03 [0.03..0.05] | 1.04x (not resolved) | 0.04 [0.03..0.05] | 0.88x (not resolved) |

- **Nothing is resolved on any board, for either option.** Sessions and expansions are the same
  in all three variants on all 8 boards, every round (the run exited 0).
- **The workers are what this page said:** the reports give video 4 workers in A and 32 in B and
  C, coldfire 9 and 32 and 32, interf_u 32 in all three; `at_once_nets` is 0 in A and B and 371
  on video in C. So going from 4 workers to 32 on video, and from 9 to 32 on coldfire, bought
  nothing that three rounds can show.
- **Why, as far as this run shows:** video's processor time is about its wall time (round 3:
  170.00 s of processor time for 163.87 s in A, 164.64 s for 156.45 s in B, 180.70 s for
  160.59 s in C). The run is close to one thread's work whatever the number of workers, so the
  worker count is not what limits it. Where the one thread's time goes is not measured here.
- C was measured before the review's fixes, which change the pass at once (the identities are
  finished by the routing thread afterwards; the batch size no longer caps its workers). A and
  B do not run that code. C was measured again after them, below.

## The same run after the review's fixes (2026-11-22, 22:02 to 22:36 UTC)

Lee asked for the measurement to be done again. Same PC, same three variants, same options and
boards, the branch at `93b0080` (the router is `8fdec3e`'s: the fixes are in), a new folder
(`pc-ab-after-review.json`, `.md`). No other router was running at the start or when it was
read; nothing was checked in between.

| board | A (s) | B (s) | A's time over B's | C (s) | A's time over C's |
|---|---|---|---|---|---|
| video | 148.17 [140.22..159.54] | 151.60 [150.66..155.19] | 0.98x (not resolved) | 154.32 [154.27..157.95] | 0.96x (not resolved) |
| kit-dev-coldfire-xilinx_5213 | 49.45 [48.27..53.95] | 47.86 [47.75..50.86] | 1.03x (not resolved) | 48.56 [47.99..52.60] | 1.02x (not resolved) |
| interf_u | 9.06 [8.72..9.07] | 9.01 [8.94..9.02] | 1.01x (not resolved) | 8.95 [8.83..9.19] | 1.01x (not resolved) |
| StickHub | 2.00 [1.87..2.06] | 1.97 [1.96..2.04] | 1.01x (not resolved) | 1.92 [1.86..2.02] | 1.04x (not resolved) |
| pic_programmer | 1.07 [1.00..1.33] | 1.20 [1.09..1.26] | 0.89x (not resolved) | 1.11 [0.99..1.25] | 0.96x (not resolved) |
| multichannel_mixer-unrouted | 0.98 [0.94..1.05] | 0.99 [0.91..1.01] | 0.99x (not resolved) | 0.91 [0.91..1.08] | 1.07x (not resolved) |
| complex_hierarchy | 0.27 [0.26..0.27] | 0.26 [0.26..0.27] | 1.01x (not resolved) | 0.28 [0.27..0.42] | 0.94x (slower) |
| ecc83-pp | 0.03 [0.03..0.03] | 0.03 [0.03..0.03] | 0.92x (not resolved) | 0.03 [0.03..0.03] | 0.94x (not resolved) |

- **The answer is the first run's: no gain from either option.** The one resolved ratio is
  complex_hierarchy with the pass at once, 0.28 s against 0.27 s, slower by a hundredth of a
  second. Sessions and expansions are the same in all three variants on all 8 boards.
- video again has 4 workers in A and 32 in B and C, and 371 nets routed at once in C. Its
  processor time against wall time in round 3: 151.70 s for 148.17 s in A, 159.31 s for
  151.60 s in B, 190.45 s for 154.27 s in C. The pass at once now uses more processor time
  (about 36 s beyond the wall time) and the run is no shorter: the first pass is a small part
  of the run, and the rest is one thread's work.
