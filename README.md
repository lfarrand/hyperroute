# Autorouter comparison

HyperRoute 2807a63d · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50688484537)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 2807a63d | 8/8 | 2805/2835 | 5 | 0 | 0 | 369.4 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,744.4 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 37.3 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 971 | 0 | 572.9 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-265-gfc10aef4f | 7/8 | 1375/2835 | 0 | 3,017 | 1 | 2,232.6 | 5974 | 927 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 2,000.1 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,775 | 0 | 1,557.3 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 679/2835 | 4 | 0 | 1 | 3,164.1 | 2239 | 216 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 2807a63d | 21/21 | 3940/4688 | 10 | 0 | 0 | 966.5 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,737.8 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1241/4688 | 4 | 615 | 0 | 3,293.7 | 7154 | 701 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,020 | 1 | 1,527.3 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-265-gfc10aef4f | 18/21 | 2283/4688 | 1 | 6,878 | 3 | 8,653.6 | 18133 | 2830 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,027.4 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,808 | 6 | 8,634.2 | 13694 | 998 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 1497/4688 | 10 | 0 | 10 | 14,330.9 | 4987 | 706 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
