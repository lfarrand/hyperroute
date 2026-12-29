# Autorouter comparison

HyperRoute 148472de · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50821176390)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 148472de | 8/8 | 2805/2835 | 5 | 0 | 0 | 319.7 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,747.4 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 60.1 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 968 | 0 | 642.8 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.3-145-g6a13f8c98 | 7/8 | 1377/2835 | 0 | 2,594 | 1 | 1,698.5 | 4448 | 639 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,806.7 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,744 | 0 | 1,896.2 | 13274 | 827 |
| TraceMaker | tip v0.13.0-22-gc1eaf307 | 7/8 | 1351/2835 | 4 | 0 | 0 | 3,990.6 | 6166 | 668 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 148472de | 21/21 | 3940/4688 | 10 | 0 | 0 | 595.6 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,660.0 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1231/4688 | 4 | 624 | 0 | 3,020.0 | 6811 | 652 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,066 | 1 | 1,472.5 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.3-145-g6a13f8c98 | 20/21 | 3949/4688 | 4 | 8,703 | 2 | 7,057.7 | 29699 | 4221 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 6,884.1 | 7058 | 815 |
| tscircuit | 0.0.1192 | 19/21 | 1391/4688 | 5 | 4,317 | 2 | 7,331.2 | 18336 | 1760 |
| TraceMaker | tip v0.13.0-22-gc1eaf307 | 13/21 | 1272/4688 | 10 | 0 | 9 | 14,359.6 | 5510 | 615 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
