# Autorouter comparison

HyperRoute 56f4e5ee · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50659648629)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 56f4e5ee | 8/8 | 2805/2835 | 5 | 0 | 0 | 247.2 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,791.3 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 61.2 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 983 | 0 | 530.9 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-31-gf7229e759 | 7/8 | 1377/2835 | 0 | 2,779 | 1 | 1,628.3 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,813.7 | 2980 | 167 |
| tscircuit | 0.0.1190 | 8/8 | 991/2835 | 0 | 1,753 | 0 | 2,049.6 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 5/8 | 679/2835 | 4 | 0 | 1 | 3,225.8 | 2452 | 216 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 56f4e5ee | 21/21 | 3940/4688 | 10 | 0 | 0 | 741.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 13/21 | 1062/4688 | 8 | 33 | 8 | 12,343.7 | 5227 | 601 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 3,154.4 | 7179 | 700 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,039 | 1 | 1,466.3 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-31-gf7229e759 | 18/21 | 2268/4688 | 1 | 6,897 | 3 | 7,277.4 | 17221 | 2902 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,251.6 | 3742 | 247 |
| tscircuit | 0.0.1190 | 19/21 | 1391/4688 | 5 | 4,355 | 2 | 7,922.5 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 14/21 | 1873/4688 | 10 | 0 | 7 | 14,294.9 | 7209 | 1171 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
