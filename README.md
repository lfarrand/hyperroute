# Autorouter comparison

HyperRoute a3279d30 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50731159399)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | a3279d30 | 8/8 | 2805/2835 | 5 | 0 | 0 | 255.8 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,760.0 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 59.6 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 979 | 0 | 475.7 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.0-137-g1576a08f8 | 7/8 | 1377/2835 | 0 | 2,719 | 1 | 1,559.6 | 4940 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,842.9 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,765 | 0 | 2,054.1 | 13274 | 827 |
| TraceMaker | tip v0.13.0 (a094810f) | 5/8 | 710/2835 | 4 | 0 | 1 | — | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | a3279d30 | 21/21 | 3940/4688 | 10 | 0 | 0 | 683.2 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,735.5 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1241/4688 | 4 | 615 | 0 | 3,324.4 | 7154 | 701 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,017 | 1 | 1,398.2 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.0-137-g1576a08f8 | 19/21 | 3112/4688 | 1 | 7,167 | 2 | 6,170.8 | 15558 | 3085 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 8,005.8 | 7058 | 815 |
| tscircuit | 0.0.1192 | 18/21 | 1391/4688 | 5 | 4,321 | 3 | 7,586.3 | 18336 | 1760 |
| TraceMaker | tip v0.13.0 (a094810f) | 12/21 | 1421/4688 | 10 | 0 | 8 | 13,885.7 | 5304 | 591 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
