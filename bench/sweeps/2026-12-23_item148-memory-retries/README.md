# Item 148. Phase memory and connection attempts on the new base

On 23 December 2026, the branch gave the same routes as `main` (`55e43188`) on all 29 benchmark boards.
The session bytes, counts, searches and the expansions of each phase are equal in 116 runs:
29 boards, two routers, 1 and 4 threads. The comparison ignores the first line of a session, because it holds the file name.
The routed counts, vias, tracks and expansion counts match `pc/0036` and `krt-boards/0029`.
KiCad 10.0.9 counted 2,805 of 2,835 connections on the demos and 3,940 of 4,688 on the KRT boards.
It found no new DRC violation on these boards.

The fields are now in four records:
[pc/0037](../../history/pc/0037_2026-12-23_pr-327-phase-memory-and-attempts-on-demos_92830d5.json),
[krt-boards/0030](../../history/krt-boards/0030_2026-12-23_pr-327-phase-memory-and-attempts-on-krt-boards_92830d5.json) and
`synthetic-tiled-video` for [4x](../../history/synthetic-tiled-video/0001_2026-12-23_pr-327-phase-memory-and-attempts-on-tiled-video-4x_92830d5.json)
and [16x](../../history/synthetic-tiled-video/0002_2026-12-23_pr-327-phase-memory-and-attempts-on-tiled-video-16x_92830d5.json).
[results.json](results.json) has the same counters without times.

**PC in use.** These measurements support no speed claim. Only the two overhead tests of 24 December 2026 ran on a free PC: the first failed, and the second passed.

This sweep replaces the [Windows sweep](../2026-12-21_item148-memory-retries/README.md) of 21 December.
That sweep used an older base. It was not repeated on Windows.

## Item 149

Item 149 asks how often the router tries a connection again although "nothing near it has changed since it last failed".
Two definitions of such a repeat are possible, and they give very different numbers.

| Definition | What it needs | Source |
|---|---|---|
| Exact repeat | A search with the same window, sources, targets, limits and mode as an earlier search of the phase. It also includes searches that found a path. | The `repeats` counters of the report |
| No change near it (item 149) | The last attempt of this connection failed, in any phase. After that, no cell that the failed attempt expanded changed its occupied copper. | A temporary change of the router, which is not in the branch |

**No change near it**, 29 boards, one thread. The denominator is all expansions of the phase.

| Phase | Attempts after a failure / attempts | No change near it | Share of the expansions | Also the same search mode |
|---|---:|---:|---:|---:|
| endgame | 0 / 1,394 | 0 | 0.00% | 0.00% |
| second chance | 1,414 / 4,415 | 788 | 46.87% | 2.53% |
| repair | 4,582 / 29,700 | 4,472 | 54.04% | 0.58% |
| cleanup second chance | 109 / 620 | 78 | 12.79% | 0.01% |
| post-via recovery | 376 / 376 | 250 | 25.95% | 25.95% |
| endgame and second chance together | 1,414 / 5,809 | 788 | 39.20% | 2.11% |

- In the endgame, no connection had a failure before. Its share is 0% with the two definitions.
- The second chance is above the 20% limit of item 149, but almost all of its repeats use a different search mode. For example, the
  first search did not let the path cross other nets, and the next search did. Only 1.27% of the expansions of the second chance were repeats
  with no change that failed again. A queue that skips all repeats with no change would lose connections.
- The numbers with a border of two cells around the expanded area are a little smaller: 44.57% for the second chance, 53.88% for repair
  and 37.28% for endgame and second chance together (0.20% with the same search mode).
- The first review measured nine boards with its own program: 0% for the endgame, 30.56% for the second chance, 38.63% for repair
  and 21.87% for endgame and second chance together.
- The changed router gave the same sessions, expansions, searches and attempt counts as the branch on all 29 boards.
- The tiled boards have no measurement with this definition.

**Item 149 is closed as not kept** (decision of the project owner, 24 December 2026). Its kill condition needs at least 20% of the endgame expansions, and the result is 0%.
In the second chance, the 1.27% of repeats that failed again are the upper limit of the gain, if no connection is lost. The review confirmed this number.

The attempt counts of the report start again in each phase. Thus they do not show that a connection failed in an earlier phase.

**Exact repeats.** The `endgame` phase tried no connection two times, and exact repeats used 0% of its expansions.

| Default runs | Phase | Repeat attempts / attempts | Exact repeat expansions / expansions | Share |
|---|---|---:|---:|---:|
| 29 boards | endgame | 0 / 1,394 | 0 / 99,856,611 | 0.0000% |
| 29 boards | second chance | 2,408 / 4,415 | 43,255 / 510,703,138 | 0.0085% |
| 29 boards | repair | 27,557 / 29,700 | 110,879,578 / 446,957,950 | 24.8076% |
| 29 boards | cleanup second chance | 15 / 620 | 0 / 21,979,143 | 0.0000% |
| 29 boards | post-via recovery | 0 / 376 | 0 / 7,956,551 | 0.0000% |
| 29 boards | all | 29,980 / 36,505 | 110,922,833 / 1,087,453,393 | 10.2002% |
| Synthetic 4x | endgame | 0 / 1,218 | 0 / 620,384,825 | 0.0000% |
| Synthetic 4x | second chance | 261 / 1,405 | 49,461 / 647,392,964 | 0.0076% |
| Synthetic 4x | repair | 0 / 0 | 0 / 0 | - |
| Synthetic 4x | cleanup second chance | 7 / 216 | 0 / 80,701,435 | 0.0000% |
| Synthetic 4x | post-via recovery | 0 / 0 | 0 / 0 | - |
| Synthetic 4x | all | 268 / 2,839 | 49,461 / 1,348,479,224 | 0.0037% |
| Synthetic 16x | endgame | 0 / 4,646 | 0 / 1,633,322,021 | 0.0000% |
| Synthetic 16x | second chance | 1,484 / 5,983 | 19,946 / 2,435,726,565 | 0.0008% |
| Synthetic 16x | repair | 0 / 0 | 0 / 0 | - |
| Synthetic 16x | cleanup second chance | 26 / 661 | 0 / 136,117,219 | 0.0000% |
| Synthetic 16x | post-via recovery | 0 / 0 | 0 / 0 | - |
| Synthetic 16x | all | 1,510 / 11,290 | 19,946 / 4,205,165,805 | 0.0005% |

On the 29 boards, exact repeats used 24.81% of the repair expansions. This number has two parts:

- Repeats that failed again used 5.60% (25,047,056 expansions). A queue of changed regions can skip these.
- Repeats that found a path used 19.20% (85,832,522 expansions). Repair needs these paths, so a queue that
  drops failed connections cannot skip them.

For endgame and repair together, the exact repeats used 20.28% and the failed exact repeats used 4.58%.
The two tiled boards made no repair attempts. Exact repeats used 0% of their endgame expansions.

The search table has a limited size, so it can miss a repeat. It dropped five entries on `video`,
three on `orangecrab_ext_pll` and one on `glasgow_revC`. It dropped none on the other 26 boards.
It dropped 2,935 entries on `video-4x` and 189,176 on `video-16x`. Thus the exact repeat numbers of the tiled boards are
minimum values. The attempt counts do not use this table: no connection of a tiled board had a second attempt in the endgame.

An attempt can contain more than one search. A histogram entry `k: n` means that `n` pairs of net and source pad
had `k` attempts in one phase. An exact repeat is a search with a key that the table already has
([key](../../../docs/ARCHITECTURE.md)). The share is `repeat_failed_expansions` plus `repeat_found_expansions`,
divided by all expansions of the phase.

## Memory at phase boundaries

The table gives the largest sample of each field in MiB. Each column can have its maximum in a different phase.
On Linux the peak can decrease a little between two phases, because the page counts of the kernel are approximate:
`video-16x` went from 13,129,195,520 to 13,127,643,136 bytes. The four array columns are capacities of selected arrays. Their sum is not the resident memory.

| Board | Workers | Peak working set | Grid | Heuristics | Scratch | Overlays | KiCad routed | New DRC | Endgame attempts | Endgame expansions |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 9 | 46.3 | 3.2 | 0.0 | 15.1 | 0.0 | 20/20 | 0 | 0 | 0 |
| `interf_u` | 16 | 704.4 | 41.8 | 61.9 | 453.5 | 30.8 | 198/200 | 0 | 36 | 2,062,119 |
| `pic_programmer` | 16 | 594.3 | 54.9 | 18.5 | 461.8 | 10.1 | 125/125 | 0 | 0 | 0 |
| `StickHub` | 16 | 179.8 | 8.4 | 10.3 | 92.7 | 19.4 | 222/226 | 0 | 4 | 37,238 |
| `multichannel_mixer-unrouted` | 16 | 987.9 | 58.5 | 82.9 | 768.5 | 14.5 | 160/160 | 0 | 0 | 0 |
| `complex_hierarchy` | 16 | 322.4 | 26.1 | 6.3 | 247.1 | 3.5 | 112/112 | 0 | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 16 | 2,467.1 | 334.7 | 356.3 | 894.7 | 123.3 | 534/534 | 0 | 33 | 9,495,025 |
| `video` | 16 | 5,871.0 | 563.5 | 713.0 | 1,046.4 | 218.1 | 1434/1458 | 0 | 289 | 58,847,548 |
| `cap_chain` | 4 | 37.6 | 2.7 | 0.0 | 8.3 | 0.0 | 4/4 | 0 | 0 | 0 |
| `esp_prog` | 16 | 71.1 | 3.3 | 2.1 | 30.9 | 3.1 | 45/46 | 0 | 0 | 0 |
| `fb_t2q_fresh` | 16 | 923.3 | 32.4 | 143.3 | 400.1 | 52.0 | 115/139 | 0 | 60 | 5,099,462 |
| `fb_t2q_human` | 16 | 902.7 | 31.0 | 143.3 | 400.2 | 50.5 | 118/139 | 0 | 73 | 1,453,633 |
| `fb_t2q_pairs` | 16 | 924.0 | 32.4 | 143.3 | 400.3 | 53.0 | 115/139 | 0 | 60 | 5,099,462 |
| `fb_t2q_pairs2` | 16 | 920.4 | 32.6 | 143.3 | 401.8 | 49.5 | 118/139 | 0 | 67 | 4,764,139 |
| `flat_hierarchy` | 16 | 475.1 | 162.1 | 65.5 | 178.6 | 7.7 | 127/127 | 0 | 0 | 0 |
| `glasgow_revC` | 16 | 1,384.6 | 44.1 | 256.0 | 511.7 | 119.8 | 745/811 | 0 | 128 | 3,768,671 |
| `haasoscope_pro_max_test` | 16 | 9,160.3 | 119.9 | 1,019.2 | 1,748.2 | 169.1 | 336/544 | 0 | 144 | 1,636,872 |
| `lvds_converter_dualclk` | 14 | 157.1 | 8.6 | 5.2 | 99.1 | 7.5 | 54/54 | 0 | 0 | 0 |
| `orangecrab_ext_pll` | 16 | 818.9 | 21.7 | 116.0 | 222.4 | 112.0 | 548/735 | 0 | 173 | 2,805,932 |
| `qfn_csi_underpad_diff` | 4 | 72.6 | 8.1 | 2.6 | 25.1 | 0.5 | 4/4 | 0 | 0 | 0 |
| `qfn_diffpair_escape` | 1 | 30.6 | 2.1 | 0.0 | 1.6 | 0.0 | 1/1 | 0 | 0 | 0 |
| `qfn_interior_pads` | 2 | 32.1 | 2.1 | 0.0 | 3.2 | 0.0 | 3/3 | 0 | 0 | 0 |
| `qfn_underpad_coupling` | 1 | 31.3 | 2.1 | 0.0 | 1.5 | 0.0 | 0/0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 16 | 392.6 | 12.7 | 61.2 | 121.3 | 37.6 | 181/227 | 0 | 50 | 226,280 |
| `sonde_u` | 16 | 296.9 | 19.5 | 7.2 | 229.5 | 1.3 | 66/66 | 0 | 0 | 0 |
| `splitflap_driver` | 16 | 726.3 | 38.1 | 57.8 | 480.3 | 48.5 | 201/201 | 0 | 0 | 0 |
| `tigard` | 16 | 421.3 | 22.7 | 33.6 | 248.1 | 25.8 | 290/290 | 0 | 0 | 0 |
| `ulx3s` | 16 | 1,672.3 | 52.9 | 311.7 | 603.3 | 95.1 | 691/827 | 0 | 277 | 4,560,230 |
| `watchy` | 16 | 315.3 | 17.6 | 24.7 | 183.4 | 23.4 | 178/192 | 0 | 0 | 0 |
| `video-4x` | 9 | 12,140.2 | 1,756.6 | 1,192.7 | 1,041.0 | 120.4 | 5650/5832 | 0 | 1218 | 620,384,825 |
| `video-16x` | 7 | 12,521.0 | 2,085.5 | 1,049.4 | 1,681.1 | 28.0 | 22502/23328 | 0 | 4646 | 1,633,322,021 |

The last two rows are synthetic copies of `video`. KiCad counted 5,650 of 5,832 connections on 4x and 22,502 of 23,328 on 16x,
with no new DRC violation in the lists that it gave. On `video-16x` KiCad stopped the `silk_overlap` list at its limit
(`drc_truncated`), so the result for this type is not complete. These boards give no evidence about a real large board. The Windows sweep has the same counts,
expansions and attempts for both boards.

## Overhead

An A/B run cannot show a difference of 0.1%, because the times of one board change by more than that.
Thus [overhead.py](overhead.py) does two separate checks.

**1. The 0.1% limit.** The script measures the time of the added work and multiplies it by the counts of each board.
It uses the highest cost for each phase close: the first close of a process, or a close after a phase that did much work.
**Decision of the project owner, 23 December 2026: the limit of 0.1% applies to the total of the 29 boards.**
The report still lists the result of each board. A board above 0.1% is information and not a failure.
The calculated time does not contain the attempts of speculative work that the router did not accept, and the merge of the worker counts. These costs are small.

**2. The A/B comparison.** It looks for a loss that the calculation does not explain. **Its limit is 1%, not 0.1%.**
It alternates the router of `main` and the router of the branch. All sessions, counts and expansions must agree.

| Board | Evidence | Failure |
|---|---|---|
| Below 10 s | 8 to 200 pairs | The 99% interval of the median difference is above 1% of the base time plus two times the calculated time |
| Above 10 s | 1 to 7 pairs, and the same search code in the two programs | The median of new / base is above 1.25 |

One to seven pairs do not give a 99% interval. Their limit of 25% finds only a large loss, for example 50%.
**On the boards above 10 s, which have 94% of the router time (94.0% in the first test, 94.3% in the second), a loss below 25% outside the 13 search functions stays hidden.**
Thus the script also compares the machine code of 13 search functions, which expand the nodes, without the addresses.
Only one difference is permitted: all changed field offsets move by the same number of bytes, because a structure has a new field.
If the code is different, a board with fewer than eight pairs is "not checked".

**The factor of two is larger than necessary.** It was selected for the first cost model, which was too low. With the new costs, it permits an additional loss
equal to the known cost, for example 0.3 ms on `qfn_underpad_coupling`. In the second test, the limits of the five smallest boards were 5.0% to 7.8% of the run time.
The factor did not change, because a changed limit needs a new test.

A board is also "not checked" without a base run, or if its interval extends above 25% of the base time.
A run with fewer than 29 boards cannot pass.
The summary gives the number of these boards and their part of the router time, and the return code is then 4 and not 0.
`tests/python/test_item148_overhead.py` checks that a loss of 50% does not pass for a short board, a board with few pairs and a board without a base run.

### The first test of 24 December 2026 failed

The first exclusive test ran at 03:05 UTC on 24 December 2026, on a free PC, with `main` at `dcdaee33` and the branch at `f3524e99`.
It used 40 minutes and gave **return code 1**.

- The 0.1% limit passed: 9.541 ms added in 355.991 s for the 29 boards (0.0027%). All sessions and counts agreed, other programs used a maximum of 0.9% of the CPU, and all boards were checked.
- The A/B comparison failed on `qfn_underpad_coupling`. The lower end of its interval was 0.417 ms, and the limit was 0.409 ms.
- All five smallest boards had a loss above the calculated time:

| Board (200 pairs) | Router time | Median loss | 99% interval | Calculated then |
|---|---:|---:|---:|---:|
| `qfn_underpad_coupling` | 8 ms | 0.524 ms | 0.417 to 0.605 ms | 0.168 ms |
| `qfn_diffpair_escape` | 8 ms | 0.358 ms | 0.237 to 0.450 ms | 0.180 ms |
| `qfn_interior_pads` | 9 ms | 0.329 ms | 0.169 to 0.500 ms | 0.180 ms |
| `cap_chain` | 12 ms | 0.343 ms | 0.129 to 0.488 ms | 0.180 ms |
| `ecc83-pp` | 16 ms | 0.385 ms | 0.258 to 0.537 ms | 0.192 ms |

**The cause is the memory query, which reads `/proc/self/status` at the end of each phase.** Four routers ran `qfn_underpad_coupling`
500 times each in a random order (PC in use):

| Router | Median difference from `main` | 99% interval |
|---|---:|---:|
| `main`, a second copy | 0.037 ms | -0.041 to 0.142 ms |
| Branch | 0.521 ms | 0.417 to 0.635 ms |
| Branch without the memory query | 0.008 ms | -0.080 to 0.094 ms |
| Branch without the complete added work of a phase close | -0.016 ms | -0.077 to 0.075 ms |

The query is not always as fast as in the first calculation. That calculation used the median of 2,001 calls in a loop, with warm caches (11 µs on the free PC).
Clocks inside the router gave these times on 12 boards (PC in use):

| Phase close | Time of one close |
|---|---:|
| First close of the process | 67 to 95 µs |
| After a phase of 10 ms or more | 52 to 78 µs |
| After a phase of 1 to 10 ms | 46 to 69 µs |
| After a phase of 20 µs to 1 ms | 24 to 63 µs |
| After a phase below 20 µs | 17 to 29 µs |

**The router did not change.** The cost is usual for this query and necessary for one peak in each phase. A file that stays open saves approximately 5 µs
of each query, and not the expensive part. `getrusage` needs less than 2 µs, but its peak stays across `exec`.

**This changed after the result, only in `overhead.py` and in the cost test that it starts (`tests/test_endgame_budget.cpp`):**

1. The script now measures three costs of a close: the first close, a close after 32 MiB of new memory, and a close in a loop. It uses the median of 11 processes.
2. The A/B comparison uses a low estimate: the first close, one expensive close for each later phase of 1 ms or more, and the loop value for all others.
   The review measured the time inside the router on 12 boards: the low estimate was 7% to 31% below it on all of them. Thus it does not hide a loss behind a cost that is too high.
   An earlier measurement of the author gave 12% below to 11% above.
3. The 0.1% limit uses a high estimate: the highest cost for each close.
4. The 1% limit, the factor of two and the 25% limit did not change.

With the new costs (PC in use), the data of the failed test would pass: the limit for `qfn_underpad_coupling` is 0.83 ms, and the total is 73 ms in 356 s (0.021%).
**This is a calculation after the result, and not a pass.**

### The second test of 24 December 2026 passed

The rule changed after the first result, so new data from a free PC had to decide. The review accepted the changed script before the test.
The test ran from 04:46 to 04:56 UTC with `--earlier` and gave **return code 0**. [The complete result](overhead-2026-12-24-pass.json) is in this folder,
and also [the result of the failed test](overhead-2026-12-24-failed.json).

- Total of the 29 boards: 46.078 ms added in 354.635 s = **0.013%** (limit 0.1%). This is the high estimate.
- No loss that the calculation does not explain. For `qfn_underpad_coupling`, the lower end of the interval was 0.392 ms and the limit was 0.563 ms.
- All sessions, counts and expansions agreed. The 13 search functions were the same. All 29 boards were checked.
- 19 boards ran again. The ten boards above 10 s come from the failed test, which used the same two router files (same SHA-256). They have the mark "earlier run".
- **Disturbance:** short jobs of other agents and Git commands ran between 04:47 and 04:50, on the boards `interf_u` to `complex_hierarchy`.
  Other programs used a maximum of 0.7% of the CPU on each board (limit 5%).

The loss of a board is a failure if the lower end of its interval is above the limit. Boards with fewer than eight pairs have the median of new / base.
The script gave the mark in its table only after this test. The change does not change a number or the verdict.

| Board | Pairs | Router (s) | Added, low to high (ms) | Share | 99% interval of the difference (ms) | Limit (ms) |
|---|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 200 | 0.016 | 0.318 to 0.993 | 6.1176% | 0.298 to 0.674 | 0.794 |
| `interf_u` | 8 | 3.026 | 1.089 to 1.879 | 0.0621% | -137.750 to 531.060 | 32.662 |
| `pic_programmer` | 17 | 0.588 | 0.647 to 1.304 | 0.2217% | -28.669 to 19.087 | 7.249 |
| `StickHub` | 8 | 1.263 | 1.256 to 2.123 | 0.1681% | -14.700 to 30.110 | 15.028 |
| `multichannel_mixer-unrouted` | 20 | 0.547 | 0.805 to 1.614 | 0.2951% | -21.293 to 12.731 | 7.152 |
| `complex_hierarchy` | 45 | 0.230 | 0.525 to 1.180 | 0.5128% | -6.268 to -0.162 | 3.379 |
| `kit-dev-coldfire-xilinx_5213` (earlier run) | 3 | 28.683 | 1.272 to 2.115 | 0.0074% | ratio 0.992 | ratio 1.25 |
| `video` (earlier run) | 2 | 83.642 | 1.301 to 2.194 | 0.0026% | ratio 1.007 | ratio 1.25 |
| `cap_chain` | 200 | 0.010 | 0.282 to 0.931 | 9.0271% | 0.149 to 0.347 | 0.664 |
| `esp_prog` | 78 | 0.130 | 0.574 to 1.304 | 1.0024% | -0.772 to 2.266 | 2.444 |
| `fb_t2q_fresh` (earlier run) | 4 | 15.965 | 1.194 to 2.034 | 0.0127% | ratio 0.987 | ratio 1.25 |
| `fb_t2q_human` (earlier run) | 4 | 12.422 | 1.015 to 1.728 | 0.0139% | ratio 1.032 | ratio 1.25 |
| `fb_t2q_pairs` (earlier run) | 4 | 15.797 | 1.194 to 2.034 | 0.0129% | ratio 1.028 | ratio 1.25 |
| `fb_t2q_pairs2` | 8 | 9.507 | 0.970 to 1.707 | 0.0180% | -1,027.200 to 304.560 | 98.761 |
| `flat_hierarchy` | 8 | 1.383 | 0.586 to 1.242 | 0.0898% | -106.110 to -26.140 | 15.546 |
| `glasgow_revC` (earlier run) | 3 | 23.015 | 1.460 to 2.378 | 0.0103% | ratio 0.983 | ratio 1.25 |
| `haasoscope_pro_max_test` (earlier run) | 2 | 103.287 | 1.254 to 2.120 | 0.0021% | ratio 0.996 | ratio 1.25 |
| `lvds_converter_dualclk` | 50 | 0.201 | 0.501 to 1.180 | 0.5880% | -2.544 to 1.812 | 3.006 |
| `orangecrab_ext_pll` (earlier run) | 4 | 16.540 | 1.389 to 2.307 | 0.0139% | ratio 0.992 | ratio 1.25 |
| `qfn_csi_underpad_diff` | 62 | 0.161 | 0.440 to 1.117 | 0.6924% | -0.995 to 2.061 | 2.481 |
| `qfn_diffpair_escape` | 200 | 0.008 | 0.257 to 0.931 | 11.4719% | 0.189 to 0.400 | 0.593 |
| `qfn_interior_pads` | 200 | 0.009 | 0.257 to 0.931 | 9.8296% | 0.192 to 0.449 | 0.606 |
| `qfn_underpad_coupling` | 200 | 0.008 | 0.245 to 0.869 | 11.2164% | 0.392 to 0.559 | 0.563 |
| `rp2350_fpga_eensy_prePlane` (earlier run) | 4 | 12.275 | 1.387 to 2.305 | 0.0188% | ratio 1.022 | ratio 1.25 |
| `sonde_u` | 56 | 0.190 | 0.464 to 1.117 | 0.5869% | -4.267 to -0.016 | 2.852 |
| `splitflap_driver` | 10 | 1.056 | 0.829 to 1.614 | 0.1528% | -87.940 to 14.260 | 12.337 |
| `tigard` | 9 | 1.165 | 0.756 to 1.490 | 0.1279% | -53.510 to 44.000 | 13.358 |
| `ulx3s` (earlier run) | 3 | 22.843 | 1.221 to 2.088 | 0.0091% | ratio 0.997 | ratio 1.25 |
| `watchy` | 16 | 0.665 | 0.690 to 1.248 | 0.1876% | -29.469 to 17.599 | 7.970 |

The share of 16 boards is above 0.1%, because a phase close has a fixed time. The largest is 11.5% on `qfn_diffpair_escape` (0.9 ms of 8 ms, high estimate).
This is information and not a failure (decision of 23 December).

### First estimate

This estimate is from 23 December 2026, before the failed test, with the PC in use. It uses only the loop value, so it is too low:

| Work | Time of one call | Calls on the 29 boards |
|---|---:|---:|
| Memory query (a read of `/proc/self/status`) | 15.7 µs | 729 |
| Phase close, with the memory query and the array sizes | 16.9 µs | 729 |
| Count of one attempt | 39 ns | 36,505 |

The added time is 14 ms in 761 s of router time (0.0018%). But a phase close has a fixed time, and eight small boards
have run times below 0.31 s. The estimate for them is above 0.1%: `ecc83-pp`, `cap_chain`, `esp_prog`, `qfn_csi_underpad_diff`,
`qfn_diffpair_escape`, `qfn_interior_pads`, `qfn_underpad_coupling` and `sonde_u`. The largest value is 1.8%
(0.25 ms of 14 ms) on `qfn_diffpair_escape`.

### The command

Run this command on a free PC. `BASE` is a build of `main`, `NEW` is a build of the branch and `DSN` is an output folder of `tools/bench.py`:

```sh
python3 bench/sweeps/2026-12-23_item148-memory-retries/overhead.py --base BASE/hyperroute --new NEW/hyperroute \
    --tests NEW/tests/kr_tests --dsn DSN --out DIR
```

| Return code | Meaning |
|---:|---|
| 0 | pass |
| 1 | fail: the 0.1% limit, a loss, or different sessions or counts |
| 2 | error |
| 3 | not valid: other programs used the CPU |
| 4 | the evidence is not sufficient: a board is not checked, or one of the 29 boards is missing |

Each board first gets one pair. Then the script adds pairs to the boards above 10 s while the calculated end stays below 40 minutes
(`--max-minutes`). On the free PC, the complete test used 40 minutes, and the test with `--earlier` used 10 minutes.

`--earlier DIR` takes the boards above 10 s from an earlier run. This is permitted only if the SHA-256 values of the two router programs are the same.
All boards below 10 s run again. The table marks each board from the earlier run, and the summary gives their names.

## Method

The router was built from [92830d55](https://github.com/lfarrand/hyperroute/commit/92830d55) with Clang 18.1.3
(Release, `-O3`). The computer ran WSL2 Ubuntu 24.04 on Windows 11 Pro, with an AMD Ryzen 9 9950X3D2 (16 cores, 32 threads).
KiCad CLI and pcbnew were 10.0.9. A maximum of two boards ran at the same time, and other work ran on the computer.

`tools/bench.py` routed each board one time at 16 threads and KiCad checked the result. The two tiled boards ran one at a time.
The 2-hour limit of the shell stopped the first run of `video-4x`, so that board ran again from the start.
[collect.py](collect.py) then ran the router of `main` and the router of the branch on the same DSN files at 1 and 4 threads.
It compares the session bytes, routed counts, vias, searches and the expansions of each phase.
The histograms are equal at 1, 4 and 16 threads.

After these runs, the branch merged `main` at `8e971e1e` and then at `dcdaee33`. These merges change the board audits and the KiCad reader, and not the routing code.
The records and the 116 runs were not repeated. The overhead test compares the sessions of the two new builds again.
