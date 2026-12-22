# Plan item 27: the worker pool (step 1) and the ready set (step 2's measurement), 2026-11-22

Everything here is from `item-27-worker-pool` (pull request #63) against `main` at `a5507d8`,
whose router source is that of `0acc613`.

## 1. What step 1 could save, measured before it was built

The item asks for this first: the batches per pass, and the cost of creating and joining a
thread on Lee's PC. Their product is what a pool can save.

**Threads created.** From the reports of the 32-thread runs of
`bench/sweeps/2026-11-21_pc-spread-1t-vs-32t/` (`0acc613`). A batch of s nets creates at most
s - 1 threads, so a run creates at most (nets in batches) - (batches):

| board | passes | batches | nets in them | nets a batch | threads created, at most | negotiation (s) | router (s) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 2 | 15 | 15 | 1.00 | 0 | 0.01 | 0.01 |
| `complex_hierarchy` | 9 | 70 | 126 | 1.80 | 56 | 0.21 | 0.33 |
| `multichannel_mixer-unrouted` | 11 | 114 | 204 | 1.79 | 90 | 0.57 | 1.04 |
| `pic_programmer` | 17 | 111 | 138 | 1.24 | 27 | 1.00 | 1.18 |
| `StickHub` | 40 | 393 | 432 | 1.10 | 39 | 1.70 | 1.89 |
| `interf_u` | 17 | 717 | 888 | 1.24 | 171 | 2.93 | 8.27 |
| `kit-dev-coldfire-xilinx_5213` | 20 | 1336 | 1683 | 1.26 | 347 | 34.45 | 58.87 |
| `video` | 18 | 3034 | 4335 | 1.43 | 1301 | 117.38 | 196.58 |

**The cost of a thread** (`thread_cost.cpp` in this folder; Lee's PC, AMD Ryzen 9 9950X3D2,
Windows 11, Clang 23.1.6 `-O3`, the PC in use, three runs, each the median of 21 rounds of 2000):

| | microseconds |
|---|---:|
| create one thread and join it | 78.0 to 81.6 |
| create seven and join them, per thread | 45.8 to 47.2 |
| wake one parked thread and wait for its answer | 0.68 to 0.71 |

**The product.** video: at most 1301 threads at 80 microseconds is 0.10 s of 196.6 s (0.05%).
coldfire: 0.03 s of 58.9 s. **Creating threads was never the cost, and the pool saves nothing
that can be measured on the large boards by not creating them.**

**What the threads did cost was their search state.** In the same sweep the four small boards
were 7% to 24% slower at 32 threads than at 1. Per phase, the whole of that difference is in
"static build", where every thread's full-grid search state was sized at the start whether or
not the thread would ever route a net (medians of three runs, 1 thread to 32):

| board | static build, extra seconds at 32 threads | router seconds, 1 thread to 32 |
|---|---:|---|
| `complex_hierarchy` | 0.050 | 0.262 to 0.308 |
| `multichannel_mixer-unrouted` | 0.179 | 0.867 to 1.021 |
| `pic_programmer` | 0.095 | 1.108 to 1.182 |
| `StickHub` | 0.020 | 1.846 to 1.877 |
| `interf_u` | 0.078 | 8.112 to 8.154 |
| `kit-dev-coldfire-xilinx_5213` | 0.223 | 57.875 to 57.971 |
| `video` | 0.229 | 202.645 to 196.580 |

So the pool sizes a worker's state the first time that worker routes a net, on its own thread.
Negotiation itself took within 5% of the same time at 1 thread and at 32 on every board (video
123.4 s to 117.4 s).

## 2. Step 1 changes no route

`tools/ab_bench.py --require-identical`, one round, on a cloud machine (2 cores, GCC), the same
DSNs and rule options for both builds. Base is the build of `main`'s router source.

- **The six smaller demos** (`cloud-identical-small.json`): base at 1 thread; the pool at 1, 2
  and 8 threads, and at 2 threads with `--profile-nets`. Every session, expansion count and
  routed count the same.
- **coldfire and video** (`cloud-identical-big.json`): base at 1 thread; the pool at 1 and 2
  threads. The same.

The seconds in those files are one run each on a shared 2-core machine and say nothing.

## 3. Step 2's measurement: how many nets could run at once

`hyperroute --profile-nets --threads 1` on each demo, then `tools/ready_set.py` on the reports
(`ready_set.txt`, `ready_set.json`). The tool replays every negotiation pass from the nets'
windows and expansions, counting time in expansions, which are the same on every machine. Each
cell is the speed-up of negotiation over one worker, and of the whole run in brackets with
everything outside the nets' routing left on one thread.

| board | rule | 2 workers | 8 workers | 32 workers | any number |
|---|---|---|---|---|---|
| `interf_u` | today's batches | 1.03x (1.01x) | 1.03x (1.01x) | 1.03x (1.01x) | 1.03x (1.01x) |
| `interf_u` | by dependence (step 2) | 1.01x (1.00x) | 1.01x (1.00x) | 1.01x (1.00x) | 1.01x (1.00x) |
| `interf_u` | snapshot groups of 32 (item 12's ceiling) | 1.91x (1.16x) | 4.84x (1.30x) | 6.00x (1.32x) | 6.00x (1.32x) |
| `kit-dev-coldfire-xilinx_5213` | today's batches | 1.02x (1.01x) | 1.02x (1.01x) | 1.02x (1.01x) | 1.02x (1.01x) |
| `kit-dev-coldfire-xilinx_5213` | by dependence (step 2) | 1.03x (1.01x) | 1.03x (1.02x) | 1.03x (1.02x) | 1.03x (1.02x) |
| `kit-dev-coldfire-xilinx_5213` | snapshot groups of 32 (item 12's ceiling) | 1.89x (1.32x) | 4.33x (1.66x) | 6.13x (1.77x) | 6.13x (1.77x) |
| `video` | today's batches | 1.06x (1.03x) | 1.07x (1.04x) | 1.07x (1.04x) | 1.07x (1.04x) |
| `video` | by dependence (step 2) | 1.14x (1.07x) | 1.15x (1.08x) | 1.15x (1.08x) | 1.15x (1.08x) |
| `video` | snapshot groups of 32 (item 12's ceiling) | 1.94x (1.37x) | 5.17x (1.82x) | 7.91x (1.95x) | 7.91x (1.95x) |

All eight boards and groups of 8 are in `ready_set.txt`.

**Step 2 is a no-go, by the item's own rule.** The item says: if the mean number of nets ready
at once is under 2 on video, stop at step 1. It is 1.15 on video, 1.03 on coldfire and 1.01 on
interf_u, with workers to spare. The windows overlap in long chains: in video's first pass the
371 nets form a chain of waiting 230 nets long.

**Today's batches are worth less than was thought.** [PERFORMANCE.md](../../../docs/PERFORMANCE.md)
gave 1.3x as the cap on video from "24% of negotiation's expansions run in batches of two or
more". Replayed net by net it is 1.07x: a batch waits for its slowest net, and the nets that
share a batch are mostly the cheap ones.

**The work is not in a few nets.** The costliest 1% of net routings hold 12% of video's
negotiation work and the costliest single one 0.5% (coldfire 10% and 0.7%, interf_u 6% and
0.9%). So routing several nets at once, whatever their windows, has room: that is item 12, and
the last rows are its ceiling. It is a ceiling and not a forecast: it counts no net twice, and
what item 12 has to show is that nets routed without seeing each other do not need more passes.
Item 12's bar is 5x on video's negotiation at 8 threads; the ceiling at 8 workers is 5.17x with
groups of 32 and 3.82x with groups of 8.

**Negotiation is about half of a run.** 44% of video's expansions, 48% of coldfire's and 71% of
interf_u's are outside the nets' routing in negotiation (the endgame, the second chance, repair
and clean-up), so even at its ceiling item 12 gives under 2x on a whole run. The rest is item 13.

No net's routing left its window on any board (the "outside window" column of `ready_set.txt`
is 0 everywhere), so the rule's handling of such nets did not enter.

## 4. Step 1 on Lee's PC: three interleaved runs at 1 thread and at 32

`tools/ab_bench.py --require-identical --rounds 3`, `main`'s router (the build of `0acc613`
that made record `pc/0001`) against this branch at `cc8f909`, both Clang 23.1.6 with the same
flags, the same pre-exported DSNs and rule options, one process at a time, the PC in use,
2026-11-22 from 06:53 UTC. Wall seconds of the whole process, median and range. Every session,
expansion count and routed count is the same in all 96 runs.

**1 thread** (`pc-ab-1-thread.json`):

| board | `main` (s) | the pool (s) | `main` over the pool | verdict | session and expansions |
|---|---:|---:|---:|---|---|
| `ecc83-pp` | 0.03 `[0.03..0.03]` | 0.03 `[0.03..0.03]` | 0.99x | not resolved | identical |
| `complex_hierarchy` | 0.28 `[0.28..0.36]` | 0.32 `[0.31..0.34]` | 0.89x | not resolved | identical |
| `multichannel_mixer-unrouted` | 1.04 `[0.95..1.21]` | 1.09 `[0.93..1.16]` | 0.95x | not resolved | identical |
| `pic_programmer` | 1.32 `[1.29..1.40]` | 1.31 `[1.15..1.45]` | 1.00x | not resolved | identical |
| `StickHub` | 1.97 `[1.90..2.32]` | 1.97 `[1.92..2.11]` | 1.00x | not resolved | identical |
| `interf_u` | 8.82 `[8.58..9.64]` | 8.70 `[8.65..8.80]` | 1.01x | not resolved | identical |
| `kit-dev-coldfire-xilinx_5213` | 63.75 `[63.30..67.95]` | 63.52 `[62.81..69.09]` | 1.00x | not resolved | identical |
| `video` | 218.68 `[216.01..220.97]` | 238.30 `[219.76..241.14]` | 0.92x | not resolved | identical |

**32 threads** (`pc-ab-32-threads.json`):

| board | `main` (s) | the pool (s) | `main` over the pool | verdict | session and expansions |
|---|---:|---:|---:|---|---|
| `ecc83-pp` | 0.04 `[0.03..0.04]` | 0.03 `[0.03..0.03]` | 1.14x | not resolved | identical |
| `complex_hierarchy` | 0.42 `[0.42..0.43]` | 0.34 `[0.33..0.37]` | 1.24x | faster | identical |
| `multichannel_mixer-unrouted` | 1.27 `[1.23..1.31]` | 1.08 `[1.07..1.09]` | 1.18x | faster | identical |
| `pic_programmer` | 1.46 `[1.37..1.49]` | 1.27 `[1.18..1.29]` | 1.15x | faster | identical |
| `StickHub` | 2.19 `[2.12..2.28]` | 2.17 `[2.17..2.33]` | 1.01x | not resolved | identical |
| `interf_u` | 9.76 `[8.74..10.66]` | 9.82 `[9.61..10.58]` | 0.99x | not resolved | identical |
| `kit-dev-coldfire-xilinx_5213` | 65.25 `[63.81..73.78]` | 70.66 `[69.00..71.66]` | 0.92x | not resolved | identical |
| `video` | 200.84 `[194.60..242.77]` | 208.63 `[199.17..246.36]` | 0.96x | not resolved | identical |

- **At 32 threads three of the small boards are faster and resolved** (1.15x to 1.24x): that is
  the search state no longer sized for threads that route nothing. Nothing else is resolved.
- **At 1 thread nothing is resolved either way.**
- **Two medians stood out in those three rounds and were measured again.** video at 1 thread:
  the pool's median was 9% above `main`'s, the ranges overlapping by 1.2 s. coldfire at 32
  threads: 8% above, inside `main`'s range.

**Measured again: five rounds at 1 thread on video and coldfire** (`pc-ab-1-thread-five-rounds.json`;
2026-11-22, 07:55 to 09:06 UTC, the PC in use). `main` against the branch at `267b531` ("the
pool") and against the first measurement's own binary, `cc8f909`. Every session identical.

| board | `main` (s) | the pool, `267b531` (s) | the pool, `cc8f909` (s) | verdicts |
|---|---:|---:|---:|---|
| `kit-dev-coldfire-xilinx_5213` | 61.12 `[56.99..65.10]` | 61.11 `[59.74..62.91]` | 62.76 `[60.69..62.88]` | not resolved (1.00x, 0.97x) |
| `video` | 217.87 `[197.12..227.32]` | 213.82 `[197.39..216.08]` | 213.88 `[194.92..217.92]` | not resolved (1.02x, 1.02x) |

**The 9% was the machine.** Over five rounds the same binary that had measured 9% slower on
video measures 2% faster by the median, and the three builds' ranges lie on top of each other.
Step 1 is not worse at 1 thread or at 32 on any of the 8 demos beyond the range of the runs.

`cc8f909` is the pool without `--profile-nets` and the snapshot experiment, which came after;
both are off by default and add a branch a batch.

## Files

- `pc-ab-1-thread.json`, `pc-ab-32-threads.json`, `pc-ab-1-thread-five-rounds.json`:
  `tools/ab_bench.py`'s summaries of section 4.

- `thread_cost.cpp`: the thread-cost measurement of section 1.
- `cloud-identical-small.json`, `cloud-identical-big.json`: `tools/ab_bench.py`'s summaries of
  section 2.
- `ready_set.txt`, `ready_set.json`: `tools/ready_set.py`'s output of section 3. The reports it
  read (0.5 MB for video) are not kept: the command above makes them again, and they are the
  same on every machine.
