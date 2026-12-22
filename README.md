# Autorouter comparison

HyperRoute 85e8a01a · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50629715830)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 85e8a01a | 8/8 | 2805/2835 | 5 | 0 | 0 | 253.9 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,735.5 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 46.8 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 978 | 0 | 601.7 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-8-g3be4f1df7 | 7/8 | 1377/2835 | 0 | 2,783 | 1 | 1,666.2 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,801.7 | 2980 | 167 |
| tscircuit | 0.0.1185 | 8/8 | 991/2835 | 0 | 1,778 | 0 | 1,798.6 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,050.7 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 85e8a01a | 21/21 | 3940/4688 | 10 | 0 | 0 | 632.9 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,776.9 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1239/4688 | 4 | 620 | 0 | 3,421.7 | 7060 | 686 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,039 | 1 | 1,443.9 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-8-g3be4f1df7 | 18/21 | 2268/4688 | 1 | 6,898 | 3 | 7,397.6 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,311.8 | 3742 | 247 |
| tscircuit | 0.0.1185 | 17/21 | 1391/4688 | 5 | 4,327 | 4 | 8,005.7 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 816/4688 | 10 | 0 | 9 | 14,277.4 | 2700 | 297 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
