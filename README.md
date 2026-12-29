# Autorouter comparison

HyperRoute b63f69ec · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50798306696)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | b63f69ec | 8/8 | 2805/2835 | 5 | 0 | 0 | 265.3 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,751.6 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 45.6 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 980 | 0 | 475.4 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.3-72-g68d4d00c4 | 7/8 | 1377/2835 | 0 | 2,644 | 1 | 1,703.6 | 4616 | 573 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,894.0 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,748 | 0 | 2,024.5 | 13274 | 827 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 5/8 | 710/2835 | 4 | 0 | 1 | 3,129.0 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | b63f69ec | 21/21 | 3940/4688 | 10 | 0 | 0 | 950.4 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,739.2 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,279.0 | 6934 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,033 | 1 | 1,471.3 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.3-72-g68d4d00c4 | 21/21 | 4673/4688 | 4 | 10,216 | 1 | 4,599.1 | 32956 | 4591 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 8,141.2 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,827 | 6 | 8,595.1 | 13694 | 998 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 12/21 | 1393/4688 | 10 | 0 | 9 | 14,326.7 | 5953 | 750 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
