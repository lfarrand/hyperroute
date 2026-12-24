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

**PC in use.** These measurements support no speed claim. The exclusive test of the 0.1% limit did not run.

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

**The decision for item 149 is open.** Its kill condition names only the endgame expansions (0%). Its "Why" text also names the second chance (39.20% together).
The project owner decides if the condition includes the second chance.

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
**On the boards above 10 s, which have 97.1% of the router time, a loss below 25% outside the 13 search functions stays hidden.**
Thus the script also compares the machine code of 13 search functions, which expand the nodes, without the addresses.
Only one difference is permitted: all changed field offsets move by the same number of bytes, because a structure has a new field.
If the code is different, a board with fewer than eight pairs is "not checked".

A board is also "not checked" without a base run, or if its interval extends above 25% of the base time.
A run with fewer than 29 boards cannot pass.
The summary gives the number of these boards and their part of the router time, and the return code is then 4 and not 0.
`tests/python/test_item148_overhead.py` checks that a loss of 50% does not pass for a short board, a board with few pairs and a board without a base run.

### The test of 24 December 2026 failed

The first exclusive test ran at 03:05 UTC on 24 December 2026, on a free PC, with `main` at `dcdaee33` and the branch at `f3524e99`.
It used 40 minutes and gave **return code 1**.

- The 0.1% limit passed: 9.541 ms added in 355.991 s for the 29 boards (0.0027%). All sessions and counts agreed, no other program used the CPU, and all boards were checked.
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

**This changed after the result, in `overhead.py` only:**

1. The script now measures three costs of a close: the first close, a close after 32 MiB of new memory, and a close in a loop. It uses the median of 11 processes.
2. The A/B comparison uses a low estimate: the first close, one expensive close for each later phase of 1 ms or more, and the loop value for all others.
   This estimate was 12% below to 11% above the time inside the router on the 12 boards.
3. The 0.1% limit uses a high estimate: the highest cost for each close.
4. The 1% limit, the factor of two and the 25% limit did not change.

With the new costs (PC in use), the data of the failed test would pass: the limit for `qfn_underpad_coupling` is 0.83 ms, and the total is 73 ms in 356 s (0.021%).
**This is a calculation after the result, and not a pass.** A new exclusive test must decide.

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
(`--max-minutes`). The complete test used 40 minutes on the free PC.

`--earlier DIR` takes the boards above 10 s from an earlier run. This is permitted only if the SHA-256 values of the two router programs are the same.
All boards below 10 s run again. The summary gives the names of the boards from the earlier run.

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
