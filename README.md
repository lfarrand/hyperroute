# Autorouter comparison

HyperRoute 5db29eb5 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50680799061)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 5db29eb5 | 8/8 | 2805/2835 | 5 | 0 | 0 | 290.1 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,426.5 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 44.4 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 972 | 0 | 562.9 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-203-g93c1a5aad | 7/8 | 1377/2835 | 0 | 2,824 | 1 | 1,892.2 | 6255 | 1023 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,803.8 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,766 | 0 | 1,809.7 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | — | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 5db29eb5 | 21/21 | 3940/4688 | 10 | 0 | 0 | 653.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,755.2 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1244/4688 | 4 | 636 | 0 | 3,579.2 | 7231 | 707 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,008 | 1 | 1,516.7 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-203-g93c1a5aad | 18/21 | 2274/4688 | 1 | 6,911 | 3 | 7,095.3 | 17787 | 2899 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 8,237.1 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,805 | 6 | 8,904.2 | 13694 | 998 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 14/21 | 1214/4688 | 10 | 0 | 6 | 13,917.3 | 5535 | 798 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
