# Autorouter comparison

HyperRoute 67175b3e · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50672385950)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 67175b3e | 8/8 | 2805/2835 | 5 | 0 | 0 | 385.6 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,756.4 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 49.5 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 977 | 0 | 582.2 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-134-g15ae4801e | 7/8 | 1377/2835 | 0 | 2,843 | 1 | 1,791.7 | 6255 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,697.0 | 2980 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,763 | 0 | 1,781.8 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 679/2835 | 4 | 0 | 1 | 3,080.5 | 2239 | 216 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 67175b3e | 21/21 | 3940/4688 | 10 | 0 | 0 | 595.2 | 13440 | 1724 |
| Freerouting | 2.6.0 | 12/21 | 931/4688 | 8 | 33 | 9 | 12,421.6 | 4167 | 433 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 3,512.9 | 7179 | 700 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,021 | 1 | 1,514.7 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-134-g15ae4801e | 17/21 | 1730/4688 | 1 | 5,344 | 4 | 9,056.2 | 13590 | 1935 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,417.9 | 3742 | 247 |
| tscircuit | 0.0.1192 | 17/21 | 1391/4688 | 5 | 4,309 | 4 | 8,303.5 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 11/21 | 772/4688 | 10 | 0 | 10 | 14,322.7 | 2484 | 282 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
