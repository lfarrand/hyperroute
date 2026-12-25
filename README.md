# Autorouter comparison

HyperRoute e4cf9f91 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50696231170)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | e4cf9f91 | 8/8 | 2805/2835 | 5 | 0 | 0 | 349.1 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,579.8 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 31.6 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 975 | 0 | 329.8 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-419-g14bb8c906 | 7/8 | 1377/2835 | 0 | 2,719 | 1 | 1,673.7 | 4857 | 664 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 2,004.9 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,778 | 0 | 1,790.3 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,220.8 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | e4cf9f91 | 21/21 | 3940/4688 | 10 | 0 | 0 | 860.5 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,725.6 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1246/4688 | 4 | 649 | 0 | 3,710.3 | 7283 | 714 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,034 | 1 | 1,492.1 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-419-g14bb8c906 | 19/21 | 3122/4688 | 4 | 7,786 | 2 | 6,881.2 | 16908 | 3229 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,087.8 | 7058 | 815 |
| tscircuit | 0.0.1192 | 19/21 | 1391/4688 | 5 | 4,317 | 2 | 7,899.9 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 11/21 | 919/4688 | 10 | 0 | 9 | 13,919.2 | 3714 | 386 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
