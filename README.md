# Autorouter comparison

HyperRoute b2a5e611 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50769413435)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | b2a5e611 | 8/8 | 2805/2835 | 5 | 0 | 0 | 196.4 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,745.8 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 54.5 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 975 | 0 | 354.1 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.2-11-gd3fa1a6f0 | 7/8 | 1377/2835 | 0 | 2,725 | 1 | 1,518.2 | 4934 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,857.7 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,749 | 0 | 1,987.0 | 13274 | 827 |
| TraceMaker | tip v0.13.0 (a094810f) | 4/8 | 558/2835 | 4 | 0 | 2 | 3,129.0 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | b2a5e611 | 21/21 | 3940/4688 | 10 | 0 | 0 | 584.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,715.1 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1239/4688 | 4 | 625 | 0 | 3,538.0 | 7052 | 664 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,038 | 1 | 1,508.8 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.2-11-gd3fa1a6f0 | 20/21 | 3939/4688 | 1 | 8,659 | 1 | 5,291.7 | 27600 | 4049 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 8,286.0 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,820 | 6 | 8,645.9 | 13694 | 998 |
| TraceMaker | tip v0.13.0 (a094810f) | 12/21 | 951/4688 | 10 | 0 | 9 | 14,324.5 | 3149 | 359 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
