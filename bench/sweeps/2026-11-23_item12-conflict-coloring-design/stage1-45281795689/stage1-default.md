| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| pic_programmer | default | 125/125 | 100.0 | 1.61 | 9 | 1698.6 | 0 |
| StickHub | default | 224/226 | 99.1 | 2.48 | 65 | 472.2 | 0 |
| interf_u | default | 198/200 | 99.0 | 16.29 | 77 | 4862.8 | 0 |
| kit-dev-coldfire-xilinx_5213 | default | 517/534 | 96.8 | 78.69 | 297 | 7105.0 | 0 |
| video | default | 1347/1458 | 92.4 | 265.31 | 707 | 27336.7 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| default | 5/5 | 2411/2543 (94.8%) | 364.4 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| pic_programmer | default | 0.44 | 1.61 | 0.04 | 0.69 | 42% |
| StickHub | default | 1.05 | 2.48 | 0.07 | 0.68 | 42% |
| interf_u | default | 0.43 | 16.29 | 0.06 | 0.69 | 7% |
| kit-dev-coldfire-xilinx_5213 | default | 0.90 | 78.69 | 0.15 | 0.90 | 2% |
| video | default | 2.14 | 265.31 | 0.36 | 1.15 | 1% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| pic_programmer | default | 0 | 0 | 9 | 6 | 1.50x | 1698.6 | 1745.7 | 0.97x |
| StickHub | default | 2 | 0 | 65 | 87 |  | 472.2 | 742.7 |  |
| interf_u | default | 2 | 0 | 77 | 84 |  | 4862.8 | 5101.5 |  |
| kit-dev-coldfire-xilinx_5213 | default | 17 | 0 | 297 | 253 |  | 7105.0 | 9412.3 |  |
| video | default | 111 | 0 | 707 | 808 |  | 27336.7 | 35415.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
