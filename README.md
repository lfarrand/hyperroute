# Autorouter comparison

HyperRoute 6af34a42 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50690625605)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 6af34a42 | 8/8 | 2805/2835 | 5 | 0 | 0 | 276.7 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,793.2 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 44.3 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 967 | 0 | 409.4 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-265-gfc10aef4f | 7/8 | 1375/2835 | 0 | 3,017 | 1 | 1,992.5 | 5974 | 927 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 2,017.4 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,750 | 0 | 2,027.4 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 710/2835 | 4 | 0 | 1 | — | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 6af34a42 | 21/21 | 3940/4688 | 10 | 0 | 0 | 732.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,581.6 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 616 | 0 | 3,225.3 | 6932 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,023 | 1 | 1,467.1 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-265-gfc10aef4f | 19/21 | 3094/4688 | 1 | 8,112 | 2 | 7,487.2 | 22631 | 3417 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,153.8 | 7058 | 815 |
| tscircuit | 0.0.1192 | 19/21 | 1391/4688 | 5 | 4,337 | 2 | 7,896.1 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 963/4688 | 10 | 0 | 9 | 14,324.6 | 3929 | 404 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
