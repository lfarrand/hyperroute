# Autorouter comparison

HyperRoute d6bede45 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50827192309)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | d6bede45 | 8/8 | 2805/2835 | 5 | 0 | 0 | 251.6 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,741.2 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 54.8 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 983 | 0 | 375.9 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.3-324-g15d6aee17 | 7/8 | 1377/2835 | 0 | 2,571 | 1 | 1,717.7 | 4262 | 846 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,842.3 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,749 | 0 | 1,807.5 | 13274 | 827 |
| TraceMaker | tip v0.13.0-22-gc1eaf307 | 7/8 | 1365/2835 | 5 | 0 | 0 | 3,919.1 | 5493 | 698 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | d6bede45 | 21/21 | 3940/4688 | 10 | 0 | 0 | 568.6 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,587.4 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,254.8 | 6935 | 672 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,024 | 1 | 1,391.1 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.3-324-g15d6aee17 | 20/21 | 3940/4688 | 1 | 8,647 | 5 | 8,642.2 | 23374 | 4843 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,371.3 | 7058 | 815 |
| tscircuit | 0.0.1192 | 17/21 | 1119/4688 | 5 | 2,812 | 4 | 8,374.8 | 13694 | 998 |
| TraceMaker | tip v0.13.0-22-gc1eaf307 | 12/21 | 1212/4688 | 10 | 0 | 9 | 14,420.5 | 5633 | 760 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
