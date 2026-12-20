# Video async affinity audit

All 18 saved sessions matched the CPU reference byte for byte. Each run made 715,031,871 expansions and 37,011 searches. All 25 phases matched across six runs each of the free, A and B affinity policies.

## Evidence

The [run manifest](../../../bench/gridless_rt/video_async_pin_repeat_results.json) identifies the 18 distinct session paths. For each path, I read the sibling video.json and stderr.log and compared the complete video.ses buffer with the [CPU reference](D:/hr-async-rt-f042771b/video/r1_cpu/video.ses). Each file had 245,191 bytes. Its computed SHA-256 matched the manifest and the reference.

CPU reference SHA-256: `761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`.

Every run routed 1,347 of 1,458 connections and completed 286 of 371 nets. The router verifier dropped zero nets.

## Search work per run

I matched rows by position and phase name. Each row below gives the counts common to all 18 runs. The expansion and search columns sum to the totals in each raw report and its manifest entry.

| Phase | Expansions | Searches | Coarse expansions | Parallel expansions |
|---|---:|---:|---:|---:|
| setup | 0 | 0 | 0 | 0 |
| static build | 0 | 0 | 0 | 0 |
| negotiate 1 | 20,046,706 | 2,346 | 847,643 | 4,088,874 |
| negotiate 2 | 42,140,480 | 2,313 | 851,735 | 8,422,300 |
| negotiate 3 | 39,479,879 | 2,260 | 857,288 | 8,150,241 |
| negotiate 4 | 36,508,062 | 2,198 | 858,173 | 6,859,314 |
| negotiate 5 | 35,563,865 | 2,176 | 856,467 | 7,110,184 |
| negotiate 6 | 33,766,018 | 2,146 | 794,282 | 7,182,597 |
| negotiate 7 | 33,545,236 | 2,094 | 791,590 | 7,925,300 |
| negotiate 8 | 33,093,466 | 2,081 | 823,446 | 8,015,717 |
| negotiate 9 | 32,611,433 | 2,094 | 819,629 | 7,776,301 |
| negotiate 10 | 34,371,433 | 2,043 | 816,980 | 9,900,847 |
| negotiate 11 | 33,287,721 | 2,088 | 833,290 | 8,225,659 |
| negotiate 12 | 33,460,734 | 2,053 | 807,597 | 8,227,526 |
| negotiate 13 | 33,288,825 | 2,104 | 824,785 | 8,556,071 |
| negotiate 14 | 34,923,655 | 2,076 | 840,836 | 10,058,016 |
| negotiate 15 | 34,618,249 | 2,049 | 840,345 | 9,166,813 |
| endgame | 58,963,135 | 1,033 | 14,093,552 | 0 |
| second chance | 93,834,759 | 1,721 | 30,866,000 | 0 |
| repair | 0 | 0 | 0 | 0 |
| cleanup | 51,528,215 | 2,136 | 15,126,807 | 0 |
| cleanup second chance | 0 | 0 | 0 | 0 |
| export | 0 | 0 | 0 | 0 |
| smoothing | 0 | 0 | 0 | 0 |
| verify | 0 | 0 | 0 | 0 |
| **Total** | 715,031,871 | 37,011 | 72,550,445 | 119,665,760 |

Each run recorded 2,619 batches and 3,827 worker-pool tasks. The batch, solo-reroute and speculation counters also matched in each phase.

## Work that varied

- Workers stole 97–107 tasks per run. Phase times and worker busy times varied.
- Each run made 31,841,874 edge-cache lookups. Misses ranged from 1,556,559 to 1,657,628. All other non-time counters in the work object matched.
- All 18 stderr logs contained an rt_async summary. Queued requests ranged from 14,220–18,361, dropped requests from 489–4,630, and late results from 4,716–7,143. Queued plus dropped totaled 18,850 in every run. Each log recorded zero conflicts and zero failures.

The counts establish equal routing search work on this board. The cache, scheduler and async queue did different amounts of work. These files do not measure the timing cost of each difference.
