# Plan item 33, counts 2 and 3: target-end failures and pin chaining order (2026-11-22)

Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, 126 GB, Windows 11 Pro, PC in use),
Clang `23.1.6` (`-O3 -ffp-contract=off`), KiCad `10.0.8`, commit `f3aa853` (branch `item-33-counts-2-and-3`,
based on `main` `354b529` after plan item 9 merged). All 8 KiCad demos were routed sequentially via
`tools/bench.py --demos --route-timeout 1200` and scored by KiCad's DRC. All counts and routed figures are
deterministic counts (independent of machine or thread count).

## Count 2: failed searches from the target's end (`--count-target-failures`)

For each failed search, a cost-free reverse BFS floods from `marked_goals` inside the same search window
(capped at 100,001 cells; checks static obstacles, hard occupancy, corridors, `forbid`, own vias, and
BFS-tree same-path via spacing). Because the flood visits each node at most once (and checks
non-default-class static disks per cell rather than predecessor `sc_or`/`narrow_seg`, and does not
re-prune cells marked unreachable by item 9's backward heuristic), individual bucket boundaries are a
close reachability estimate; re-running all 8 demos after adding BFS-tree same-path via spacing gave
the exact same counts on every board, and on `coldfire` and `video` even the sum of **all** failed
searches across all buckets is only 0.98% and 2.91%. Buckets are cumulative (`<=1k`, `<=10k`, `<=100k`;
`<=100k` + `>100k` = `failed`). Shares are of each board's total `expansions` (forward + coarse/backward
heuristic).

| board | total expansions | failed searches | failed exp (%) | <=1k (exp %) | <=10k (exp %) | <=100k (exp %) | >100k (exp %) | `.ses` identical |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| ecc83-pp | 51,968 | 0 | 0 (0.00%) | 0 (0.00%) | 0 (0.00%) | 0 (0.00%) | 0 (0.00%) | yes |
| interf_u | 57,178,706 | 519 | 14,981,929 (26.20%) | 97 (1.43%) | 335 (13.83%) | 448 (23.37%) | 71 (2.83%) | yes |
| pic_programmer | 5,311,093 | 4 | 20,394 (0.38%) | 3 (0.36%) | 3 (0.36%) | 4 (0.38%) | 0 (0.00%) | yes |
| StickHub | 6,632,984 | 82 | 297,829 (4.49%) | 9 (0.67%) | 25 (0.98%) | 81 (4.49%) | 1 (0.00%) | yes |
| multichannel_mixer-unrouted | 5,026,043 | 1 | 4,993 (0.10%) | 0 (0.00%) | 0 (0.00%) | 1 (0.10%) | 0 (0.00%) | yes |
| complex_hierarchy | 1,020,459 | 2 | 3,469 (0.34%) | 0 (0.00%) | 1 (0.06%) | 2 (0.34%) | 0 (0.00%) | yes |
| kit-dev-coldfire-xilinx_5213 | 192,474,031 | 751 | 1,895,802 (0.98%) | 122 (0.40%) | 217 (0.54%) | 402 (0.78%) | 349 (0.21%) | yes |
| video | 715,031,871 | 1,240 | 20,804,662 (2.91%) | 334 (1.14%) | 558 (1.69%) | 892 (2.00%) | 348 (0.91%) | yes |

Checks (`verification.json`):
- **8/8 demos** byte-identical `.ses` (skipping the first-line filename), equal `expansions`, and all-zero
  `work.target_failures` when `--count-target-failures` is off.
- **1 vs 4 threads** exact equality of `work.target_failures`, `expansions`, and `.ses` verified on
  `pic_programmer` (4 failed), `StickHub` (385 failed without roundtrip flags), and `interf_u` (519 failed).
- **Verdict: do not build a separate target-end failure probe.** Plan item 9's post-negotiation backward
  A* already cut failed-search expansions on the two large boards from 27.15% to 0.98% (`coldfire`) and
  from 27.19% to 2.91% (`video`), leaving a ceiling of only 0.40% / 1.14% at `<=1k` and 0.78% / 2.00%
  even at `<=100k`. On `interf_u`, 23.37% of its 57.2M expansions (13.36M, ~2.8 s on the PC) are failures
  with `<=100k` target-reachable cells (13.83% at `<=10k`), sitting mostly in `repair`, `second chance`,
  and `cleanup` searches below or near item 9's fine backward trigger; that is too small on the 8-demo
  sum (~1.4% of total expansions) to justify a separate reverse-BFS probe on every search.

## Count 3: pin chaining order (`--pin-order prim|farthest|dsn`)

| board | prim routed | prim exp | farthest routed | farthest exp (vs prim) | dsn routed | dsn exp (vs prim) | new DRC (P/F/D) |
|---|---:|---:|---:|---:|---:|---:|---|
| ecc83-pp | 20/20 | 51,968 | 20/20 | 78,044 (1.50x) | 20/20 | 69,507 (1.34x) | 0/0/0 |
| interf_u | 198/200 | 57,178,706 | 195/200 | 83,385,053 (1.46x) | 197/200 | 44,343,319 (0.78x) | 0/0/0 |
| pic_programmer | 125/125 | 5,311,093 | 125/125 | 6,510,891 (1.23x) | 125/125 | 5,350,826 (1.01x) | 0/0/0 |
| StickHub | 224/226 | 6,632,984 | 220/226 | 19,677,443 (2.97x) | 216/226 | 12,359,727 (1.86x) | 0/0/0 |
| multichannel_mixer-unrouted | 160/200 | 5,026,043 | 160/200 | 8,644,040 (1.72x) | 160/200 | 6,834,579 (1.36x) | 0/0/0 |
| complex_hierarchy | 112/112 | 1,020,459 | 112/112 | 2,253,346 (2.21x) | 112/112 | 1,761,365 (1.73x) | 0/0/0 |
| kit-dev-coldfire-xilinx_5213 | 516/534 | 192,474,031 | 519/534 | 240,541,002 (1.25x) | 514/534 | 273,144,726 (1.42x) | 0/0/0 |
| video | 1347/1458 | 715,031,871 | 1290/1458 | 1,461,052,474 (2.04x) | 1332/1458 | 914,416,740 (1.28x) | 0/0/0 |
| **total** | **2702/2875** | **982,727,155** | **2641/2875** | **1,822,142,293 (1.85x)** | **2676/2875** | **1,258,280,789 (1.28x)** | **0/0/0** |

- **Verdict: keep Prim's nearest-first; do not build another pin order.** Pin chaining order moves total
  expansions by 1.28x (`dsn`) to 1.85x (`farthest`) and routed connections by -26 to -61 (with 0 new DRC
  in every run), confirming Dion's observation that pin order matters strongly — and showing that Prim is
  already the best of the three orders on 7 of 8 boards in expansions and ahead overall in both expansions
  and completion (`video` 1347 vs 1332 / 1290; total 2702 vs 2676 / 2641).

## Files

- `prim_off.json` — default (`--pin-order prim`, `--count-target-failures` off) on all 8 demos
- `count2_on.json` — `--count-target-failures` on all 8 demos
- `pin_farthest.json` — `--pin-order farthest` on all 8 demos
- `pin_dsn.json` — `--pin-order dsn` on all 8 demos
- `verification.json` — `.ses` SHA-256 identity across all 8 demos + 1-vs-4 thread equality checks
