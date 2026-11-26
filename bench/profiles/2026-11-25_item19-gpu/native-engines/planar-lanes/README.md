# Testing eight planar directions together

The field-enabled StudyPC video profile repeatedly sampled the single-cell planar neighbour loop in fine search. This loop tests eight directions in order at each expanded node. Its first cost bound reads only the node's current path cost, step and bend costs, and the neighbour's generation and best-known cost. The [private candidate](prepare.py) evaluates all eight bounds together for interior nodes with nonnegative history. It builds an eight-bit mask and visits each surviving direction in the original order. The eight neighbours are distinct and within the clipped window. Updating one neighbour therefore leaves the other seven bound inputs intact. Boundary nodes and negative-history searches retain individual checks. The candidate changes the CPU search used by both native pricing arms.

The M4 Pro audit computed the mask, ran the original directional loop, and checked each eligible bit against the scalar predicate at its original point after window, corridor and forbid checks. The release ran the mask directly and skipped rejected directions. All six complete routes matched independent scalar copper and all non-time work and phase counters. The histogram in the archive covers every interior group. The eligible-skip count excludes directions already removed by the corridor or forbid check. [Six complete routes, raw counts, pins and input manifest](m4-checks.zip)

| Board | Interior groups | Fallback expansions in this loop | Directions rejected by grouped bound | Mean remaining out of eight | Rejections that reached the scalar bound |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 51,933 | 0 | 72.70% | 2.184 | 302,039 |
| StickHub | 6,583,384 | 25,891 | 74.71% | 2.023 | 39,347,333 |
| video | 636,545,084 | 4,350,282 | 70.98% | 2.321 | 3,614,720,684 |

The scalar loop already rejects these directions. Grouping can avoid some per-direction control and corridor/forbid loads. It must also read eight neighbour records up front, including those the scalar loop would discard before the bound. Timing this trade-off requires the complete route. The [StudyPC driver](../unit-masks/after-live.ps1) with `-PlanarBounds` is queued after the fused via comparison. It uses the unchanged nightly owner-field router as its control.

The M4 Pro release passed on the other 26 boards. Across all 29 it reproduced the independent scalar copper and every non-time report and phase counter on the same DSNs and project rules. This includes 2,927,274,208 expansions. [All release sessions, inputs, pins and device logs](m4-all-board-routes.zip)

Fresh KiCad 10.0.8 imports of all 29 M4 Pro sessions matched the corresponding independent scalar imports. This includes copper length, tracks, vias, scored connections, off-board counts and DRC. The M5 Max hardware comparison follows those imports. [Per-board KiCad results](m4-all-board-kicad.json)

The optimized M5 Max build reproduced the independent scalar sessions on ecc83-pp, StickHub and video with verified Metal pricing. All three matched every non-time phase and work counter. [Sessions, device logs, inputs and binary pins](m5-checks.zip)

On the M5 Max, grouping the directions reduced the whole-video median from 99.929 to 99.685 seconds with CPU pricing and from 99.918 to 99.518 seconds with Metal pricing. The three runs in each grouped arm finished below its three control runs. StickHub's ranges overlapped on both backends. On ecc83-pp the CPU medians were 0.014 and 0.015 seconds respectively, and the Metal medians both rounded to 0.031 seconds. Every session and non-time report field matched its scalar reference. This three-board screen measures the grouped CPU predicate in each pricing mode. [All 36 trials and phase ranges](m5-max-timings.md)

On StudyPC, all three grouped-bounds audits and all three release routes matched the independent scalar reports, sessions and project rules with HIP on the RX 9070 XT. The complete survivor histogram, fallback count and number of safely skipped directions on every board matched the M4 Pro audit. Fresh KiCad 10.0.8 imports of the three Radeon release sessions reproduced scalar copper, connectivity and zero new violations. This verifies the host-side directional filter with both native pricing engines. The StudyPC timings are a separate interleaved screen. [Six Radeon checks, field counts and binary pins](studypc-six-checks.zip) · [KiCad import comparisons](studypc-three-kicad.json)
