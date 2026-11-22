| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| video | hyperroute | 1365/1458 | 93.6 | 734.38 | 1044 | 30812.3 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| hyperroute | 1/1 | 1365/1458 (93.6%) | 734.4 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| video | hyperroute | 3.40 | 734.38 | 0.44 | 1.30 | 1% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| video | hyperroute | 93 | 0 | 1044 | 808 |  | 30812.3 | 35415.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.
