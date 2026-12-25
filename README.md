# Autorouter comparison

HyperRoute e4e9515a · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50693632436)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | e4e9515a | 8/8 | 2805/2835 | 5 | 0 | 0 | 287.6 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,757.7 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 43.1 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 981 | 0 | 611.4 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-365-g8c4207036 | 7/8 | 1376/2835 | 0 | 3,022 | 1 | 1,789.9 | 5833 | 931 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,806.3 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,769 | 0 | 2,106.2 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 710/2835 | 4 | 0 | 1 | 3,249.7 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | e4e9515a | 21/21 | 3940/4688 | 10 | 0 | 0 | 727.9 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,737.8 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 2,641.7 | 6963 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,020 | 1 | 1,379.0 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-365-g8c4207036 | 19/21 | 3056/4688 | 1 | 8,181 | 2 | 8,813.2 | 19582 | 3583 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,047.4 | 7058 | 815 |
| tscircuit | 0.0.1192 | 17/21 | 1391/4688 | 5 | 4,349 | 4 | 8,042.2 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 11/21 | 794/4688 | 10 | 0 | 9 | 13,830.5 | 2671 | 294 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
