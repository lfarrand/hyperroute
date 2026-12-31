# Autorouter comparison

HyperRoute 2cbd4fd4 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50852922166)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 2cbd4fd4 | 8/8 | 2805/2835 | 5 | 0 | 0 | 356.1 | 12458 | 1465 |
| Freerouting | 2.6.0 | 5/8 | 683/2835 | 3 | 39 | 3 | 3,762.0 | 2413 | 89 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 46.3 | 698 | 27 |
| AutoRoute | tip (95b84c9) | 8/8 | 2473/2835 | 1 | 978 | 0 | 486.3 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.4 (dc33d38f9) | 7/8 | 1377/2835 | 0 | 2,579 | 1 | 1,975.8 | 4331 | 871 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,722.1 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,753 | 0 | 1,752.3 | 13274 | 827 |
| TraceMaker | tip v0.13.0-31-g7829ad77 | 5/8 | 679/2835 | 4 | 0 | 1 | — | 2450 | 214 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 2cbd4fd4 | 21/21 | 3940/4688 | 10 | 0 | 0 | 760.2 | 13440 | 1724 |
| Freerouting | 2.6.0 | 13/21 | 1062/4688 | 8 | 33 | 8 | 12,144.5 | 5227 | 601 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 2,771.4 | 7179 | 700 |
| AutoRoute | tip (95b84c9) | 20/21 | 2585/4688 | 5 | 2,031 | 1 | 1,391.2 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.4 (dc33d38f9) | 21/21 | 4674/4688 | 4 | 10,182 | 1 | 6,888.4 | 32938 | 5553 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 7,166.2 | 7058 | 815 |
| tscircuit | 0.0.1192 | 18/21 | 1391/4688 | 5 | 4,323 | 3 | 7,777.7 | 18336 | 1760 |
| TraceMaker | tip v0.13.0-31-g7829ad77 | 14/21 | 1577/4688 | 10 | 0 | 7 | 14,416.8 | 6868 | 836 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
