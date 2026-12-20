| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 20/20 | 100.0 | 0.03 | 0 | 206.0 | 0 |
| interf_u | hyperroute | 198/200 | 99.0 | 12.01 | 77 | 4862.8 | 0 |
| pic_programmer | hyperroute | 125/125 | 100.0 | 1.18 | 9 | 1698.6 | 0 |
| StickHub | hyperroute | 224/226 | 99.1 | 1.91 | 65 | 472.2 | 0 |
| multichannel_mixer-unrouted | hyperroute | 160/160 (40 off-board not counted) | 100.0 | 0.95 | 34 | 1612.1 | 0 |
| complex_hierarchy | hyperroute | 112/112 | 100.0 | 0.31 | 3 | 1142.8 | 0 |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 517/534 | 96.8 | 63.96 | 297 | 7105.0 | 0 |
| video | hyperroute | 1347/1458 | 92.4 | 210.34 | 707 | 27336.7 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| hyperroute | 8/8 | 2703/2835 (95.3%), 40 off-board not counted | 290.7 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.
Off-board: a connection to a pad that is not wholly inside the board outline is not counted, for any router (plan item 36); the count beside it is of the pads on the board.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 0.12 | 0.03 | 0.01 | 0.56 | 96% |
| interf_u | hyperroute | 0.42 | 12.01 | 0.05 | 0.60 | 8% |
| pic_programmer | hyperroute | 0.24 | 1.18 | 0.04 | 0.61 | 43% |
| StickHub | hyperroute | 0.63 | 1.91 | 0.06 | 0.60 | 40% |
| multichannel_mixer-unrouted | hyperroute | 0.51 | 0.95 | 0.08 | 0.66 | 57% |
| complex_hierarchy | hyperroute | 0.42 | 0.31 | 0.03 | 0.61 | 77% |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 0.65 | 63.96 | 0.12 | 0.72 | 2% |
| video | hyperroute | 1.61 | 210.34 | 0.30 | 1.07 | 1% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 0 | 0 | 0 | 0 |  | 206.0 | 211.0 | 0.98x |
| interf_u | hyperroute | 2 | 0 | 77 | 84 |  | 4862.8 | 5101.5 |  |
| pic_programmer | hyperroute | 0 | 0 | 9 | 6 | 1.50x | 1698.6 | 1745.7 | 0.97x |
| StickHub | hyperroute | 2 | 0 | 65 | 87 |  | 472.2 | 742.7 |  |
| multichannel_mixer-unrouted | hyperroute | 0 | 108 | 34 | 19 |  | 1612.1 | 453.8 |  |
| complex_hierarchy | hyperroute | 0 | 0 | 3 | 0 |  | 1142.8 | 1264.7 | 0.90x |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 17 | 0 | 297 | 253 |  | 7105.0 | 9412.3 |  |
| video | hyperroute | 111 | 0 | 707 | 808 |  | 27336.7 | 35415.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
