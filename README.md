# Autorouter comparison

HyperRoute ddc12eee · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50814562308)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | ddc12eee | 8/8 | 2805/2835 | 5 | 0 | 0 | 268.1 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,758.2 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 36.5 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 982 | 0 | 329.0 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.3-144-g976bb3fab | 7/8 | 1377/2835 | 0 | 2,602 | 1 | 1,788.0 | 4448 | 639 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,711.3 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,772 | 0 | 2,147.8 | 13274 | 827 |
| TraceMaker | tip v0.13.0-7-geb211641 | 6/8 | 831/2835 | 4 | 0 | 0 | 3,001.9 | 2790 | 252 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | ddc12eee | 21/21 | 3940/4688 | 10 | 0 | 0 | 769.6 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,779.3 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 3,511.1 | 7179 | 700 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,023 | 1 | 1,392.7 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.3-144-g976bb3fab | 20/21 | 3949/4688 | 4 | 8,722 | 2 | 6,902.1 | 29131 | 4221 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,339.8 | 7058 | 815 |
| tscircuit | 0.0.1192 | 15/21 | 1119/4688 | 5 | 2,793 | 6 | 8,657.2 | 13694 | 998 |
| TraceMaker | tip v0.13.0-7-geb211641 | 13/21 | 1063/4688 | 10 | 0 | 7 | 13,567.4 | 4445 | 585 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
