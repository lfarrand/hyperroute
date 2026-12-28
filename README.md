# Autorouter comparison

HyperRoute 1e7e7b93 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50764054974)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 1e7e7b93 | 8/8 | 2805/2835 | 5 | 0 | 0 | 317.1 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,797.9 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 70.3 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 980 | 0 | 471.8 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.2 (c2cd38ec5) | 7/8 | 1377/2835 | 0 | 2,701 | 1 | 1,636.8 | 4934 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,747.6 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,767 | 0 | 1,893.3 | 13274 | 827 |
| TraceMaker | tip v0.13.0 (a094810f) | 6/8 | 831/2835 | 4 | 0 | 0 | 3,161.5 | 2790 | 252 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 1e7e7b93 | 21/21 | 3940/4688 | 10 | 0 | 0 | 673.6 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,592.4 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,273.5 | 6934 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,048 | 1 | 1,445.4 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.2 (c2cd38ec5) | 19/21 | 3112/4688 | 1 | 7,137 | 2 | 6,057.2 | 23780 | 3159 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 8,355.4 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,819 | 6 | 8,627.0 | 13694 | 998 |
| TraceMaker | tip v0.13.0 (a094810f) | 13/21 | 1034/4688 | 10 | 0 | 8 | 14,289.7 | 4498 | 776 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
