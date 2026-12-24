# Autorouter comparison

HyperRoute 74abc2bc · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50676604600)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 74abc2bc | 8/8 | 2805/2835 | 5 | 0 | 0 | 249.8 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,751.2 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 52.5 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 979 | 0 | 586.4 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-158-g99ea9efb6 | 7/8 | 1377/2835 | 0 | 2,848 | 1 | 1,739.5 | 6255 | 1023 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,719.9 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,779 | 0 | 1,791.1 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 710/2835 | 4 | 0 | 1 | 3,092.0 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 74abc2bc | 21/21 | 3940/4688 | 10 | 0 | 0 | 712.1 | 13440 | 1724 |
| Freerouting | — | 0/21 | No result | — | — | 0 | — | — | — |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 628 | 0 | 3,708.2 | 7174 | 678 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,036 | 1 | 1,470.6 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-158-g99ea9efb6 | 18/21 | 2274/4688 | 1 | 6,901 | 3 | 8,707.5 | 17525 | 2883 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,689.7 | 7058 | 815 |
| tscircuit | 0.0.1192 | 18/21 | 1391/4688 | 5 | 4,355 | 3 | 7,452.8 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 1016/4688 | 10 | 0 | 9 | 14,282.0 | 4348 | 725 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
