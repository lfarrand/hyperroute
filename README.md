# Autorouter comparison

HyperRoute 226eb858 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50638569152)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 226eb858 | 8/8 | 2805/2835 | 5 | 0 | 0 | 279.3 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,799.8 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 56.9 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 975 | 0 | 473.2 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-8-g3be4f1df7 | 7/8 | 1377/2835 | 0 | 2,778 | 1 | 1,807.9 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,723.8 | 2980 | 167 |
| tscircuit | 0.0.1186 | 8/8 | 991/2835 | 0 | 1,769 | 0 | 1,742.8 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 679/2835 | 4 | 0 | 1 | 3,197.1 | 2239 | 216 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 226eb858 | 21/21 | 3940/4688 | 10 | 0 | 0 | 605.1 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,576.5 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1235/4688 | 4 | 610 | 0 | 3,123.0 | 6917 | 671 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,033 | 1 | 1,466.5 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-8-g3be4f1df7 | 18/21 | 2268/4688 | 1 | 6,881 | 3 | 7,382.7 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,112.8 | 3742 | 247 |
| tscircuit | 0.0.1186 | 15/21 | 1119/4688 | 5 | 2,791 | 6 | 8,643.5 | 13694 | 998 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 12/21 | 1497/4688 | 10 | 0 | 8 | 13,816.1 | 4988 | 703 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
