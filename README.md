# Autorouter comparison

HyperRoute 732923fc · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50670007848)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 732923fc | 8/8 | 2805/2835 | 5 | 0 | 0 | 249.9 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,745.9 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 44.1 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 980 | 0 | 493.9 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-67-gf3079ec35 | 7/8 | 1377/2835 | 0 | 2,835 | 1 | 1,661.6 | 6255 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,625.6 | 2980 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,757 | 0 | 1,778.3 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,112.2 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 732923fc | 21/21 | 3940/4688 | 10 | 0 | 0 | 845.1 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,602.4 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,140.2 | 6935 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,043 | 1 | 1,518.2 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-67-gf3079ec35 | 18/21 | 2274/4688 | 1 | 6,895 | 3 | 7,270.2 | 17525 | 2883 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,213.9 | 3742 | 247 |
| tscircuit | 0.0.1192 | 16/21 | 1119/4688 | 5 | 2,796 | 5 | 8,582.8 | 13694 | 998 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 10/21 | 750/4688 | 10 | 0 | 10 | 13,890.8 | 2455 | 279 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
