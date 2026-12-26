# Autorouter comparison

HyperRoute 5e570584 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50711651699)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 5e570584 | 8/8 | 2805/2835 | 5 | 0 | 0 | 327.8 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,748.4 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 59.9 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 974 | 0 | 523.5 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.0-53-gd29658686 | 7/8 | 1377/2835 | 0 | 2,704 | 1 | 1,621.1 | 4870 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,884.4 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,772 | 0 | 1,935.8 | 13274 | 827 |
| TraceMaker | tip v0.13.0 (a094810f) | 5/8 | 710/2835 | 4 | 0 | 1 | 3,231.6 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 5e570584 | 21/21 | 3940/4688 | 10 | 0 | 0 | 670.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,745.2 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 2,935.8 | 7179 | 700 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,057 | 1 | 1,523.0 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.0-53-gd29658686 | 20/21 | 3939/4688 | 1 | 8,632 | 1 | 5,293.4 | 20693 | 3984 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 6,417.9 | 7058 | 815 |
| tscircuit | 0.0.1192 | 17/21 | 1391/4688 | 5 | 4,351 | 4 | 8,017.8 | 18336 | 1760 |
| TraceMaker | tip v0.13.0 (a094810f) | 14/21 | 1793/4688 | 10 | 0 | 7 | 14,293.8 | 7164 | 845 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
