| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| pic_programmer | cc0 | 125/125 | 100.0 | 1.46 | 10 | 1695.0 | 0 |
| StickHub | cc0 | 221/226 | 97.8 | 5.26 | 61 | 472.2 | 0 |
| interf_u | cc0 | 191/200 | 95.5 | 18.88 | 71 | 4662.8 | 0 |
| kit-dev-coldfire-xilinx_5213 | cc0 | 519/534 | 97.2 | 77.89 | 289 | 7188.1 | 0 |
| video | cc0 | 1347/1458 | 92.4 | 288.52 | 707 | 27336.7 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| cc0 | 5/5 | 2403/2543 (94.5%) | 392.0 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| pic_programmer | cc0 | 0.46 | 1.46 | 0.04 | 0.73 | 46% |
| StickHub | cc0 | 0.46 | 5.26 | 0.06 | 0.68 | 19% |
| interf_u | cc0 | 0.41 | 18.88 | 0.05 | 0.68 | 6% |
| kit-dev-coldfire-xilinx_5213 | cc0 | 0.76 | 77.89 | 0.12 | 0.93 | 2% |
| video | cc0 | 1.68 | 288.52 | 0.27 | 1.09 | 1% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| pic_programmer | cc0 | 0 | 0 | 10 | 6 | 1.67x | 1695.0 | 1745.7 | 0.97x |
| StickHub | cc0 | 5 | 0 | 61 | 87 |  | 472.2 | 742.7 |  |
| interf_u | cc0 | 9 | 0 | 71 | 84 |  | 4662.8 | 5101.5 |  |
| kit-dev-coldfire-xilinx_5213 | cc0 | 15 | 0 | 289 | 253 |  | 7188.1 | 9412.3 |  |
| video | cc0 | 111 | 0 | 707 | 808 |  | 27336.7 | 35415.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
