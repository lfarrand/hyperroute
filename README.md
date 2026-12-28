# Autorouter comparison

HyperRoute da5f5180 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50792976071)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | da5f5180 | 8/8 | 2805/2835 | 5 | 0 | 0 | 275.3 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,794.9 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 56.7 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 987 | 0 | 478.2 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.3-34-g051b77d8d | 7/8 | 1377/2835 | 0 | 2,650 | 1 | 1,767.0 | 4616 | 573 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,807.6 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,755 | 0 | 1,813.8 | 13274 | 827 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 5/8 | 710/2835 | 4 | 0 | 1 | 3,203.9 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | da5f5180 | 21/21 | 3940/4688 | 10 | 0 | 0 | 1,043.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,582.5 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 628 | 0 | 3,603.6 | 7174 | 678 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,037 | 1 | 1,453.2 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.3-34-g051b77d8d | 19/21 | 3116/4688 | 1 | 7,251 | 2 | 6,065.4 | 23855 | 3098 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,131.2 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,820 | 6 | 8,620.7 | 13694 | 998 |
| TraceMaker | tip v0.13.0-5-gc7a909ef | 12/21 | 904/4688 | 10 | 0 | 9 | 14,338.3 | 3449 | 508 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
