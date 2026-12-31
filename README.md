# Autorouter comparison

HyperRoute 560e3641 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50857875994)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 560e3641 | 8/8 | 2805/2835 | 5 | 0 | 0 | 339.8 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,806.1 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 60.2 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 985 | 0 | 337.3 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.26.0 (92e908d96) | 7/8 | 1377/2835 | 0 | 2,581 | 1 | 1,692.2 | 4331 | 870 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 2,002.7 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,770 | 0 | 1,801.2 | 13274 | 827 |
| TraceMaker | tip v0.13.0-31-g7829ad77 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,540.0 | 1918 | 207 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 560e3641 | 21/21 | 3940/4688 | 10 | 0 | 0 | 669.7 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,750.2 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1239/4688 | 4 | 614 | 0 | 3,460.0 | 7047 | 688 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,043 | 1 | 1,520.0 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.26.0 (92e908d96) | 21/21 | 4674/4688 | 4 | 10,172 | 1 | 6,654.6 | 32943 | 5555 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,142.8 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,818 | 6 | 8,639.3 | 13694 | 998 |
| TraceMaker | tip v0.13.0-31-g7829ad77 | 14/21 | 1229/4688 | 10 | 0 | 7 | 14,353.2 | 5593 | 659 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
