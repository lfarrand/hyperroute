# Autorouter comparison

HyperRoute 91318be6 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50871948437)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 91318be6 | 8/8 | 2805/2835 | 5 | 0 | 0 | 269.7 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,552.9 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 47.8 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 979 | 0 | 569.4 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.26.0 (92e908d96) | 7/8 | 1377/2835 | 0 | 2,597 | 1 | 1,904.9 | 4331 | 870 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,836.5 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,753 | 0 | 1,807.5 | 13274 | 827 |
| TraceMaker | tip v0.13.0-33-g22b9eeea | 4/8 | 558/2835 | 4 | 0 | 2 | 3,430.1 | 1918 | 207 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 91318be6 | 21/21 | 3940/4688 | 10 | 0 | 0 | 1,018.5 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,616.8 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,280.6 | 6935 | 672 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 1,999 | 1 | 1,442.1 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.26.0 (92e908d96) | 21/21 | 4674/4688 | 4 | 10,168 | 1 | 5,849.3 | 32943 | 5555 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 6,413.5 | 7058 | 815 |
| tscircuit | 0.0.1192 | 17/21 | 1255/4688 | 5 | 3,586 | 4 | 8,356.3 | 16015 | 1379 |
| TraceMaker | tip v0.13.0-33-g22b9eeea | 14/21 | 1743/4688 | 10 | 0 | 7 | 14,363.5 | 7786 | 1156 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
