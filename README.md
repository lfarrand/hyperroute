# Autorouter comparison

HyperRoute 016b98fa · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50648619053)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 016b98fa | 8/8 | 2805/2835 | 5 | 0 | 0 | 323.8 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,622.4 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 59.3 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 978 | 0 | 514.9 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-25-ge79e72458 | 7/8 | 1377/2835 | 0 | 2,788 | 1 | 1,612.6 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,831.1 | 2980 | 167 |
| tscircuit | 0.0.1189 | 8/8 | 991/2835 | 0 | 1,737 | 0 | 1,874.8 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,150.7 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 016b98fa | 21/21 | 3940/4688 | 10 | 0 | 0 | 559.7 | 13440 | 1724 |
| Freerouting | 2.6.0 | 13/21 | 1062/4688 | 8 | 33 | 8 | 12,234.4 | 5227 | 601 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1244/4688 | 4 | 636 | 0 | 3,628.9 | 7231 | 707 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,020 | 1 | 1,514.7 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-25-ge79e72458 | 18/21 | 2268/4688 | 1 | 6,877 | 3 | 7,876.3 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,228.6 | 3742 | 247 |
| tscircuit | 0.0.1189 | 18/21 | 1391/4688 | 5 | 4,354 | 3 | 7,936.3 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 901/4688 | 10 | 0 | 9 | 14,249.4 | 3389 | 477 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
