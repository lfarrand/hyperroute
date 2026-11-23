| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | hyperroute | 532/534 | 99.6 | 181.19 | 416 | 8350.6 | 0 |
| StickHub | hyperroute | 224/226 | 99.1 | 3.87 | 65 | 472.2 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| hyperroute | 2/2 | 756/760 (99.5%) | 185.1 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | hyperroute | 2.10 | 181.19 | 0.39 | 1.43 | 2% |
| StickHub | hyperroute | 0.62 | 3.87 | 0.13 | 1.00 | 31% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | hyperroute | 2 | 0 | 416 | 253 |  | 8350.6 | 9412.3 |  |
| StickHub | hyperroute | 2 | 0 | 65 | 87 |  | 472.2 | 742.7 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.

| board | router | net | pad | kind | nets in the way (cells) | at (mm) | lost at |
|---|---|---|---|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | hyperroute | /DDAT2 | U102-83 | blocked by other nets | /ALLPST (0; 1 of its own), /PST2 (0; 1 of its own), /VCCA (0; 1 of its own), /AN3 (0; 1 of its own) | 143.057, 103.973 | no room left by other nets' routing |
| StickHub | hyperroute | +1V8 | U1-28 | blocked by other nets | +3.3V (6; 6 of its own) | 150.721, 101.607 | no room left by other nets' routing |
| StickHub | hyperroute | +1V8 | C13-1 | blocked by other nets | +3.3V (6; 6 of its own) | 150.721, 101.607 | no room left by other nets' routing |
