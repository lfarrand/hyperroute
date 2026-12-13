| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| pic_programmer | cc3 | 125/125 | 100.0 | 1.32 | 7 | 1680.9 | 0 |
| StickHub | cc3 | 217/226 | 96.0 | 5.91 | 58 | 471.6 | 0 |
| interf_u | cc3 | 192/200 | 96.0 | 14.32 | 95 | 4727.7 | 0 |
| kit-dev-coldfire-xilinx_5213 | cc3 | 510/534 | 95.5 | 86.98 | 263 | 6779.7 | 0 |
| video | cc3 | 1347/1458 | 92.4 | 293.98 | 707 | 27336.7 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| cc3 | 5/5 | 2391/2543 (94.0%) | 402.5 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| pic_programmer | cc3 | 0.46 | 1.32 | 0.04 | 0.79 | 49% |
| StickHub | cc3 | 0.48 | 5.91 | 0.06 | 0.69 | 17% |
| interf_u | cc3 | 0.42 | 14.32 | 0.05 | 0.69 | 8% |
| kit-dev-coldfire-xilinx_5213 | cc3 | 0.79 | 86.98 | 0.12 | 0.92 | 2% |
| video | cc3 | 1.69 | 293.98 | 0.28 | 1.11 | 1% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| pic_programmer | cc3 | 0 | 0 | 7 | 6 | 1.17x | 1680.9 | 1745.7 | 0.96x |
| StickHub | cc3 | 9 | 0 | 58 | 87 |  | 471.6 | 742.7 |  |
| interf_u | cc3 | 8 | 0 | 95 | 84 |  | 4727.7 | 5101.5 |  |
| kit-dev-coldfire-xilinx_5213 | cc3 | 24 | 0 | 263 | 253 |  | 6779.7 | 9412.3 |  |
| video | cc3 | 111 | 0 | 707 | 808 |  | 27336.7 | 35415.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
