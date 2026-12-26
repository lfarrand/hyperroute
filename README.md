# Autorouter comparison

HyperRoute 33e4204d · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50703758278)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 33e4204d | 8/8 | 2805/2835 | 5 | 0 | 0 | 344.1 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,792.9 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 44.2 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 974 | 0 | 584.3 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-608-g0626a377f | 7/8 | 1377/2835 | 0 | 2,572 | 1 | 1,680.2 | 4563 | 629 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,835.2 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,751 | 0 | 1,818.6 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 710/2835 | 4 | 0 | 1 | 3,168.1 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 33e4204d | 21/21 | 3940/4688 | 10 | 0 | 0 | 1,014.0 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,575.8 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 2,870.1 | 6937 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,018 | 1 | 1,456.5 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-608-g0626a377f | 19/21 | 3122/4688 | 4 | 7,423 | 2 | 6,354.8 | 16379 | 3277 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,150.1 | 7058 | 815 |
| tscircuit | 0.0.1192 | 18/21 | 1391/4688 | 5 | 4,351 | 3 | 7,971.1 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 14/21 | 1079/4688 | 10 | 0 | 7 | 14,234.5 | 5086 | 736 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
