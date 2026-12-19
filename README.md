# Autorouter comparison

HyperRoute 4ff74d3e · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50317265179)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 4ff74d3e | 8/8 | 2805/2835 | 5 | 0 | 0 | 250.4 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,571.9 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 42.9 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 978 | 0 | 366.5 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 7/8 | 1377/2835 | 0 | 2,777 | 1 | 1,630.5 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,818.9 | 2980 | 167 |
| tscircuit | 0.0.1183 | 8/8 | 991/2835 | 0 | 1,749 | 0 | 1,800.9 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 710/2835 | 4 | 0 | 1 | 3,152.5 | 2471 | 245 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 4ff74d3e | 21/21 | 3940/4688 | 10 | 0 | 0 | 937.0 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,586.2 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,250.6 | 6934 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,041 | 1 | 1,441.9 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 17/21 | 1724/4688 | 1 | 5,330 | 4 | 9,227.5 | 13303 | 1954 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,200.7 | 3742 | 247 |
| tscircuit | 0.0.1183 | 19/21 | 1391/4688 | 5 | 4,351 | 2 | 7,676.5 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 11/21 | 1453/4688 | 10 | 0 | 10 | 14,332.0 | 4772 | 688 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
