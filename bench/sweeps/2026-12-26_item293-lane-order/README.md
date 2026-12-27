# Item 293. Expansion limit for bus lane orders

**26 December 2026. PC in use.** This record compares connection counts and A* expansions.
It makes no speed claim. The router used ordinary pages on an AMD Ryzen 9 9950X3D2 under WSL 2.

GCC 13.3.0 used C++20, `-O3`, `-DNDEBUG` and `-ffp-contract=off`.
The base was `8df7a18c029d0bd886575861a9a650a1a0d997fe`. KiCad CLI and pcbnew were at 10.0.9.

## Result

The default order routed 2,712 of 3,009 bus connections. The selected orders routed 2,718.
Both the previous limit and the new limit kept all six extra connections.
The lower trial limit lost all six. KiCad found no new DRC violations in the selected sessions.

Each order applies to all buses on a board. Some buses lose connections when the board gains connections.
Against the default order, eight buses gained 14 connections and seven buses lost eight.
The previous and new limits selected the same sessions.

| Board | Buses | Width | Layers | Default | Lower trial | Previous and new | Selected order | Previous limit | New limit |
|---|---:|---:|---:|---:|---:|---:|---|---:|---:|
| data-center-rdimm-ddr4-tester | 55 | 392 | 12 | 472/472 | 472 | 472 | default | 0 | 0 |
| data-center-rdimm-ddr5-tester | 65 | 404 | 12 | 500/502 | 500 | 500 | default | 981,798,948 | 780,237,127 |
| jetson-agx-thor-baseboard | 78 | 420 | 10 | 323/577 | 323 | 324 | pad-row-position | 188,375,132 | 188,375,132 |
| k410t-devboard | 83 | 591 | 10 | 747/776 | 747 | 748 | outside-in | 1,800,619,938 | 1,531,451,586 |
| lpddr4-test-board | 21 | 162 | 8 | 213/213 | 213 | 213 | default | 0 | 0 |
| polarfire-som | 42 | 362 | 14 | 457/469 | 457 | 461 | middle-out | 710,020,715 | 506,800,000 |

The probe routed all 344 active buses in groups, one group per board.
It kept the board geometry and selected only the bus nets. Each bus had at least two nets with two or more pads on the board.

The width is the sum of these net counts across the active buses.
The router tries each order on the group and selects one session for the group.
The counts in this table apply only to the bus nets. Other nets can change the result on a full board.

The default order completed the DDR4 and LPDDR4 boards in this scope.
The router skips the other orders in this case and reports a limit of zero.
The probe ran all five orders to measure their work.

## Selection of the limit

The previous limit was the larger of 2,000,000 and the total expansions of the default route.
The lower trial used 10,000 expansions per bus net per copper layer.
It stopped each alternative after one or two passes.
For example, the middle-out order on PolarFire routed only 402 connections at that limit.
It routed 461 with 359,735,439 fine expansions in negotiation.

The router uses this rule for at least 162 active bus nets and at least eight copper layers.
These are the smallest values in the six projects. Smaller cases keep the previous limit.

```text
width allowance = 100,000 × total bus width × copper layers
new limit = min(previous limit, max(width allowance, default negotiation expansions))
```

The width allowance uses the next factor of ten above the lower trial.
On PolarFire, the four alternatives used up to 439,772,955 fine expansions in negotiation.
That is less than 100,000 per net per layer. The default order used only 430,875,123.

On the DDR5 tester, the width allowance alone gives 484,800,000.
The reversed order used 745,455,245. The default negotiation count protects this case.
The new limit reduces the allowance on three boards. The measured work can stay the same.

The pass counter excludes coarse searches. The router checks it at the end of each negotiation pass with conflicts.
A pass can exceed the limit. Later phases can also add expansions.
The router selects the result by violations, connections, vias, track length and order index, in that sequence.

## Data and method

[orders.csv](orders.csv) gives the work and result for each run.
[buses.csv](buses.csv) gives the counts for each bus. The common key is `board,threads,order,limit`.
The probe requested 16 threads. The `workers` column gives the actual count.

The session hash is SHA-256. A blank `new_drc` means that KiCad did not check that session.
The CPU verifier checked every session.

The `fine` column gives the fine searches for the route that the router kept.
The `negotiation` column gives the part of that work in negotiation.
Its sum equals `pass_work` for the order. The `previous` column excludes the last pass.
The total `expansions` includes coarse searches and any discarded route after a solder mask conflict.
The router keeps per-net search data only for the retained route.

If a run ended below both limits, the same passes apply to both.
The probe repeated the PolarFire orders with a discarded route at the new limit.
Both repeats gave the same session hashes and expansion counts as the previous limit.
This check includes the work that the per-net profile omits.

## Checks

[polarfire.csv](polarfire.csv) gives the controller results for one thread and 16 threads.
All five orders gave the same expansion counts at both thread counts.
The controller selected the middle-out order each time. The two session hashes agree with the probe.

To repeat this check, use the PolarFire input and the default order with limit zero.
Set `opt.bus_lane_orders = true` before the call to `route_board` in the probe.
Read the attempts from `result.bus_lane_orders`. Compare the SHA-256 hashes of the two session files.

[gate.csv](gate.csv) gives the full board results with the default options and 16 threads.
All 29 boards kept the connection counts and expansion counts from
[pc/0037](../../history/pc/0037_2026-12-23_pr-327-phase-memory-and-attempts-on-demos_92830d5.json)
and [krt-boards/0031](../../history/krt-boards/0031_2026-12-24_item-384-permitted-keepouts-on-krt-boards_ec92aa9.json).
KiCad 10.0.9 counted 6,729 of 7,523 connections and no new DRC violations.

Only [haasoscope_pro_max_test](haasoscope_pro_max_test.json) met both thresholds in this group.
It has 210 active bus nets and ten copper layers.
Two more runs used `--bus-lane-orders` on the full board with 16 threads.
The DSN files differ only in the file name on the first line.
The JSON lists fine expansions for each negotiation pass of the default order and each selected route.

| Limit | Expansions allowed | Selected order | Passes | Connections | Vias | Total expansions for the selected order | New DRC |
|---|---:|---|---:|---:|---:|---:|---:|
| Previous | 2,043,978,323 | reversed | 20 | 345/544 | 196 | 2,363,434,135 | 0 |
| New | 1,340,944,725 | reversed | 19 | 351/544 | 205 | 2,141,157,650 | 0 |

The default order routed 336 connections. The reversed order used 1,247,459,920 fine expansions through pass 18.
Pass 19 increased this count to 1,409,317,905. The new limit stopped negotiation at this point.
The router kept six more connections with nine more vias. The other four orders gave the same results with both limits.

## Procedure

1. Build `kr_core` in Release mode.
2. Run `python3 tools/corpus.py check-large-classes`.
3. Use `tools/kicad_roundtrip.py` with pcbnew to prepare each [large board](../../corpus/large/README.md) without pours.
4. Compile [probe.cpp](probe.cpp) with the same compiler and flags as the router.
5. Supply the options from `project_rules` after the limit.
6. Run the default order with limit zero.
7. Run the other four orders with the limits in [orders.csv](orders.csv).
8. Import each selected session into the stripped board with `import_ses`.
9. Compare the KiCad DRC reports with `new_violations`.

```sh
g++-13 -std=c++20 -O3 -DNDEBUG -ffp-contract=off -Werror -Wshadow \
  -Iinclude -I"$build/generated" bench/sweeps/2026-12-26_item293-lane-order/probe.cpp \
  "$build/libkr_core.a" -pthread -o "$build/probe"
"$build/probe" "$dsn" "$ses" 16 "$order" "$limit" "${rules[@]}"
```

The DDR4 project assigns no net to `40Ohm-se_DQ`. The message about the unused class agrees with the corpus record.
