# Autorouter comparison

HyperRoute 78dce034 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50780602537)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 78dce034 | 8/8 | 2805/2835 | 5 | 0 | 0 | 254.3 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,760.9 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 45.4 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 973 | 0 | 564.8 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.2-59-gb39d46841 | 7/8 | 1377/2835 | 0 | 2,715 | 1 | 1,726.3 | 4934 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,942.2 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,746 | 0 | 1,862.7 | 13274 | 827 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 4/8 | 558/2835 | 4 | 0 | 2 | — | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 78dce034 | 21/21 | 3940/4688 | 10 | 0 | 0 | 982.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,731.3 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 3,147.9 | 7178 | 700 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,028 | 1 | 1,440.5 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.2-59-gb39d46841 | 19/21 | 3112/4688 | 1 | 7,171 | 2 | 6,055.3 | 25232 | 3159 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 6,346.6 | 7058 | 815 |
| tscircuit | 0.0.1192 | 18/21 | 1391/4688 | 5 | 4,359 | 3 | 7,935.7 | 18336 | 1760 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 13/21 | 1034/4688 | 10 | 0 | 7 | 13,948.7 | 4787 | 727 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
