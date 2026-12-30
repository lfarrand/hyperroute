# Autorouter comparison

HyperRoute adc69b76 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50847015536)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | adc69b76 | 8/8 | 2805/2835 | 5 | 0 | 0 | 374.8 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,790.4 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 46.2 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 979 | 0 | 473.2 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.4 (dc33d38f9) | 7/8 | 1377/2835 | 0 | 2,588 | 1 | 1,898.3 | 4331 | 871 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,810.4 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,767 | 0 | 1,996.7 | 13274 | 827 |
| TraceMaker | tip v0.13.0-26-g26a6daed | 5/8 | 1092/2835 | 5 | 0 | 2 | 3,929.6 | 4535 | 695 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | adc69b76 | 21/21 | 3940/4688 | 10 | 0 | 0 | 658.8 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,585.6 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1236/4688 | 4 | 617 | 0 | 3,348.4 | 6963 | 672 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,035 | 1 | 1,408.5 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.4 (dc33d38f9) | 20/21 | 3940/4688 | 1 | 8,661 | 5 | 8,527.7 | 24928 | 4812 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,397.4 | 7058 | 815 |
| tscircuit | 0.0.1192 | 17/21 | 1119/4688 | 5 | 2,793 | 4 | 8,362.5 | 13694 | 998 |
| TraceMaker | tip v0.13.0-26-g26a6daed | 14/21 | 1413/4688 | 10 | 0 | 8 | 14,416.9 | 6327 | 837 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
