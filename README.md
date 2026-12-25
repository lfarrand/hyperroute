# Autorouter comparison

HyperRoute 5b77f97a · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50685361383)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 5b77f97a | 8/8 | 2805/2835 | 5 | 0 | 0 | 328.4 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,491.9 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 35.7 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 976 | 0 | 467.5 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-243-ga3bf1e627 | 7/8 | 1375/2835 | 0 | 3,122 | 1 | 2,359.0 | 6632 | 1053 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 2,027.3 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,766 | 0 | 1,710.0 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 710/2835 | 4 | 0 | 1 | — | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 5b77f97a | 21/21 | 3940/4688 | 10 | 0 | 0 | 933.5 | 13440 | 1724 |
| Freerouting | 2.6.0 | 13/21 | 1062/4688 | 8 | 33 | 8 | 12,271.3 | 5227 | 601 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 615 | 0 | 3,113.6 | 6932 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,045 | 1 | 1,504.5 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-243-ga3bf1e627 | 18/21 | 2283/4688 | 1 | 6,978 | 3 | 7,202.7 | 18171 | 2887 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,191.4 | 7058 | 815 |
| tscircuit | 0.0.1192 | 16/21 | 1119/4688 | 5 | 2,795 | 5 | 8,597.9 | 13694 | 998 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 923/4688 | 10 | 0 | 10 | 14,332.4 | 3993 | 521 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
