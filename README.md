# Autorouter comparison

HyperRoute e59f0390 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50603881492)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | e59f0390 | 8/8 | 2805/2835 | 5 | 0 | 0 | 342.0 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,451.6 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 56.3 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 981 | 0 | 462.4 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19 (c630261d5) | 7/8 | 1377/2835 | 0 | 2,799 | 1 | 1,791.1 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,579.8 | 2980 | 167 |
| tscircuit | 0.0.1183 | 8/8 | 991/2835 | 0 | 1,761 | 0 | 1,803.1 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 6/8 | 831/2835 | 4 | 0 | 0 | — | 3003 | 252 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | e59f0390 | 21/21 | 3940/4688 | 10 | 0 | 0 | 672.2 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,581.4 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,148.5 | 6935 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,036 | 1 | 1,498.5 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19 (c630261d5) | 18/21 | 2268/4688 | 1 | 6,890 | 3 | 8,670.7 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,458.5 | 3742 | 247 |
| tscircuit | 0.0.1183 | 15/21 | 1119/4688 | 5 | 2,817 | 6 | 8,582.2 | 13694 | 998 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 11/21 | 794/4688 | 10 | 0 | 10 | 14,333.3 | 2670 | 297 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
