# Autorouter comparison

HyperRoute fbc23032 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50674404349)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | fbc23032 | 8/8 | 2805/2835 | 5 | 0 | 0 | 223.9 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,564.1 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 44.0 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 974 | 0 | 393.7 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-158-g99ea9efb6 | 7/8 | 1377/2835 | 0 | 2,840 | 1 | 1,648.9 | 6255 | 1023 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,808.1 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,736 | 0 | 2,057.0 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,210.8 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | fbc23032 | 21/21 | 3940/4688 | 10 | 0 | 0 | 877.0 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,589.5 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1244/4688 | 4 | 636 | 0 | 3,644.8 | 7231 | 707 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,041 | 1 | 1,531.0 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-158-g99ea9efb6 | 18/21 | 2274/4688 | 1 | 6,893 | 3 | 7,264.3 | 17525 | 2883 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,984.4 | 7058 | 815 |
| tscircuit | 0.0.1192 | 19/21 | 1391/4688 | 5 | 4,331 | 2 | 7,369.3 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 15/21 | 1210/4688 | 10 | 0 | 5 | 13,866.4 | 5989 | 979 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
