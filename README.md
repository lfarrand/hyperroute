# Autorouter comparison

HyperRoute 28e96274 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50621234589)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 28e96274 | 8/8 | 2805/2835 | 5 | 0 | 0 | 313.3 | 12458 | 1465 |
| Freerouting | — | 0/8 | No result | — | — | 0 | — | — | — |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 55.6 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 968 | 0 | 489.7 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.24.19-8-g3be4f1df7 | 7/8 | 1377/2835 | 0 | 2,773 | 1 | 1,623.3 | 6246 | 1023 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 6/8 | 842/2835 | 5 | 0 | 1 | 1,605.2 | 2980 | 167 |
| tscircuit | 0.0.1183 | 8/8 | 991/2835 | 0 | 1,766 | 0 | 1,796.9 | 13274 | 827 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 4/8 | 558/2835 | 4 | 0 | 2 | 3,229.4 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 28e96274 | 21/21 | 3940/4688 | 10 | 0 | 0 | 668.3 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,781.4 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 616 | 0 | 3,145.2 | 6931 | 672 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,035 | 1 | 1,513.9 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.24.19-8-g3be4f1df7 | 17/21 | 1724/4688 | 1 | 5,336 | 4 | 9,025.3 | 13303 | 1954 |
| pcb-routing | tip v0.1.0-74-g21650e7 | 13/21 | 1090/4688 | 8 | 0 | 7 | 9,342.0 | 3742 | 247 |
| tscircuit | 0.0.1183 | 17/21 | 1391/4688 | 5 | 4,342 | 4 | 8,207.1 | 18336 | 1760 |
| TraceMaker | tip v0.12.1-124-gc9644392 | 13/21 | 1069/4688 | 10 | 0 | 8 | 14,318.3 | 4643 | 606 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
