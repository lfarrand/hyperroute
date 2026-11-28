| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| pic_programmer | cc4 | 125/125 | 100.0 | 0.91 | 10 | 1679.9 | 0 |
| StickHub | cc4 | 218/226 | 96.5 | 2.45 | 62 | 455.5 | 0 |
| interf_u | cc4 | 188/200 | 94.0 | 18.83 | 118 | 4851.5 | 0 |
| kit-dev-coldfire-xilinx_5213 | cc4 | 517/534 | 96.8 | 54.93 | 296 | 7155.2 | 0 |
| video | cc4 | 1347/1458 | 92.4 | 206.55 | 707 | 27336.7 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| cc4 | 5/5 | 2395/2543 (94.2%) | 283.7 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| pic_programmer | cc4 | 0.33 | 0.91 | 0.03 | 0.59 | 51% |
| StickHub | cc4 | 0.37 | 2.45 | 0.05 | 0.59 | 29% |
| interf_u | cc4 | 0.52 | 18.83 | 0.04 | 0.58 | 6% |
| kit-dev-coldfire-xilinx_5213 | cc4 | 0.65 | 54.93 | 0.11 | 0.74 | 3% |
| video | cc4 | 1.52 | 206.55 | 0.24 | 0.92 | 1% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| pic_programmer | cc4 | 0 | 0 | 10 | 6 | 1.67x | 1679.9 | 1745.7 | 0.96x |
| StickHub | cc4 | 8 | 0 | 62 | 87 |  | 455.5 | 742.7 |  |
| interf_u | cc4 | 12 | 0 | 118 | 84 |  | 4851.5 | 5101.5 |  |
| kit-dev-coldfire-xilinx_5213 | cc4 | 17 | 0 | 296 | 253 |  | 7155.2 | 9412.3 |  |
| video | cc4 | 111 | 0 | 707 | 808 |  | 27336.7 | 35415.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
