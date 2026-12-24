# Autorouter comparison

HyperRoute 649ec403 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50667098548)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 649ec403 | 8/8 | 2805/2835 | 5 | 0 | 0 | 361.5 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,738.9 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 44.5 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 979 | 0 | 606.4 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-60-g376728baa | 7/8 | 1377/2835 | 0 | 2,826 | 1 | 1,867.9 | 6255 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,829.2 | 2980 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,773 | 0 | 1,772.4 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 679/2835 | 4 | 0 | 1 | 3,158.3 | 2239 | 216 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 649ec403 | 21/21 | 3940/4688 | 10 | 0 | 0 | 690.6 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,590.2 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,140.1 | 6935 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,028 | 1 | 1,439.0 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-60-g376728baa | 17/21 | 1730/4688 | 1 | 5,373 | 4 | 8,997.4 | 13590 | 1935 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,478.4 | 3742 | 247 |
| tscircuit | 0.0.1192 | 17/21 | 1119/4688 | 5 | 2,827 | 4 | 8,345.2 | 13694 | 998 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 1048/4688 | 10 | 0 | 9 | 14,330.9 | 4841 | 607 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
