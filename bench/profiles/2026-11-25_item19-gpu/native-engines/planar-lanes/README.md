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

The StudyPC screen finished all 36 whole routes with one routing worker and large pages. On video with CPU pricing, the median moved from 115.689 to 113.603 seconds. With Radeon HIP pricing, it moved from 114.184 to 120.457 seconds. Every paired whole-route range overlapped on video, StickHub and ecc83-pp. The screen leaves the speed effect unresolved on these three boards. Every timed session matched its KiCad-qualified copper, and every non-time phase and work field matched scalar. [Per-board elapsed, negotiation and static-build ranges, with all raw trials](studypc-timings.md)

## Applying the existing cost bounds before map lookups

The grouped-direction audit found that a cheap lower bound rejects most planar directions. A separate experiment keeps the original scalar loop and direction order. For the common single-cell track class, it tests the two existing bounds on the neighbour's best path cost immediately after the window boundary check. Only surviving directions consult the corridor and forbidden-cell maps. Those tests and the bounds only read state. Every relaxation still uses the same binary32 expressions and order. Other classes keep their original search. [Private source transformation](early_bound.py)

An M4 Pro shadow audit ran the original loop and counted enabled map lookups in both orders. Moving the bounds earlier also touches a neighbour record on directions that the original maps would have excluded. The last column counts the subset that additionally reach the history-dependent bound. These are source-level counts, so a saved lookup can represent a cache hit. [Counter checks](early_counts.py)

| Board | In-window directions | Dominated | Corridor lookups avoided / original | Forbidden-cell lookups avoided / original | Extra neighbours checked | Extra history reads |
|---|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 415,464 | 302,076 | 0 / 0 | 0 / 0 | 0 | 0 |
| StickHub | 52,796,259 | 39,509,762 | 0 / 0 | 71,342 / 105,984 | 0 | 0 |
| video | 5,114,084,588 | 3,639,249,862 | 2,243,568,711 / 3,243,798,560 | 280,231,601 / 368,139,655 | 30,176,545 | 10 |

Both the audit and the reordered release matched the three scalar routes on the M4 Pro. All three M5 Max release checks also matched, including project rules, canonical copper, every non-time phase and work field and verified native Metal pricing. The StudyPC timing screen compares the private candidate to the unchanged nightly owner-field control under the same app-local ROCm runtime. [Nine complete routes, audit counts, manifests and binary pins](m4-m5-early-bound-checks.zip) · [Serialized PC driver](../unit-masks/after-live.ps1)

Reopening the independent StudyPC field-enabled profile locates 137 of 7,818 active-thread samples on the corridor predicate and 26 on the forbidden-cell predicate. Together those source lines accounted for 2.08% of the samples. Another 168 mapped to the generation check, 100 to the first cost bound and 163 to the history bound. Compiler scheduling and inlining affect source attribution, and the reordered loop retains some of each check. The large dynamic lookup count therefore needs a whole-route timing comparison. [Counts by phase](early-bound-samples.json) · [Reproduce from archived instruction addresses and inline symbols](bound_samples.py)

The M4 Pro release subsequently matched all 26 remaining scalar sessions and every non-time phase and work field. Across the 29 boards it preserved all 2,927,274,208 reported expansions. Fresh KiCad 10.0.8 imports of all 29 reordered sessions matched each scalar connectivity and DRC record on the same stripped board and project rules. [Every board, original inputs and release sessions](early-bound-all-boards.md)

On the M5 Max, moving the cost bounds ahead of the map reads reduced the complete video median from 98.927 to 97.309 seconds with CPU pricing and from 98.929 to 97.081 seconds with Metal pricing. All three candidate runs finished below all three controls in each video comparison. The ranges overlapped on ecc83-pp and StickHub. Every timed route matched the independent scalar copper and all non-time phase and work fields. [All 36 trials and full ranges by board and phase](m5-early-bound-timings.md)

On StudyPC, all three early-bound HIP audits and all three release routes matched scalar output and non-time work. The Radeon audit reproduced each M4 map and bound count. Fresh KiCad imports of the three Radeon release sessions matched scalar connectivity and DRC. [Six complete routes and pins](studypc-early-bound-checks.zip) · [Three KiCad comparisons](studypc-early-bound-kicad.json)

On StudyPC, the early-bound video medians moved from 115.167 to 112.385 seconds with CPU pricing and from 115.762 to 113.274 seconds with HIP. Each pair of whole-route ranges overlapped on video, ecc83-pp and StickHub. The video median moved in the same direction as on the M5 Max, so the remaining 26 boards are queued with the same pinned executables. [All 36 PC trials and phase ranges](studypc-early-bound-timings.md) · [Remaining-board driver](remaining-early-bound.ps1)

The early-bound release also completed the remaining 26 Radeon boards with the original nightly images and project rules. Every saved session, all non-time report and phase fields, and the device logs agreed with their independent checks. Together with the first three boards this covers the 29-board release suite. [26 additional complete sessions, reports, logs and pins](studypc-early-bound-remaining-checks.zip)

All 26 remaining Radeon early-bound release sessions have now been imported into KiCad 10.0.8. Together with the three original imports, all 29 independently matched scalar copper, connectivity and DRC on the same stripped boards and project rules. [Complete per-board imports](studypc-early-bound-all29-kicad.json)

All 348 early-bound StudyPC timings are complete. HIP whole-route ranges separated in favour of the candidate on interf_u, multichannel_mixer-unrouted and flat_hierarchy and overlapped on the other 26 boards. The CPU whole-route ranges overlapped on every board. On video, the within-run sum of negotiation and second chance moved from 96.886 s [95.796–100.574] to 94.012 s [93.888–97.777] with HIP. The screen leaves the video improvement unresolved. [All 29 boards, phase ranges and original timed routes](studypc-early-bound-all-board-timings.md)
