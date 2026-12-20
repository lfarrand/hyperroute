# Plan item 34: large pages for the grid's arrays, 2026-11-22

From `item-34-large-pages` (pull request #64, router source of `7f17d3c`, which is the router
source `main` has had since `0f5a64a`) against `main` at `2e0fb79`. Three variants: **base** is a build of `main`; **off** is this branch run without the
option; **large** is this branch run with `--large-pages`.

## 1. On Lee's PC, all 8 demos (`pc-ab-32-threads.json`)

AMD Ryzen 9 9950X3D2, Windows 11, Clang 23.1.6, Release, both builds made in one go by the same
script. `tools/ab_bench.py --rounds 3 --require-identical -- --threads 32`, one router at a
time, the three variants interleaved and rotated each round. **The PC was in use.** Wall
seconds, the median of three and the range.

| board | base | off | large | large against base |
|---|---|---|---|---|
| `ecc83-pp` | 0.03 [0.02..0.03] | 0.03 [0.02..0.03] | 0.03 [0.03..0.03] | not resolved |
| `complex_hierarchy` | 0.31 [0.29..0.34] | 0.29 [0.28..0.35] | 0.32 [0.27..0.32] | not resolved |
| `multichannel_mixer-unrouted` | 1.02 [0.97..1.02] | 0.99 [0.95..1.00] | 0.93 [0.89..0.96] | **1.10x** |
| `pic_programmer` | 1.17 [1.16..1.25] | 1.16 [1.16..1.25] | 1.20 [1.10..1.23] | not resolved |
| `StickHub` | 1.95 [1.88..2.10] | 2.11 [1.86..2.12] | 1.92 [1.87..2.07] | not resolved |
| `interf_u` | 8.34 [7.97..9.73] | 8.28 [8.27..8.43] | 8.25 [8.14..8.42] | not resolved |
| `kit-dev-coldfire-xilinx_5213` | 60.79 [60.27..62.64] | 61.09 [60.65..62.28] | 57.87 [57.20..58.19] | **1.05x** |
| `video` | 205.76 [200.84..206.59] | 209.04 [208.98..209.25] | 192.04 [191.21..193.49] | **1.07x** |

"Not resolved" is the tool's verdict: the ranges overlap. Sum of the medians: base 279.4 s,
large 262.6 s (1.06x), nearly all of it video and coldfire.

**Every session, expansion count and routed count is the same** across the three variants and
across each variant's own three runs (72 runs, `differences` empty).

**The pages were obtained in every one of the 24 runs with the option** (`pc-large-obtained.json`,
read from each run's report): status `ok`, no request refused. Bytes of the arrays in large
pages, of the bytes they hold (the same in all three rounds):

| board | in large pages | held | blocks of node records |
|---|---:|---:|---:|
| `ecc83-pp` | 0 | 5.5 MB | 1 |
| `StickHub` | 16.2 MB | 25.6 MB | 3 |
| `complex_hierarchy` | 103.4 MB | 108.3 MB | 7 |
| `pic_programmer` | 155.7 MB | 160.1 MB | 5 |
| `interf_u` | 164.5 MB | 172.0 MB | 7 |
| `multichannel_mixer-unrouted` | 1005.9 MB | 1007.1 MB | 19 |
| `kit-dev-coldfire-xilinx_5213` | 2253.1 MB | 2255.1 MB | 14 |
| `video` | 2483.1 MB | 2483.1 MB | 7 |

An array under 2 MiB (the large page size) is not asked for: that is all of `ecc83-pp` and the
remainder elsewhere. The account already held "Lock pages in memory"; nothing was changed on
the PC.

**Where the gain is** (medians of the phase seconds in the same runs; not in the summary file,
computed from the tool's `runs.jsonl`, which is not kept here for its size):

| board | negotiation, base to large | after negotiation, base to large |
|---|---|---|
| `kit-dev-coldfire-xilinx_5213` | 35.57 to 35.01 s (1.02x) | 24.90 to 22.41 s (1.11x) |
| `video` | 121.68 to 118.13 s (1.03x) | 83.53 to 73.53 s (1.14x) |

A hypothesis for the split, not tested: negotiation's searches are clipped to a net's window, so
they stay within few pages; the endgame, second chance, repair and clean-up search the whole
board.

## 2. The option off against `main`: one resolved difference, not confirmed

In the table above `off` is 1.6% slower than `base` on video with ranges that do not overlap
(209.04 [208.98..209.25] against 205.76 [200.84..206.59]); on the other seven boards nothing is
resolved. With the option off every block comes from `operator new` as before, and no line of
the search changed; what did change is the size of the vector objects (an allocator with a
pool and a name is 16 bytes more) and so where the router's fields sit.

**A second run of those two variants alone did not find it again**
(`pc-ab-off-against-main-five-rounds.json`: the same two builds, video and coldfire, five
interleaved rounds, 32 threads, the PC in use, and visibly busier during rounds 3 and 4):

| board | base | off | |
|---|---|---|---|
| `kit-dev-coldfire-xilinx_5213` | 60.63 [59.61..62.37] | 61.01 [59.66..66.94] | not resolved |
| `video` | 207.54 [201.78..238.90] | 209.17 [206.41..236.90] | not resolved |

Video round by round, base then off, in seconds: 205.79 and 206.41; 208.17 and 206.48; 201.78
and 223.17; 238.90 and 236.90; 207.54 and 209.17. Off is the faster in two rounds of five and
within 1.7 s in four; the fifth (round 3) is a run that something else on the PC slowed, as
round 4 shows for both. Sessions and expansions the same in all 20 runs.

**What that leaves:** a cost of the option being off of at most about 1% on video, which
these runs can neither show nor rule out, against 7% gained with it on. It was not chased
further.

## 3. A screen on the Linux cloud machine (`cloud-screen.json`)

2 cores, kernel 6.18, transparent huge pages set to `madvise`, GCC, Release. `off` against
`large` on two boards, three interleaved rounds. **Cloud times are a screen, not a result**
(plan decision 24); it is here because it is the only run of the Linux path.

| board | off | large | | in huge pages (AnonHugePages), of held |
|---|---|---|---|---|
| `interf_u` | 10.19 [9.50..10.26] | 9.97 [9.93..10.11] | not resolved | 64.3 of 71.9 MB, every round |
| `kit-dev-coldfire-xilinx_5213` | 85.73 [84.51..94.26] | 74.95 [74.10..82.59] | 1.14x | 508.5 of 510.5 MB, every round |

Sessions and expansions the same. The 1.14x is the figure pull request #44 measured on this
kind of machine with a glibc setting and no code (`bench/sweeps/2026-11-20_micro-ab/`).

## What was not measured

- One thread count (32). At 1 thread the node records are one block, not 7 to 19.
- A machine whose memory is fragmented (up for long, or short of memory), where Windows refuses
  the request or takes long to answer it: every request here was granted.
- macOS: the option reports `unsupported` there and allocates as without it (CI only).
- The rule boards and Lee's own boards.
