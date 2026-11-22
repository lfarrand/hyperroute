| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 20/20 | 100.0 | 0.03 | 0 | 206.0 | 0 |
| interf_u | hyperroute | 198/200 | 99.0 | 11.75 | 77 | 4862.8 | 0 |
| pic_programmer | hyperroute | 125/125 | 100.0 | 1.11 | 9 | 1698.6 | 0 |
| StickHub | hyperroute | 224/226 | 99.1 | 1.84 | 65 | 472.2 | 0 |
| multichannel_mixer-unrouted | hyperroute | 160/200 | 80.0 | 1.18 | 34 | 1612.1 | 0 |
| complex_hierarchy | hyperroute | 112/112 | 100.0 | 0.30 | 3 | 1142.8 | 0 |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 532/534 | 99.6 | 124.72 | 416 | 8350.6 | 0 |
| video | hyperroute | router exited with -9 | | 535.1 | | | |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| hyperroute | 7/8 | 1371/1417 (96.8%) | 140.9 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 0.12 | 0.03 | 0.01 | 0.52 | 96% |
| interf_u | hyperroute | 0.24 | 11.75 | 0.07 | 0.59 | 7% |
| pic_programmer | hyperroute | 0.23 | 1.11 | 0.04 | 0.61 | 44% |
| StickHub | hyperroute | 0.33 | 1.84 | 0.06 | 0.59 | 35% |
| multichannel_mixer-unrouted | hyperroute | 0.24 | 1.18 | 0.07 | 0.61 | 44% |
| complex_hierarchy | hyperroute | 0.25 | 0.30 | 0.04 | 0.57 | 74% |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 0.55 | 124.72 | 0.28 | 1.35 | 2% |
| video | hyperroute | 3.66 | 535.09 |  |  |  |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 0 | 0 | 0 | 0 |  | 206.0 | 211.0 | 0.98x |
| interf_u | hyperroute | 2 | 0 | 77 | 84 |  | 4862.8 | 5101.5 |  |
| pic_programmer | hyperroute | 0 | 0 | 9 | 6 | 1.50x | 1698.6 | 1745.7 | 0.97x |
| StickHub | hyperroute | 2 | 0 | 65 | 87 |  | 472.2 | 742.7 |  |
| multichannel_mixer-unrouted | hyperroute | 40 | 148 | 34 | 19 |  | 1612.1 | 453.8 |  |
| complex_hierarchy | hyperroute | 0 | 0 | 3 | 0 |  | 1142.8 | 1264.7 | 0.90x |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 2 | 0 | 416 | 253 |  | 8350.6 | 9412.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
