# Autorouter comparison

HyperRoute f2ce6a21 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50744836666)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | f2ce6a21 | 8/8 | 2805/2835 | 5 | 0 | 0 | 312.0 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,750.8 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 43.7 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 976 | 0 | 474.4 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.1-54-g7f4273ec3 | 7/8 | 1377/2835 | 0 | 2,707 | 1 | 1,525.0 | 4936 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 2,004.7 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,766 | 0 | 2,029.4 | 13274 | 827 |
| TraceMaker | tip v0.13.0 (a094810f) | 5/8 | 710/2835 | 4 | 0 | 1 | 3,250.7 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | f2ce6a21 | 21/21 | 3940/4688 | 10 | 0 | 0 | 672.2 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,743.1 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,228.6 | 6934 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,044 | 1 | 1,440.2 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.1-54-g7f4273ec3 | 20/21 | 3939/4688 | 1 | 8,658 | 1 | 5,180.7 | 28397 | 3985 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,159.2 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,832 | 6 | 8,648.4 | 13694 | 998 |
| TraceMaker | tip v0.13.0 (a094810f) | 14/21 | 1082/4688 | 10 | 0 | 6 | 13,941.3 | 4996 | 751 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
