# Autorouter comparison

HyperRoute c0e2d031 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50277978540)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | c0e2d031 | 8/8 | 2805/2835 | 5 | 0 | 0 | 214.7 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,792.7 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 48.6 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 978 | 0 | 489.7 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 7/8 | 1377/2835 | 0 | 2,791 | 1 | 1,630.3 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,825.8 | 2980 | 167 |
| tscircuit | 0.0.1183 | 8/8 | 991/2835 | 0 | 1,749 | 0 | 2,030.1 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,239.8 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | c0e2d031 | 21/21 | 3940/4688 | 10 | 0 | 0 | 668.9 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,765.0 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 3,472.1 | 7179 | 700 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,034 | 1 | 1,541.0 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 18/21 | 2268/4688 | 1 | 6,895 | 3 | 8,516.0 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,219.8 | 3742 | 247 |
| tscircuit | 0.0.1183 | 16/21 | 1119/4688 | 5 | 2,830 | 5 | 8,589.7 | 13694 | 998 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 13/21 | 1269/4688 | 10 | 0 | 8 | 14,275.7 | 5387 | 625 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
