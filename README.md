# Autorouter comparison

HyperRoute 8b14cbc8 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50864865799)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 8b14cbc8 | 8/8 | 2805/2835 | 5 | 0 | 0 | 288.4 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,576.5 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 53.3 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 979 | 0 | 614.9 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.26.0 (92e908d96) | 7/8 | 1377/2835 | 0 | 2,596 | 1 | 1,893.7 | 4331 | 870 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,917.7 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,754 | 0 | 1,805.1 | 13274 | 827 |
| TraceMaker | tip v0.13.0-31-g7829ad77 | 6/8 | 831/2835 | 4 | 0 | 0 | — | 2975 | 246 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 8b14cbc8 | 21/21 | 3940/4688 | 10 | 0 | 0 | 642.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,737.8 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 3,496.1 | 7179 | 700 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,029 | 1 | 1,378.7 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.26.0 (92e908d96) | 21/21 | 4674/4688 | 4 | 10,174 | 1 | 6,777.4 | 32943 | 5555 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,235.3 | 7058 | 815 |
| tscircuit | 0.0.1192 | 17/21 | 1391/4688 | 5 | 4,351 | 4 | 8,205.9 | 18336 | 1760 |
| TraceMaker | tip v0.13.0-31-g7829ad77 | 12/21 | 1475/4688 | 10 | 0 | 9 | 14,417.6 | 4855 | 689 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
