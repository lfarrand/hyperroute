# A GPU wavefront that finds complete paths

Each lane expands an active (cell, incoming direction) pair, including layer changes. Within one generation, all lanes read a frozen set of source distances, try lower costs in parallel and queue improved destinations once. Recording the direction keeps a route approaching a bend from the east distinct from one approaching from the south. On convergence the host recovers a path by following exact winning costs, breaking ties by predecessor cell then direction. The input comprises the captured legal movement masks and CPU-rounded steps and bends for each layer. Positive movements make the recovery descend in cost at every step.

All 30 windows are real first-pass fine searches from the KiCad video route. The GPU did the search; the host checked every path's endpoints, directed moves, via permissions, recent-via spacing and binary32 cost against the captured graph. Via-spacing history is checked on recovery. Search state itself retains only the heading, and a candidate failing that final check must be rejected. The CPU reference recomputed the directional graph's minimum independently with Dijkstra's algorithm. [Original windows](../forward-batches/video.zip)

| Apple M5 Max, 30 real windows | All active labels | Priority band of 4 with geometric pruning |
|---|---:|---:|
| Labels expanded | 3,910,684 | 374,350 |
| Largest number expanded in one generation | 11,411 | 2,737 |
| Median peak per window | 6,547 | 800 |
| Paths passing the captured legality and spacing checks | 30 | 30 |
| Paths identical to the production CPU path | 17 | 17 |

The priority band defers entries above the lowest current estimated total cost plus four. Once a goal supplies an upper bound, it drops states whose floored cost plus the minimum remaining Chebyshev distance to the goal bounding box exceeds that bound. Each planar step costs at least one, and each via preserves x/y. Below the guarded upper bound the integers are exactly representable, so each planar move increases the floored cost by at least one. The test refuses unsupported edge costs. The priority estimate only orders deferred work. Both variants produced identical path hashes and minimum cost bits for all 30 windows. [Full frontier](apple-wide.json) · [Priority band and CPU oracle](apple-band4.json)

The band reduced expanded labels by 90.4%. The production CPU A* expanded 14,431 nodes across these same windows. Different search state and more parallel work can still cost more elapsed time. Of the 13 paths that differed from the CPU, four tied its cost bit for bit, eight were cheaper by one to four binary32 units in the last place, and one was cheaper by 0.5 cost units. A different early connection can alter the rest of the board. These are window candidates and have not been substituted into a full route.

Extract the windows outside the checkout and run `python wavefront.py <windows> output.json --band 4 --oracle` with wgpu 0.31.1 and NumPy. Omit `--band` for the full frontier. The CPU replay is built from `forward-batches/cpu.cpp`. On StudyPC, `python timing.py <windows> <cpu-replay-exe> timing.json` measures one warm-up and five rotated rounds, including upload, GPU work, distance readback and host path recovery. The current replay submits each original window separately.
