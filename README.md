# Autorouter comparison

HyperRoute 3d9e25e4 · [Benchmark run](https://github.com/lfarrand/hyperroute/actions/runs/50758839444)

## KiCad demos

8 boards. 40 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 3d9e25e4 | 8/8 | 2805/2835 | 5 | 0 | 0 | 232.0 | 12458 | 1465 |
| Freerouting | 2.6.0 | 6/8 | 832/2835 | 3 | 39 | 2 | 3,500.7 | 3049 | 110 |
| fastroute | tip v0.2.0 (a640c6d) | 2/8 | 179/2835 | 1 | 31 | 0 | 59.7 | 698 | 27 |
| AutoRoute | tip (e4b3e4a) | 8/8 | 2473/2835 | 1 | 971 | 0 | 385.3 | 9174 | 1298 |
| KiCad Routing Tools | tip v0.25.1-72-ga4aa3fd29 | 7/8 | 1377/2835 | 0 | 2,721 | 1 | 1,702.5 | 4936 | 572 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 6/8 | 843/2835 | 6 | 0 | 1 | 1,798.4 | 2957 | 167 |
| tscircuit | 0.0.1192 | 8/8 | 991/2835 | 0 | 1,749 | 0 | 1,883.1 | 13274 | 827 |
| TraceMaker | tip v0.13.0 (a094810f) | 4/8 | 558/2835 | 4 | 0 | 2 | 3,196.0 | 1920 | 209 |

## KiCad Routing Tools corpus

21 boards. 0 off-board connections excluded.

| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute | 3d9e25e4 | 21/21 | 3940/4688 | 10 | 0 | 0 | 989.2 | 13440 | 1724 |
| Freerouting | 2.6.0 | 11/21 | 796/4688 | 8 | 33 | 10 | 12,575.8 | 3016 | 269 |
| fastroute | tip v0.2.0 (a640c6d) | 13/21 | 1242/4688 | 4 | 623 | 0 | 3,506.3 | 7179 | 700 |
| AutoRoute | tip (e4b3e4a) | 20/21 | 2585/4688 | 5 | 2,031 | 1 | 1,510.9 | 11259 | 1857 |
| KiCad Routing Tools | tip v0.25.1-72-ga4aa3fd29 | 20/21 | 3939/4688 | 1 | 8,670 | 1 | 4,755.6 | 28400 | 3985 |
| pcb-routing | tip v0.1.0-219-g53644e5 | 17/21 | 1645/4688 | 11 | 9 | 3 | 8,087.6 | 7058 | 815 |
| tscircuit | 0.0.1192 | 18/21 | 1391/4688 | 5 | 4,333 | 3 | 7,305.7 | 18336 | 1760 |
| TraceMaker | tip v0.13.0 (a094810f) | 12/21 | 1036/4688 | 10 | 0 | 9 | 14,326.4 | 4256 | 568 |

Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.
Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).
Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete.

A timed-out router can still score if it saved usable copper. Tracks and vias count the scored boards only. Times include startup and exclude KiCad export, import and DRC. They do not measure speed on the PC. The run summary lists each board and runner.
