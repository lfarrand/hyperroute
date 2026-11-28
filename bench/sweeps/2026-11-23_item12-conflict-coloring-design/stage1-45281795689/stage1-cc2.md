| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| pic_programmer | cc2 | 125/125 | 100.0 | 1.18 | 7 | 1690.1 | 0 |
| StickHub | cc2 | 218/226 | 96.5 | 6.37 | 73 | 510.4 | 0 |
| interf_u | cc2 | 189/200 | 94.5 | 13.35 | 88 | 4912.2 | 0 |
| kit-dev-coldfire-xilinx_5213 | cc2 | 507/534 | 94.9 | 60.60 | 246 | 6693.6 | 0 |
| video | cc2 | 1347/1458 | 92.4 | 174.25 | 707 | 27336.7 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| cc2 | 5/5 | 2386/2543 (93.8%) | 255.7 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| pic_programmer | cc2 | 0.31 | 1.18 | 0.02 | 0.57 | 43% |
| StickHub | cc2 | 0.32 | 6.37 | 0.04 | 0.54 | 12% |
| interf_u | cc2 | 0.29 | 13.35 | 0.04 | 0.55 | 6% |
| kit-dev-coldfire-xilinx_5213 | cc2 | 0.53 | 60.60 | 0.09 | 0.72 | 2% |
| video | cc2 | 1.19 | 174.25 | 0.24 | 0.89 | 1% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| pic_programmer | cc2 | 0 | 0 | 7 | 6 | 1.17x | 1690.1 | 1745.7 | 0.97x |
| StickHub | cc2 | 8 | 0 | 73 | 87 |  | 510.4 | 742.7 |  |
| interf_u | cc2 | 11 | 0 | 88 | 84 |  | 4912.2 | 5101.5 |  |
| kit-dev-coldfire-xilinx_5213 | cc2 | 27 | 0 | 246 | 253 |  | 6693.6 | 9412.3 |  |
| video | cc2 | 111 | 0 | 707 | 808 |  | 27336.7 | 35415.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
