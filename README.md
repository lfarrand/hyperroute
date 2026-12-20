# Autorouter comparison

HyperRoute 6e7fa7df · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50597653730)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 6e7fa7df | 8/8 | 2805/2835 | 5 | 0 | 0 | 281.5 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,791.9 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 43.1 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 976 | 0 | 473.7 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 7/8 | 1377/2835 | 0 | 2,781 | 1 | 1,625.5 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,590.8 | 2980 | 167 |
| tscircuit | 0.0.1183 | 8/8 | 991/2835 | 0 | 1,745 | 0 | 1,797.2 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,092.8 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 6e7fa7df | 21/21 | 3940/4688 | 10 | 0 | 0 | 675.1 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,575.6 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 2,797.2 | 6934 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,020 | 1 | 1,457.9 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 18/21 | 2268/4688 | 1 | 6,892 | 3 | 8,240.1 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,461.3 | 3742 | 247 |
| tscircuit | 0.0.1183 | 18/21 | 1391/4688 | 5 | 4,328 | 3 | 7,962.7 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 816/4688 | 10 | 0 | 8 | 13,874.5 | 2704 | 294 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
