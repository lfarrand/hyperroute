# Autorouter comparison

HyperRoute 99bebfe2 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50833883202)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 99bebfe2 | 8/8 | 2805/2835 | 5 | 0 | 0 | 225.4 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,750.6 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 45.4 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 981 | 0 | 552.3 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.3-325-g00774b8a8 | 7/8 | 1377/2835 | 0 | 2,583 | 1 | 1,939.7 | 4262 | 846 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,801.7 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,760 | 0 | 1,945.2 | 13274 | 827 |
| TraceMaker | tip v0.13.0-22-gc1eaf307 | 6/8 | 1213/2835 | 5 | 0 | 1 | — | 5067 | 702 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 99bebfe2 | 21/21 | 3940/4688 | 10 | 0 | 0 | 844.9 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,785.2 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 3,067.3 | 7178 | 700 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,025 | 1 | 1,519.3 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.3-325-g00774b8a8 | 21/21 | 4674/4688 | 4 | 10,165 | 1 | 6,986.2 | 31399 | 5521 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,183.6 | 7058 | 815 |
| tscircuit | 0.0.1192 | 18/21 | 1391/4688 | 5 | 4,314 | 3 | 7,274.9 | 18336 | 1760 |
| TraceMaker | tip v0.13.0-22-gc1eaf307 | 14/21 | 1682/4688 | 10 | 0 | 7 | 14,391.6 | 7657 | 1016 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
