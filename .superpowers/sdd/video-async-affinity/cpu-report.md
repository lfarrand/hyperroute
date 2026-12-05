# Video async affinity · main-thread CPU time

Windows charged 33.81 s more CPU time to the main thread in free round 1 than in free round 6. That accounts for 84.1% of the 40.21 s wall difference. The remaining 6.40 s fell outside charged main-thread CPU time. Both early free runs showed the same broad pattern.

## All six free runs

Wall time starts just before the harness resumes the suspended process and ends when the harness observes its exit. Main CPU is user plus kernel time for its primary thread, from Windows GetThreadTimes. Process CPU sums user and kernel time over all process threads. Other CPU is process CPU minus main CPU. Threads can run at the same time, so their CPU seconds can exceed elapsed seconds.

| Round | Run order | Wall (s) | Main CPU (s) | Wall − main (s) | Main / wall (%) | Process CPU (s) | Other CPU (s) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | free → A → B | 160.13 | 144.72 | 15.41 | 90.38 | 167.13 | 22.41 |
| 2 | B → A → free | 145.62 | 129.69 | 15.93 | 89.06 | 147.25 | 17.56 |
| 3 | A → B → free | 124.02 | 114.75 | 9.27 | 92.53 | 130.89 | 16.14 |
| 4 | free → B → A | 124.50 | 114.47 | 10.03 | 91.94 | 132.11 | 17.64 |
| 5 | B → free → A | 120.65 | 111.42 | 9.23 | 92.35 | 127.22 | 15.80 |
| 6 | A → free → B | 119.91 | 110.91 | 9.01 | 92.49 | 125.67 | 14.77 |

The wall-minus-main column includes time ready to run, time blocked, and any difference between the harness and thread timing boundaries. It cannot isolate a GPU wait or scheduler delay. Other CPU fell by 7.64 s between rounds 1 and 6. Those seconds can overlap main CPU time.

## Matched policy differences

Each row subtracts a pinned run from the free run in the same round, in seconds. Positive values mean the pinned run used less time. A pins only the main thread to logical CPU 4. B uses logical CPU 20 in the other L3 cache group. The harness sampled the full affinity mask on the other threads. The run order used all six policy permutations.

| Round | Pin | Wall | Main CPU | Wall − main | Negotiation | Endgame | Second chance | Cleanup | Remainder |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | A | 18.39 | 16.70 | 1.68 | 11.83 | 0.16 | 4.06 | 2.07 | 0.27 |
| 1 | B | 40.25 | 34.73 | 5.52 | 25.32 | 3.56 | 7.50 | 3.06 | 0.82 |
| 2 | A | 19.43 | 13.58 | 5.85 | 7.04 | 1.95 | 4.39 | 1.20 | 4.84 |
| 2 | B | 25.49 | 19.36 | 6.13 | 9.19 | 2.69 | 6.17 | 2.35 | 5.09 |
| 3 | A | -17.15 | -15.94 | -1.21 | -8.57 | -1.56 | -5.99 | -0.79 | -0.25 |
| 3 | B | -1.09 | 0.22 | -1.30 | -0.35 | -0.60 | -0.51 | 0.43 | -0.06 |
| 4 | A | 4.02 | 3.50 | 0.52 | 2.54 | 0.14 | 0.59 | 0.10 | 0.65 |
| 4 | B | 6.31 | 5.55 | 0.77 | 3.78 | 0.42 | 0.90 | 0.52 | 0.70 |
| 5 | A | -4.60 | -1.70 | -2.90 | -5.76 | 0.29 | 0.63 | 0.12 | 0.12 |
| 5 | B | 2.20 | 2.13 | 0.07 | 1.75 | 0.06 | 0.53 | -0.02 | -0.13 |
| 6 | A | -0.96 | 0.00 | -0.96 | -2.10 | -0.01 | 0.14 | 0.97 | 0.04 |
| 6 | B | 1.77 | 2.06 | -0.29 | -0.22 | 0.32 | 0.61 | 1.04 | 0.02 |

Negotiation sums the 15 negotiation timers. Second chance and cleanup use their named timers. Remainder includes every other named phase and time outside the reported phases. The four phase columns plus remainder account for the wall difference. Main CPU plus wall minus main give a separate account of that same difference. Round 2 free spent 5.36 s outside the named phases.

B finished earlier in five of six pairs. The median paired saving was 4.26 s (range −1.09 to 40.25 s). Main CPU fell in all six, by a median 3.84 s. In round 3, B saved only 0.22 s of main CPU while wall minus main grew by 1.30 s. In round 6, B finished 1.77 s earlier even though negotiation took 0.22 s longer. B reduced negotiation in four rounds and second chance in five.

A finished earlier in three of six pairs. The median paired saving was 1.53 s (range −17.15 to 19.43 s). A reduced negotiation in three rounds and second chance in five. In round 5, its 5.76 s longer negotiation outweighed its shorter endgame, second chance and cleanup. The phase pattern varies with the round and the pin.

## Early and late rounds

Each entry subtracts the mean for rounds 3–6 from the mean for rounds 1–2, in seconds. This split describes the six recorded rounds. It does not establish a warm-up period.

| Policy | Wall | Main CPU | Wall − main | Negotiation | Endgame | Second chance | Cleanup | Remainder |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| free | 30.60 | 24.32 | 6.29 | 16.56 | 3.03 | 6.17 | 2.17 | 2.69 |
| A | 7.02 | 5.64 | 1.38 | 3.65 | 1.69 | 0.78 | 0.63 | 0.27 |
| B | 0.03 | -0.24 | 0.28 | 0.54 | -0.05 | -0.28 | -0.04 | -0.13 |

In free runs, the early mean included 24.32 s more main CPU (79.4% of 30.60 s more wall time). Negotiation accounted for 16.56 s of the wall difference and second chance for 6.17 s. Each early free run exceeded each later free run on both timers. A showed a smaller early excess and had a slow third round. B had similar early and late means, with a slower third round. These six rounds on video support a timing pattern on this board. They leave its cause unresolved.

## Source checks and next measurement

The run index supplies each session path and all CPU measurements. Its harness identifies the primary thread before resume and reads thread and process CPU after exit. I read all 18 sibling video.json files, checked their output paths and verified the session SHA-256 and size. All 18 produced 245,191 bytes with the same digest, 715,031,871 expansions and 37,011 searches. The four phase totals match the saved phase attribution in every report. [Run index](../../../bench/gridless_rt/video_async_pin_repeat_results.json) · [Phase attribution](../../../bench/gridless_rt/video_async_pin_phase_attribution.json)

The CPU counters cover the whole run. The phase counters measure elapsed time. The records cannot assign the extra CPU seconds to negotiation or show which processor ran the free thread. Equal search counts and output do not measure instructions, clock rate, cache misses or GPU overlap.

For the next measurement, timestamp each phase boundary on the same clock as a Windows ETW context-switch and ready-thread trace. Record the main thread ID, logical CPU and cumulative user and kernel time at each boundary. This yields charged CPU, ready delay, blocked time and cache-group moves for each phase. Align GPU submit and completion events if the trace shows blocked time. If charged CPU per expansion changes, compare effective clock, retired instructions and cache misses over the same phases.
