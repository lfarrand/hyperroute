# Where the time goes

The baseline profile of the router, measured for plan item 3 so that every speed item after it
has a number to move. Measured 2026-11-18 at commit `8770370` (routing identical to plan item 1:
every routed count, via and expansion count matches record 0008 and the CI gate), on the 2-core
x86-64 VM with KiCad 10.0.8, all threads, no time limit, pours stripped. The 8 demos are record
0009 in [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md); StickHub-rules and interf_u-rules come
from `tools/rule_corpus.py`. Both are synthetic: demo boards with rules added.

Since plan item 25 (2026-11-19) the generator places the high-voltage class elsewhere on
StickHub. The StickHub-rules of this page is the board now written by
`tools/rule_corpus.py --sealed` and called **StickHub-rules-sealed**: re-run for item 25 at
`f8c6c7b`, it took the same 16,362,627 expansions (248.4 s). interf_u-rules is unchanged
(72,284,936 expansions again). The new StickHub-rules is in the `rule-corpus` series of the
history page.

How to get these numbers for any board:

- `hyperroute ... -v` ends with the phase table; `--report FILE` has it as `phases`, with the
  work outside A* as `work` (see the README's `--report` row).
- `--profile-searches N` lists the N searches that expanded the most nodes (`top_searches`).
- `tools/bench.py` records each round-trip stage (`stages`) and prints a stage table;
  `--threads 1,2,4,8,16` sweeps one board over thread counts.
- `tools/bench_history.py record` keeps both in the history (schema 2).

Expansions are the measure the CI gate holds; seconds inform. The phases partition the run, so
their expansions add up to the report's total (tested), and every count here is the same for
any thread count (tested). Wall times are for 2 threads on this VM.

## The three questions

**Which phase dominates on coldfire and on video?** Negotiation, on both, but only about half:

| board | router (s) | negotiation | endgame | second chance | repair | clean-up |
|---|---|---|---|---|---|---|
| coldfire | 313 | 140 s, 52% of expansions | 13 s, 5% | 108 s, 28% | 12 s, 2% | 40 s, 13% |
| video | 916 | 444 s, 53% | 190 s, 21% | 208 s, 17% | 0 s, 0% | 73 s, 9% |

"Second chance" is both of its runs: after the endgame and after clean-up. Setup and static
build take under 2 s; export, smoothing and verify under 0.1 s. After negotiation, the work is
the endgame and second chance on coldfire, and those two on video, where repair finds its work
budget already spent. On video, 51% of the time is after negotiation, so speeding up negotiation
alone cannot take video below about half its time.

**What fraction of negotiation ran in parallel?** Little, because batches are small:

| board | passes | batches | mean nets per batch | expansions in batches of 2+ nets |
|---|---|---|---|---|
| video | 18 | 3,034 | 1.43 | 24% |
| coldfire | 20 | 1,336 | 1.26 | 5% |
| interf_u | 17 | 717 | 1.24 | 17% |
| StickHub | 40 | 393 | 1.10 | 4% |
| multichannel | 11 | 114 | 1.79 | 13% |
| complex_hierarchy | 9 | 70 | 1.80 | 12% |
| pic_programmer | 17 | 111 | 1.24 | 2% |

A batch takes up to 32 nets whose windows don't overlap, scanning at most 256 nets ahead, so on a
dense board nearly every batch holds one net. No net failed in its window and had to be rerouted
alone (0 on all 8). With unlimited threads, negotiation on video could be at most 1/(1 - 0.24) =
1.3x faster, and coldfire's 1.06x; the whole run less. The thread sweep agrees: interf_u at 1 and
2 threads took 34.7 s and 35.1 s (1.0x), with identical expansions. Item 12's 5x at 8 threads
needs batches of many nets, which needs a different grouping, not more threads.

**What share of an end-to-end run on a small board is KiCad?** On the small demos, most of it.
The end-to-end run is KiCad's DSN export, the router process, the session import and KiCad's DRC
of the routed board:

| board | export (s) | route (s) | import (s) | DRC (s) | KiCad's share |
|---|---|---|---|---|---|
| ecc83-pp | 0.24 | 0.06 | 0.01 | 0.67 | 94% |
| complex_hierarchy | 0.58 | 1.33 | 0.05 | 0.68 | 50% |
| multichannel | 0.33 | 3.31 | 0.09 | 0.74 | 26% |
| pic_programmer | 0.30 | 5.17 | 0.04 | 0.71 | 17% |
| StickHub | 0.39 | 8.69 | 0.07 | 0.72 | 12% |
| interf_u | 0.35 | 34.28 | 0.08 | 0.72 | 3% |
| coldfire | 0.74 | 313.06 | 0.17 | 1.01 | 1% |
| video | 2.09 | 915.96 | 0.39 | 1.23 | 0.4% |

KiCad's part is 0.9 to 1.3 s on the six smaller demos, 1.9 s on coldfire and 3.7 s on video,
and DRC is most of it. Below
about 5 s of routing, a faster router barely changes what the user waits for. The export here
is `kicad_roundtrip.py`'s, which also strips the board and saves a copy; the plugin's own export
(item 7) should be a little faster.

## Phase profile, all ten boards

Wall seconds, with the share of the run's A* expansions in brackets.

| board | router (s) | expansions | negotiation | endgame | second chance | repair | clean-up |
|---|---|---|---|---|---|---|---|
| ecc83-pp | 0.06 | 52,290 | 0.0 (100%) | 0.0 | 0.0 | 0.0 | 0.0 |
| complex_hierarchy | 1.3 | 1,234,017 | 1.1 (89%) | 0.0 | 0.0 | 0.0 | 0.2 (11%) |
| pic_programmer | 5.2 | 5,975,912 | 4.8 (92%) | 0.0 (1%) | 0.0 | 0.0 | 0.2 (7%) |
| multichannel | 3.3 | 5,776,850 | 2.2 (74%) | 0.0 | 0.5 (14%) | 0.0 | 0.4 (12%) |
| StickHub | 8.7 | 6,901,002 | 7.4 (87%) | 0.0 | 0.1 (0%) | 0.6 (6%) | 0.5 (6%) |
| interf_u | 34.3 | 64,367,582 | 10.9 (29%) | 2.2 (8%) | 9.9 (27%) | 9.2 (32%) | 2.0 (5%) |
| coldfire | 313.0 | 293,643,806 | 140.2 (52%) | 12.8 (5%) | 107.9 (28%) | 11.6 (2%) | 39.7 (13%) |
| video | 915.9 | 1,178,726,653 | 443.5 (53%) | 189.5 (21%) | 207.8 (17%) | 0.0 (0%) | 73.3 (9%) |
| StickHub-rules | 250.4 | 16,362,627 | 56.6 (27%) | 0.2 (0%) | 11.9 (8%) | 174.7 (63%) | 6.4 (3%) |
| interf_u-rules | 86.5 | 72,284,936 | 54.1 (57%) | 2.7 (5%) | 9.8 (17%) | 17.2 (18%) | 2.6 (4%) |

On interf_u, 71% of the expansions come after negotiation, 59% in second chance and repair. That is
where plan item 1's extra time went: it added penalised passes after clean-up and re-searches
after barring cells (record 0008: 14.6% more expansions there, 29% more time). This profile has
no before-item-1 counterpart, so the split of that increase is not measured.

## Work outside A*

| board | stamps | stamping (s) | conflict checks | conflict counting (s) | exact edge checks | cached edge lookups | via checks |
|---|---|---|---|---|---|---|---|
| interf_u | 2,419 | 1.2 | 12,469 | 0.1 | 7.8 M | 17.2 M | 38.4 M |
| coldfire | 3,891 | 5.4 | 21,287 | 1.2 | 51.5 M | 26.9 M | 105.9 M |
| video | 9,835 | 21.7 | 87,201 | 9.7 | 46.9 M | 203.9 M | 444.9 M |
| StickHub-rules | 2,689 | 1.8 | 19,892 | 0.1 | 62.4 M | 6.7 M | 13.3 M |
| interf_u-rules | 2,835 | 2.6 | 19,392 | 0.2 | 88.1 M | 12.4 M | 43.2 M |

Stamping and conflict counting are 2 to 4% of the run on interf_u, coldfire and video. The exact checks
(a spatial-index query each) run inside A* and are not timed apart, but the rules boards show
what they cost: StickHub-rules expands 2.4x the nodes StickHub does and takes 29x as long, about
15 µs per expansion against 1.3 µs, with 62 M exact edge checks against StickHub's 6.8 M. Wide
classes (the 0.8 mm POWER class) are checked exactly near every obstacle; repair is 70% of
StickHub-rules' time. Which nets repair spends it on is not yet measured. Faster exact checks (a cache by net class, as
`edge_blocker` already does for default-class nets) would serve every board with net classes.

## The most expensive searches

`--profile-searches 10` on the two big boards: 18 of the 20 are whole-board searches
(the full grid: 3,445 x 1,181 = 4,068,545 cells per layer on video, 1,865 x 1,085 = 2,023,525 on
coldfire; /RCON- and one /UCTS0 search had 81% and 71% of it), all after negotiation, none in a corridor.

| board | net | phase | expansions | path found |
|---|---|---|---|---|
| video | /PTNUM1 | second chance | 10,896,185 | yes, 349 cells |
| video | /graphic/CSIO- | second chance | 10,585,027 | yes |
| video | /PTBE-2 | second chance | 10,566,913 | yes |
| video | /ADR6 | second chance | 10,146,095 | yes |
| video | /PTBE-1 | second chance | 9,416,128 | yes |
| video | /CSYNC-OUT | endgame | 7,544,421 | no (twice, identical) |
| video | /X_PROG- | endgame | 7,441,243 to 7,458,141 | no (three times, two identical) |
| coldfire | /QSPI_CS1 | second chance | 7,141,849 | yes (twice) |
| coldfire | /UCTS0 | second chance | 7,037,876 | yes |
| coldfire | /QSPI_CS1 | endgame, second chance, clean-up | 6,195,016 to 6,268,091 | no (four times) |
| coldfire | /UCTS0 | second chance | 4,299,653 to 6,186,843 | no (twice) |
| coldfire | /RCON- | clean-up | 4,951,417 | no |

Of the ten costliest searches, five fail on video and seven on coldfire, and some fail identically more than once
(the same net, the same expansion count): the board did not change between them in any way that
mattered. A failed whole-board search costs as much as 7 M expansions, about 5 s on this VM.
Remembering a failure until the copper near the net changes, or bounding the whole-board
fallback, is a direct saving for item 13.

## After plan item 8 (2026-11-19)

The A* loop's own costs, single-threaded on video's first minute, after item 8 (perf sampling):
the open list about a quarter of the loop, `via_check` 13% (its occupancy max over the via disk),
the walk up the parent chain for nearby own vias 10%, and `track_ok` 7% (the first touch of
another layer's node record). Expansions per second rose 1.31x on interf_u and 1.25x on video
(1.36x in negotiation); details in [PLAN.md](PLAN.md), item 8.

## Thread sweep

| machine | board | threads | router (s) | speed-up | expansions |
|---|---|---|---|---|---|
| 2-core VM | interf_u | 1 | 34.70 | 1.00x | 64,367,582 |
| 2-core VM | interf_u | 2 | 35.13 | 0.99x | 64,367,582 |

On Lee's PC: **not yet run** (decision 2). This session had a link to the PC (Windows) but no
folder connected to it; one linked session with a folder can do this sweep together with item 7's
GUI check. Command, once hyperroute and KiCad are on that machine:

```bash
python3 tools/bench.py --router build/hyperroute --threads 1,2,4,8,16 --json sweep.json \
    "C:/Program Files/KiCad/10.0/share/kicad/demos/video/video.kicad_pcb"
```

Given the parallel shares above, expect video's negotiation to gain at most 1.3x at any thread
count until batching changes.
