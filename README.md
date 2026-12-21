# Autorouter comparison

HyperRoute 6352f8ea · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50612373847)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 6352f8ea | 8/8 | 2805/2835 | 5 | 0 | 0 | 330.8 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,743.4 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 58.8 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 978 | 0 | 480.7 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-4-g70777a3a1 | 7/8 | 1377/2835 | 0 | 2,779 | 1 | 1,625.8 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,723.7 | 2980 | 167 |
| tscircuit | 0.0.1183 | 8/8 | 991/2835 | 0 | 1,766 | 0 | 1,641.8 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 679/2835 | 4 | 0 | 1 | 3,237.8 | 2239 | 216 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 6352f8ea | 21/21 | 3940/4688 | 10 | 0 | 0 | 724.6 | 13440 | 1724 |
| Freerouting | 2.6.0 | 13/21 | 1062/4688 | 8 | 33 | 8 | 12,455.8 | 5227 | 601 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 2,696.8 | 7179 | 700 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,041 | 1 | 1,424.7 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-4-g70777a3a1 | 18/21 | 2268/4688 | 1 | 6,882 | 3 | 7,353.7 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,240.9 | 3742 | 247 |
| tscircuit | 0.0.1183 | 19/21 | 1391/4688 | 5 | 4,340 | 2 | 7,726.7 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 926/4688 | 10 | 0 | 8 | 13,847.7 | 3708 | 515 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
