# Autorouter comparison

HyperRoute 74de85ac · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50721884791)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 74de85ac | 8/8 | 2805/2835 | 5 | 0 | 0 | 224.6 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,792.1 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 47.4 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 984 | 0 | 467.5 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.0-77-g33223de79 | 7/8 | 1377/2835 | 0 | 2,702 | 1 | 1,666.4 | 4940 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,701.4 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,762 | 0 | 1,745.7 | 13274 | 827 |
| TraceMaker | tip v0.13.0 (a094810f) | 5/8 | 710/2835 | 4 | 0 | 1 | — | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 74de85ac | 21/21 | 3940/4688 | 10 | 0 | 0 | 926.6 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,583.5 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 628 | 0 | 3,592.2 | 7174 | 678 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,023 | 1 | 1,401.7 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.0-77-g33223de79 | 20/21 | 3939/4688 | 1 | 8,679 | 1 | 3,927.1 | 20977 | 3984 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 6,165.6 | 7058 | 815 |
| tscircuit | 0.0.1192 | 17/21 | 1391/4688 | 5 | 4,323 | 4 | 8,188.3 | 18336 | 1760 |
| TraceMaker | tip v0.13.0 (a094810f) | 10/21 | 750/4688 | 10 | 0 | 11 | 14,342.8 | 2454 | 282 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
