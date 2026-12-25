# Autorouter comparison

HyperRoute 62f64127 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50699925706)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 62f64127 | 8/8 | 2805/2835 | 5 | 0 | 0 | 274.3 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,751.3 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 56.7 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 975 | 0 | 480.5 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-544-g8d2e3ed6b | 7/8 | 1377/2835 | 0 | 2,586 | 1 | 1,826.5 | 4717 | 634 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,711.2 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,750 | 0 | 1,784.6 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,194.1 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 62f64127 | 21/21 | 3940/4688 | 10 | 0 | 0 | 693.8 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,573.7 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 3,509.4 | 7179 | 700 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,034 | 1 | 1,446.9 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-544-g8d2e3ed6b | 19/21 | 3122/4688 | 4 | 7,713 | 2 | 7,358.9 | 16669 | 3246 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,340.1 | 7058 | 815 |
| tscircuit | 0.0.1192 | 19/21 | 1391/4688 | 5 | 4,304 | 2 | 7,403.2 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 11/21 | 794/4688 | 10 | 0 | 10 | 14,329.3 | 2670 | 297 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
