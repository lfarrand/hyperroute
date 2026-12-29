# Autorouter comparison

HyperRoute a12e10e3 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50804936833)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | a12e10e3 | 8/8 | 2805/2835 | 5 | 0 | 0 | 216.1 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,748.5 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 52.8 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 975 | 0 | 568.1 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.3-73-g324d2b207 | 7/8 | 1377/2835 | 0 | 2,669 | 1 | 1,756.9 | 4616 | 573 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,688.0 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,763 | 0 | 1,708.2 | 13274 | 827 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 5/8 | 710/2835 | 4 | 0 | 1 | 3,117.8 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | a12e10e3 | 21/21 | 3940/4688 | 10 | 0 | 0 | 713.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 13/21 | 1062/4688 | 8 | 33 | 8 | 12,190.2 | 5227 | 601 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1235/4688 | 4 | 610 | 0 | 2,667.7 | 6920 | 671 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,037 | 1 | 1,439.2 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.3-73-g324d2b207 | 20/21 | 3949/4688 | 4 | 8,711 | 1 | 5,762.5 | 28987 | 3972 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,207.1 | 7058 | 815 |
| tscircuit | 0.0.1192 | 17/21 | 1391/4688 | 5 | 4,324 | 4 | 8,135.7 | 18336 | 1760 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 13/21 | 1169/4688 | 10 | 0 | 7 | 13,848.7 | 5236 | 789 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
