| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 20/20 | 100.0 | 0.03 | 0 | 206.0 | 0 |
| interf_u | hyperroute | 198/200 | 99.0 | 11.88 | 77 | 4862.8 | 0 |
| pic_programmer | hyperroute | 125/125 | 100.0 | 1.17 | 9 | 1698.6 | 0 |
| StickHub | hyperroute | 224/226 | 99.1 | 1.85 | 65 | 472.2 | 0 |
| multichannel_mixer-unrouted | hyperroute | 160/200 | 80.0 | 1.27 | 34 | 1612.1 | 0 |
| complex_hierarchy | hyperroute | 112/112 | 100.0 | 0.30 | 3 | 1142.8 | 0 |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 516/534 | 96.6 | 80.56 | 297 | 7101.7 | 0 |
| video | hyperroute | 1347/1458 | 92.4 | 434.82 | 707 | 27336.7 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| hyperroute | 8/8 | 2702/2875 (94.0%) | 531.9 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 0.15 | 0.03 | 0.01 | 0.52 | 96% |
| interf_u | hyperroute | 0.24 | 11.88 | 0.05 | 0.59 | 7% |
| pic_programmer | hyperroute | 0.23 | 1.17 | 0.03 | 0.59 | 42% |
| StickHub | hyperroute | 0.29 | 1.85 | 0.06 | 0.59 | 34% |
| multichannel_mixer-unrouted | hyperroute | 0.42 | 1.27 | 0.07 | 0.60 | 46% |
| complex_hierarchy | hyperroute | 0.24 | 0.30 | 0.03 | 0.57 | 74% |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 0.60 | 80.56 | 0.35 | 1.34 | 3% |
| video | hyperroute | 4.16 | 434.82 | 0.60 | 1.72 | 1% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 0 | 0 | 0 | 0 |  | 206.0 | 211.0 | 0.98x |
| interf_u | hyperroute | 2 | 0 | 77 | 84 |  | 4862.8 | 5101.5 |  |
| pic_programmer | hyperroute | 0 | 0 | 9 | 6 | 1.50x | 1698.6 | 1745.7 | 0.97x |
| StickHub | hyperroute | 2 | 0 | 65 | 87 |  | 472.2 | 742.7 |  |
| multichannel_mixer-unrouted | hyperroute | 40 | 148 | 34 | 19 |  | 1612.1 | 453.8 |  |
| complex_hierarchy | hyperroute | 0 | 0 | 3 | 0 |  | 1142.8 | 1264.7 | 0.90x |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 18 | 0 | 297 | 253 |  | 7101.7 | 9412.3 |  |
| video | hyperroute | 111 | 0 | 707 | 808 |  | 27336.7 | 35415.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
