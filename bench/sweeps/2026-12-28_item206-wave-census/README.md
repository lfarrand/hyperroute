# Item 206. Negotiation waves on the six public large boards

On 29 December 2026, the CPU router made **608 waves** in 140 negotiation passes.
Of the 608 waves, 145 had one net. In 27 of the 463 multi-net waves, one net
took more than half the expansions. Ten of these leading nets made one search.
The other 17 made two or more searches. All 27 cases were on Jetson and LPDDR4.

**Item 206 stays open.** The host was `ub-1` (in use). These are counts only.
Exclusive StudyPC phase times and Lee's four private boards remain open.
There is no speed claim or KiCad DRC result here.

## Counts

[results.json](results.json) gives the waves in pass order and the 100 most
expensive fine searches that the router reported for each board. All six runs
finished without a time limit. Each returned exit code 2 with open connections.
The connection counts are the router's counts for the exported inputs.

| Board | Workers | Routed | All searches | Negotiation searches | Negotiation expansions | Waves | Single-net waves |
|---|---:|---:|---:|---:|---:|---:|---:|
| jetson-agx-thor-baseboard | 8 | 2784/3527 | 76892 | 56615 | 979394220 | 82 | 45 (54.9%) |
| kintex-410t-devboard | 9 | 3127/3250 | 95601 | 80737 | 4012658821 | 77 | 0 (0.0%) |
| lpddr4-test-board | 14 | 1328/1331 | 34273 | 27978 | 240635980 | 113 | 60 (53.1%) |
| polarfire-som | 16 | 1607/1677 | 104705 | 85830 | 3001070528 | 154 | 0 (0.0%) |
| rdimm-ddr4-tester | 9 | 2206/2243 | 65505 | 54372 | 2044131636 | 105 | 40 (38.1%) |
| rdimm-ddr5-tester | 8 | 2492/2558 | 72137 | 60696 | 2245821166 | 77 | 0 (0.0%) |

PolarFire made two attempts because two nets reached the same mask aperture.
It kept the second attempt (1607 connections instead of 1555). Each attempt
made 20 passes and 77 waves. Both count toward the work. The JSON marks the
first attempt as discarded. A second run of this board gave the same session
SHA-256, total searches, total expansions and per-wave counts for the retained
attempt. The first observer had omitted the discarded phases. The table and
JSON use the complete second run once. The top-search list covers the retained
attempt on this board.

## What can keep a worker busy

One worker routes a net. In a single-net wave, the others have no net to start.
Single-net waves used 10.25% of negotiation expansions on Jetson, 12.56% on
LPDDR4 and 2.49% on the DDR4 tester. The other boards had none. No pass had
a serial retry after a clipped batch.

In each multi-net wave, the leading net is the net with the most expansions.
The first net in wave order wins a tie. The two majority columns count waves
where this net took more than half the expansions, split by its search count.
An equal share is the wave's expansions divided by the worker count above.
The last column divides the sum of the leading nets' expansions by the sum of
all multi-net wave expansions.

| Board | Multi-net waves | Majority with one search | Majority with several searches | Above equal share | Above twice equal share | Leading share |
|---|---:|---:|---:|---:|---:|---:|
| jetson-agx-thor-baseboard | 37 | 0 | 6 | 23 | 13 | 12.2% |
| kintex-410t-devboard | 77 | 0 | 0 | 7 | 0 | 5.7% |
| lpddr4-test-board | 53 | 10 | 11 | 53 | 48 | 26.6% |
| polarfire-som | 154 | 0 | 0 | 120 | 44 | 9.8% |
| rdimm-ddr4-tester | 65 | 0 | 0 | 37 | 18 | 7.2% |
| rdimm-ddr5-tester | 77 | 0 | 0 | 29 | 0 | 8.4% |

LPDDR4 has the clearest imbalance. Even with perfect scheduling, one worker
must do more than twice an equal share in 48 of its 53 multi-net waves.
Kintex and the DDR5 tester have no such wave. Several searches on one net
can include one costly search. Counts alone cannot identify the busiest
worker by time, show how long workers waited between waves, or separate
scheduling delays from the cost of an expansion.

## Distribution of nets per wave

Each entry gives the number of nets. An optional `x N` gives the number of
waves of that size. A size without a multiplier occurred once.

- **jetson-agx-thor-baseboard** 1 x 45, 2 x 3, 3 x 2, 4, 5, 6 x 2, 7, 8, 10, 11, 18, 19, 21, 22, 32 x 2, 36, 41, 43, 45, 47, 52, 57, 59, 67, 75, 79, 84, 85, 109, 114, 117, 125, 917.
- **kintex-410t-devboard** 32, 36, 41 x 2, 42 x 3, 43 x 3, 44, 46, 47, 48 x 3, 49, 50, 51 x 2, 52, 54, 55, 56 x 2, 57, 59 x 2, 60, 61 x 2, 64, 65, 66, 67 x 4, 68, 70 x 3, 72, 78, 79, 80, 81, 85, 86, 87, 92, 95, 101 x 3, 104, 106, 107, 115, 120 x 2, 122, 125, 129, 136, 138 x 2, 140, 142, 146, 167 x 3, 180, 193, 202, 902.
- **lpddr4-test-board** 1 x 60, 2 x 4, 3 x 9, 4 x 3, 5 x 4, 6 x 4, 7 x 3, 8, 9 x 2, 11, 15 x 2, 16, 18, 21, 23 x 2, 24, 26, 35, 36, 41, 42, 45 x 2, 50, 51, 55, 62, 67, 73, 325.
- **polarfire-som** 31 x 6, 36 x 2, 37 x 4, 38 x 10, 39 x 4, 40 x 4, 41 x 6, 42 x 4, 43 x 12, 45 x 8, 46 x 2, 47 x 2, 48 x 4, 49 x 2, 50 x 6, 52 x 2, 53 x 2, 54 x 2, 56 x 6, 57 x 2, 59 x 4, 60 x 2, 61 x 2, 64 x 2, 66 x 2, 67 x 4, 68 x 2, 71 x 2, 75 x 2, 78 x 2, 80 x 2, 81 x 2, 82 x 2, 84 x 2, 85 x 2, 92 x 2, 93 x 2, 94 x 4, 98 x 2, 100 x 4, 102 x 2, 105 x 4, 108 x 2, 114 x 2, 120 x 2, 127 x 2, 481 x 2.
- **rdimm-ddr4-tester** 1 x 40, 3, 4, 5 x 3, 6 x 2, 7 x 2, 8 x 7, 9, 10, 11 x 4, 12 x 2, 13 x 2, 14 x 2, 16 x 3, 17 x 2, 18, 19, 21, 22, 27, 30, 33, 36 x 2, 38, 40, 57, 59 x 2, 62, 79, 82, 84, 90, 98, 101, 106 x 2, 118, 119, 120, 121, 122 x 2, 132, 142, 617.
- **rdimm-ddr5-tester** 10, 15 x 4, 17 x 3, 18, 19 x 4, 20 x 4, 21 x 2, 22 x 8, 23 x 5, 24 x 2, 25 x 3, 26 x 3, 27, 28, 29 x 2, 30 x 2, 31, 32, 35, 36, 37, 39, 40, 41, 42, 43, 49, 55, 60, 63, 75 x 2, 77 x 2, 88, 90, 106, 107, 110, 114, 115, 122, 124, 135, 142 x 2, 657.

## Method and checks

- Source commit `1b953e6ef838cab1921e2807dbd4d1bed1fb5487`. GCC 15.2.0,
  Release, `-O3 -Werror -ffp-contract=off`, native GPU off. The two Linux
  build hosts used identical core compile commands. Only `ub-1` ran boards.
- Prepare the [large corpus](../../corpus/large/README.md) with the Python of
  KiCad 10.0.9 on Windows, `corpus.bench_input` and `kicad_roundtrip.prepare`.
  Check the DSN host version. Use `project_rules` for each board. The JSON
  includes the canonical DSN SHA-256 and rule arguments. The DDR4 warning
  about `40Ohm-se_DQ` is expected. No net uses that class.
- Route one board at a time with default routing options, ordinary pages
  and `--threads 16 --profile-nets --profile-searches 100`. Keep the default
  scratch budget. It limits the worker count. Use the board directory name
  as the session stem. The session hash covers the exact output bytes.
- A separate GNU linker wrapper around `kr::route_board` read the returned
  `PhaseProfile::waves` before the CLI wrote its report. The CLI does not
  emit this field yet. Include all negotiation phases in run order, including
  discarded attempts. One pool dispatch is one wave. Use the board net index
  for `lead_net`. Sum search and expansion counts over the slots in each wave.
  Keep serial retries separate. The exact leading share is `lead_expansions`
  divided by `expansions` when the denominator is positive.
- Check each pass for unique net indices. Compare its net count, searches,
  expansions, coarse expansions and retries with the phase report. All 140
  passes agreed. Search totals include coarse corridor searches. The
  `top_searches` entries give fine expansions and window cells per layer.
- Unit tests compare 1, 4 and 16 threads, with a fixture that uses 16 workers.
  They check each slot, session bytes and expansion totals with profiling
  off and on. The public boards ran at one requested thread count each.

The full [item 206](../../../docs/PLAN.md) study still needs the ten-board
StudyPC and Mac records, individual search windows beyond the top 100,
phase and cache-miss times, CPU and native GPU builds, and the three largest
phases and worker-time analysis for each board.
