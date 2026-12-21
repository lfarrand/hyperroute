# Autorouter comparison

HyperRoute 0b30036c · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50617231353)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 0b30036c | 8/8 | 2805/2835 | 5 | 0 | 0 | 311.6 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,743.9 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 45.1 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 977 | 0 | 470.8 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-8-g3be4f1df7 | 7/8 | 1377/2835 | 0 | 2,780 | 1 | 1,851.5 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,701.3 | 2980 | 167 |
| tscircuit | 0.0.1183 | 8/8 | 991/2835 | 0 | 1,753 | 0 | 1,727.7 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 710/2835 | 4 | 0 | 1 | 3,103.7 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 0b30036c | 21/21 | 3940/4688 | 10 | 0 | 0 | 737.1 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,743.4 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 615 | 0 | 3,070.6 | 6931 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 1,976 | 1 | 1,442.8 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-8-g3be4f1df7 | 18/21 | 2268/4688 | 1 | 6,890 | 3 | 8,732.5 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,242.4 | 3742 | 247 |
| tscircuit | 0.0.1183 | 15/21 | 1119/4688 | 5 | 2,803 | 6 | 8,597.9 | 13694 | 998 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 1247/4688 | 10 | 0 | 10 | 14,287.8 | 5358 | 622 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
