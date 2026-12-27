# Autorouter comparison

HyperRoute 023167d1 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50738190900)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 023167d1 | 8/8 | 2805/2835 | 5 | 0 | 0 | 248.5 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,612.4 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 59.0 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 967 | 0 | 461.7 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.1-20-g40daa18c2 | 7/8 | 1377/2835 | 0 | 2,728 | 1 | 1,613.6 | 4936 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,712.8 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,759 | 0 | 1,886.3 | 13274 | 827 |
| TraceMaker | tip v0.13.0 (a094810f) | 4/8 | 558/2835 | 4 | 0 | 2 | — | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 023167d1 | 21/21 | 3940/4688 | 10 | 0 | 0 | 886.1 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,601.3 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 616 | 0 | 3,176.6 | 6932 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,030 | 1 | 1,387.1 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.1-20-g40daa18c2 | 20/21 | 3939/4688 | 1 | 8,659 | 1 | 5,260.5 | 28397 | 3985 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,321.8 | 7058 | 815 |
| tscircuit | 0.0.1192 | 17/21 | 1391/4688 | 5 | 4,339 | 4 | 8,232.0 | 18336 | 1760 |
| TraceMaker | tip v0.13.0 (a094810f) | 13/21 | 1138/4688 | 10 | 0 | 8 | 14,335.4 | 5742 | 959 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
