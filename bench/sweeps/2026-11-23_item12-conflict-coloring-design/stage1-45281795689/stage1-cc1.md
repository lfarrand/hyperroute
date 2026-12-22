| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| pic_programmer | cc1 | 125/125 | 100.0 | 1.57 | 9 | 1768.3 | 0 |
| StickHub | cc1 | 218/226 | 96.5 | 5.05 | 62 | 451.5 | 0 |
| interf_u | cc1 | 190/200 | 95.0 | 14.66 | 78 | 4775.4 | 0 |
| kit-dev-coldfire-xilinx_5213 | cc1 | 513/534 | 96.1 | 125.26 | 306 | 7154.6 | 0 |
| video | cc1 | 1347/1458 | 92.4 | 207.81 | 707 | 27336.7 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| cc1 | 5/5 | 2393/2543 (94.1%) | 354.3 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| pic_programmer | cc1 | 0.34 | 1.57 | 0.03 | 0.60 | 38% |
| StickHub | cc1 | 0.38 | 5.05 | 0.05 | 0.58 | 17% |
| interf_u | cc1 | 0.33 | 14.66 | 0.04 | 0.59 | 6% |
| kit-dev-coldfire-xilinx_5213 | cc1 | 0.66 | 125.26 | 0.11 | 0.75 | 1% |
| video | cc1 | 1.54 | 207.81 | 0.26 | 0.94 | 1% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| pic_programmer | cc1 | 0 | 0 | 9 | 6 | 1.50x | 1768.3 | 1745.7 | 1.01x |
| StickHub | cc1 | 8 | 0 | 62 | 87 |  | 451.5 | 742.7 |  |
| interf_u | cc1 | 10 | 0 | 78 | 84 |  | 4775.4 | 5101.5 |  |
| kit-dev-coldfire-xilinx_5213 | cc1 | 21 | 0 | 306 | 253 |  | 7154.6 | 9412.3 |  |
| video | cc1 | 111 | 0 | 707 | 808 |  | 27336.7 | 35415.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
