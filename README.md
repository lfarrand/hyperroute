# Autorouter comparison

HyperRoute 345e8540 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50526401184)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 345e8540 | 8/8 | 2805/2835 | 5 | 0 | 0 | 224.9 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,798.2 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 55.8 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 974 | 0 | 598.7 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 7/8 | 1377/2835 | 0 | 2,784 | 1 | 1,625.1 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,662.2 | 2980 | 167 |
| tscircuit | 0.0.1183 | 8/8 | 991/2835 | 0 | 1,776 | 0 | 1,795.1 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 679/2835 | 4 | 0 | 1 | — | 2452 | 216 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 345e8540 | 21/21 | 3940/4688 | 10 | 0 | 0 | 955.9 | 13440 | 1724 |
| Freerouting | 2.6.0 | 12/21 | 931/4688 | 8 | 33 | 9 | 12,359.6 | 4167 | 433 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 628 | 0 | 3,658.9 | 7174 | 678 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,052 | 1 | 1,441.1 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.18-436-g9aac81066 | 18/21 | 2268/4688 | 1 | 6,897 | 3 | 7,021.1 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,481.1 | 3742 | 247 |
| tscircuit | 0.0.1183 | 17/21 | 1391/4688 | 5 | 4,385 | 4 | 8,281.1 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 13/21 | 1366/4688 | 10 | 0 | 8 | 14,270.3 | 5598 | 821 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
