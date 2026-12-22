# Item 13 on Lee's PC: threads and the run-ahead, in seconds (2026-11-22, 23:33 to 2026-11-23, 00:21 UTC)

**The scripts here now pass `--speculate 0` where the run-ahead is meant to be on.** When these
runs were made it was on by default, so the scripts that ran named no option for it; since it
became opt-in (2026-11-23) the same scripts would have measured it off. `br8` in the tables is
`--speculate 0` in today's terms; nothing was measured again for this change.

Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, Windows 11 Pro), Clang 23.1.6, `--large-pages`,
the 8 demos' DSN files, three interleaved rounds, `tools/ab_bench.py --require-identical`
(`run13.cmd`; `pc-ab-threads-and-speculation.json`, `.md`). No other router was running at the
start (checked twice, 45 s apart); one of another session's was running at 00:40, after this run
had ended at 00:21, and what ran in between was not checked.

| variant | build | options |
|---|---|---|
| `main1` | `main` `54edc04` | `--threads 1` |
| `main8` | `main` `54edc04` | `--threads 8` |
| `br1` | this branch, `c3523d7` | `--threads 1` |
| `br8` | this branch, `c3523d7` | `--threads 8` (the run-ahead on, its default) |
| `br8off` | this branch, `c3523d7` | `--threads 8 --speculate 1` (the run-ahead off) |

**Sessions and expansions are the same in all five variants on all 8 boards, every round** (the
run exited 0).

## The whole run (seconds, median and range of three rounds)

| board | main1 | main8 | br1 | br8 | br8off |
|---|---|---|---|---|---|
| video | 134.60 [134.11..139.02] | 132.56 [128.73..133.16] | 137.89 [135.15..138.61] | 126.20 [124.54..126.64] | 129.60 [129.03..133.79] |
| kit-dev-coldfire-xilinx_5213 | 44.35 [44.23..56.27] | 44.02 [43.81..55.38] | 44.53 [44.46..46.55] | 39.66 [39.48..41.86] | 44.47 [44.45..45.56] |
| interf_u | 7.99 [7.90..10.99] | 8.17 [7.74..10.97] | 8.04 [7.97..11.03] | 6.71 [6.68..9.00] | 8.17 [7.87..10.96] |
| StickHub | 1.78 [1.76..2.26] | 1.86 [1.76..2.16] | 1.86 [1.75..2.10] | 1.79 [1.77..2.16] | 1.78 [1.76..2.16] |
| pic_programmer | 0.93 [0.90..1.00] | 0.91 [0.90..0.97] | 0.92 [0.91..0.95] | 0.95 [0.93..0.95] | 0.93 [0.92..0.99] |
| multichannel_mixer-unrouted | 0.83 [0.82..0.83] | 0.82 [0.79..0.84] | 0.82 [0.82..0.90] | 0.80 [0.79..0.84] | 0.81 [0.80..0.85] |
| complex_hierarchy | 0.26 [0.24..0.31] | 0.24 [0.23..0.33] | 0.24 [0.23..0.31] | 0.23 [0.23..0.34] | 0.25 [0.23..0.29] |
| ecc83-pp | 0.03 [0.03..0.05] | 0.03 [0.03..0.04] | 0.03 [0.03..0.04] | 0.03 [0.03..0.04] | 0.03 [0.03..0.04] |

- **With the run-ahead at 8 threads, against `main` at 8 threads:** coldfire 39.66 s against
  44.02 s (1.11x), video 126.20 s against 132.56 s (1.05x), interf_u 6.71 s against 8.17 s
  (1.22x). The tool calls coldfire and video resolved against `main1` and interf_u not (one
  round of every variant on interf_u took about 3 s longer than the other two).
- **The added tests cost nothing that shows:** `br1` against `main1` and `br8off` against
  `main8` are inside the spread on every board (video 137.89 s against 134.60 s at one thread,
  not resolved; 129.60 s against 132.56 s at eight).
- **`main` itself gains nothing from 8 threads:** 132.56 s against 134.60 s on video, 44.02 s
  against 44.35 s on coldfire.
- The five small boards never build a replica (the phases cost under 2M expansions) and do not
  move.

## The phases the item is about (seconds, median of three rounds; `phase_seconds.py`, `.txt`)

| board | variant | negotiation | second chance | repair | second chance after clean-up | endgame | clean-up | the five together |
|---|---|---|---|---|---|---|---|---|
| coldfire | main1 | 22.84 | 5.95 | 10.69 | 1.64 | 1.10 | 2.08 | 21.46 |
| coldfire | br1 | 22.82 | 5.83 | 10.82 | 1.67 | 1.11 | 2.11 | 21.54 |
| coldfire | br8off | 22.47 | 6.05 | 10.96 | 1.67 | 1.20 | 2.11 | 22.00 |
| coldfire | **br8** | 22.39 | **3.10** | **9.71** | **0.92** | 1.20 | 2.08 | **17.02** |
| video | main1 | 93.17 | 21.12 | 0.00 | 0.01 | 9.38 | 10.44 | 40.95 |
| video | br1 | 95.06 | 21.65 | 0.00 | 0.01 | 9.79 | 10.85 | 42.29 |
| video | br8off | 87.58 | 21.33 | 0.00 | 0.01 | 9.67 | 10.65 | 41.66 |
| video | **br8** | 89.98 | **14.87** | 0.00 | 0.01 | 9.54 | 10.83 | **35.26** |
| interf_u | main1 | 3.05 | 1.29 | 2.66 | 0.13 | 0.29 | 0.49 | 4.86 |
| interf_u | br1 | 3.05 | 1.32 | 2.67 | 0.13 | 0.29 | 0.51 | 4.93 |
| interf_u | br8off | 3.02 | 1.41 | 2.73 | 0.13 | 0.30 | 0.49 | 5.08 |
| interf_u | **br8** | 2.93 | **0.69** | **2.11** | 0.12 | 0.29 | 0.50 | **3.71** |

## Against the item's bar: not met

The bar is the endgame, repair and clean-up together 3x faster at 8 threads than at 1, on
coldfire and video. Taking the five phases after negotiation together, this branch at 8 threads
against itself at 1:

| board | 1 thread | 8 threads | faster by |
|---|---|---|---|
| coldfire | 21.54 s | 17.02 s | 1.27x |
| video | 42.29 s | 35.26 s | 1.20x |
| interf_u | 4.93 s | 3.71 s | 1.33x |

- **The second chance, which is what was built, is 1.5x to 1.9x faster:** coldfire 5.83 s to
  3.10 s (1.88x), video 21.65 s to 14.87 s (1.46x), interf_u 1.32 s to 0.69 s (1.91x).
- **Repair gains little:** coldfire 10.82 s to 9.71 s (1.11x), interf_u 2.67 s to 2.11 s
  (1.27x). On interf_u it does not lose, which the counts alone could not say.
- **The endgame and clean-up are not built and do not move:** on video they are 20.4 s of the
  35.3 s left, so nothing built here can reach 3x there; on video the budget is spent before
  repair, which takes no time in any variant.
- Peak memory is not in the report and was not recorded in this run; it was measured
  afterwards, below.

## Peak memory (2026-11-23, 06:29 to 06:41 UTC, at Lee's request)

The same two builds, `--large-pages`, one run each, one after another, no other router running
at the start or the end (`peak_memory.ps1`, `peak_memory.txt`). The script polls the process
every 250 ms for Windows' own peak counters. **Peak private bytes is the figure to read:** with
large pages the router's big tables are not in the working set, so the working-set peak (also
in the file) understates it.

| board | variant | options | peak private bytes | against `main` |
|---|---|---|---|---|
| video | `main` | `--threads 8` | 2,727 MB | |
| video | branch | `--threads 8 --speculate 1` (off) | 2,727 MB | the same |
| video | branch | `--threads 8` (default) | 6,465 MB | 2.4x, +3,738 MB |
| video | branch | `--threads 8 --speculate 8` | 11,940 MB | 4.4x, +9,213 MB |
| coldfire | `main` | `--threads 8` | 1,835 MB | |
| coldfire | branch | `--threads 8` (default) | 6,878 MB | 3.7x, +5,043 MB |

- **With the run-ahead off the branch uses exactly `main`'s memory.**
- **By default at 8 threads video needs about 6.5 GB where `main` needs 2.7 GB**, and coldfire
  6.9 GB where `main` needs 1.8 GB. The 8 GB limit on replicas is an estimate made beforehand;
  the measured additions (3.7 GB and 5.0 GB) are inside it. Lifting it with `--speculate 8`
  takes video to 11.9 GB. How many replicas each run built is not in the report (inferred from
  the additions, not shown: about 1.3 GB a replica on video).
- **The seconds of these runs are not a measurement of speed** (one run each, not interleaved,
  a poller alongside), but they are written down because they do not repeat video's gain: video
  154.5 s on `main`, 154.1 s with the run-ahead off, 160.3 s by default and 167.1 s with
  `--speculate 8`; coldfire 47.9 s on `main` and 44.2 s by default. Every one is about 20 s (video)
  slower than the night's interleaved rounds, so the PC was in a different state; whether
  video's 1.05x holds wants the interleaved run again.

## Again after #82, five rounds, to settle video (2026-11-23, 06:57 to 07:45 UTC, at Lee's request)

`main` `a89feea` (with #82's hot-loop fix) against this branch with that `main` merged in
(`a613913`); video, coldfire and interf_u; `--threads 8 --large-pages`; five interleaved rounds,
`--require-identical` (`run13b.cmd`; `pc-ab-5-rounds-after-82.json`, `.md`, `.rounds.txt`).
**The PC was in use:** no router was running at the start, another session's was running when
this was read, and the spread says so (video on `main` from 136.73 s to 154.78 s, coldfire from
36.90 s to 49.02 s). Sessions and expansions are the same in all three variants, every round.

| board | `main` | branch, run-ahead on | branch, run-ahead off |
|---|---|---|---|
| video | 139.34 [136.73..154.78] | 135.57 [128.47..148.01] | 140.83 [135.02..155.36] |
| kit-dev-coldfire-xilinx_5213 | 42.68 [36.90..49.02] | 39.76 [37.34..43.76] | 40.90 [36.68..47.67] |
| interf_u | 9.04 [8.57..11.57] | 8.33 [6.81..9.02] | 9.01 [8.09..10.98] |

`main`'s time over the branch's with the run-ahead on, round by round (each round's three runs
are minutes apart, so a round's own pair is the fairer comparison on a busy PC):

| board | round 1 | round 2 | round 3 | round 4 | round 5 |
|---|---|---|---|---|---|
| video | 1.046x | 0.956x | 1.042x | 1.056x | 1.064x |
| kit-dev-coldfire-xilinx_5213 | 1.120x | 0.928x | 1.066x | 1.140x | 1.098x |
| interf_u | 1.283x | 1.260x | 1.189x | 1.130x | 1.063x |

- **Not settled by the tool's test:** it calls all three boards "not resolved", because the
  spread between rounds is larger than the difference.
- **What the rounds say:** the run-ahead was faster in four rounds of five on video (by 4% to
  6%) and on coldfire (by 7% to 14%), slower in round 2 on both (by 4% and 7%), and faster in
  all five on interf_u (by 6% to 28%). With it off the branch is `main` within the spread.
- **It costs processor time:** in round 5, video used 157 s of processor time for 128.47 s
  with the run-ahead and 142 s for 136.73 s on `main`; coldfire 67 s for 37.34 s against 42 s
  for 41.00 s.
- **So:** a gain of about 4% to 6% on video is likely and is not proved; coldfire's is larger
  and as likely. A quiet PC is what would settle it.
