# Autorouter comparison

HyperRoute df0d7090 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50481274141)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | df0d7090 | 8/8 | 2805/2835 | 5 | 0 | 0 | 251.8 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,795.3 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 47.0 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 980 | 0 | 348.2 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 7/8 | 1377/2835 | 0 | 2,794 | 1 | 1,803.7 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,822.3 | 2980 | 167 |
| tscircuit | 0.0.1183 | 8/8 | 991/2835 | 0 | 1,764 | 0 | 1,788.3 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 6/8 | 831/2835 | 4 | 0 | 0 | 3,098.8 | 2790 | 252 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | df0d7090 | 21/21 | 3940/4688 | 10 | 0 | 0 | 668.5 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,611.3 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1239/4688 | 4 | 625 | 0 | 2,947.2 | 7052 | 664 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,052 | 1 | 1,525.5 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 18/21 | 2268/4688 | 1 | 6,888 | 3 | 8,214.2 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,214.0 | 3742 | 247 |
| tscircuit | 0.0.1183 | 17/21 | 1391/4688 | 5 | 4,337 | 4 | 7,973.7 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 11/21 | 880/4688 | 10 | 0 | 10 | 14,285.3 | 3434 | 510 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
