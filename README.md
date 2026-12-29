# Autorouter comparison

HyperRoute e831e5a4 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50809825965)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | e831e5a4 | 8/8 | 2805/2835 | 5 | 0 | 0 | 327.9 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,744.9 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 35.4 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 973 | 0 | 476.1 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.3-73-g324d2b207 | 7/8 | 1377/2835 | 0 | 2,663 | 1 | 1,564.3 | 4616 | 573 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,853.5 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,784 | 0 | 2,063.4 | 13274 | 827 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 5/8 | 710/2835 | 4 | 0 | 1 | 3,314.4 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | e831e5a4 | 21/21 | 3940/4688 | 10 | 0 | 0 | 716.5 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,742.5 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 2,851.6 | 7179 | 700 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,030 | 1 | 1,440.4 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.3-73-g324d2b207 | 21/21 | 4673/4688 | 4 | 10,198 | 1 | 4,830.0 | 32956 | 4591 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 6,337.0 | 7058 | 815 |
| tscircuit | 0.0.1192 | 18/21 | 1391/4688 | 5 | 4,316 | 3 | 7,933.8 | 18336 | 1760 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 12/21 | 1286/4688 | 10 | 0 | 9 | 14,333.9 | 4855 | 532 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
