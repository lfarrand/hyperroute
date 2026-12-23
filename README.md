# Autorouter comparison

HyperRoute d6c0b563 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50663548629)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | d6c0b563 | 8/8 | 2805/2835 | 5 | 0 | 0 | 368.1 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,799.0 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 60.2 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 974 | 0 | 573.5 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-60-g376728baa | 7/8 | 1377/2835 | 0 | 2,836 | 1 | 1,652.1 | 6255 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,787.4 | 2980 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,765 | 0 | 1,721.2 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 6/8 | 831/2835 | 4 | 0 | 0 | 3,149.4 | 2790 | 252 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | d6c0b563 | 21/21 | 3940/4688 | 10 | 0 | 0 | 659.9 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,643.2 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1231/4688 | 4 | 624 | 0 | 3,468.7 | 6811 | 652 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,040 | 1 | 1,412.4 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-60-g376728baa | 18/21 | 2274/4688 | 1 | 6,871 | 3 | 8,658.8 | 17525 | 2883 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,491.4 | 3742 | 247 |
| tscircuit | 0.0.1192 | 17/21 | 1391/4688 | 5 | 4,347 | 4 | 8,222.3 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 15/21 | 1810/4688 | 10 | 0 | 6 | 14,270.0 | 6490 | 992 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
