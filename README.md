# Autorouter comparison

HyperRoute 0ace14e0 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50752265176)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 0ace14e0 | 8/8 | 2805/2835 | 5 | 0 | 0 | 362.1 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,791.5 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 44.1 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 979 | 0 | 571.2 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.1-70-g2a63e475e | 7/8 | 1377/2835 | 0 | 2,704 | 1 | 1,520.3 | 4936 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,742.7 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,765 | 0 | 2,039.5 | 13274 | 827 |
| TraceMaker | tip v0.13.0 (a094810f) | 4/8 | 558/2835 | 4 | 0 | 2 | — | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 0ace14e0 | 21/21 | 3940/4688 | 10 | 0 | 0 | 968.6 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,575.5 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,329.7 | 6935 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,010 | 1 | 1,523.6 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.1-70-g2a63e475e | 19/21 | 3112/4688 | 1 | 7,155 | 2 | 5,893.8 | 23527 | 3085 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 8,030.8 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,804 | 6 | 8,603.6 | 13694 | 998 |
| TraceMaker | tip v0.13.0 (a094810f) | 10/21 | 750/4688 | 10 | 0 | 11 | 14,294.3 | 2454 | 282 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
