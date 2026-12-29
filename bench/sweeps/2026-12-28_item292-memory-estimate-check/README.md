# Item 292. Pre-route memory and peak resident size

The 38 router processes ran one at a time on StudyPC, Windows x64, in use.
These measurements make no speed claim. The router used ordinary pages and
16 requested threads. The report of every run has large pages off and zero
large-page bytes. The router came from the Item 123 Release build at
`5cc0d4bd70531a71b442488a28616ad6b3bc51a7`. The estimate runs separately.
This change leaves the routing code unchanged.

## Repeat the check

Run `python tools/fit_estimate.py` and the `[estimate]` tests. The Python check
requires one row for each input. It rejects a missing peak, a peak below the
largest phase sample, a different page mode and a point outside 100% to 125%.
The C++ test runs the production calculation on the recorded storage inputs.
Both compare before rounding the percentages for display.

For a new sample, use KiCad 10.0.9 with pcbnew. Use the eight demos and
`bench/corpus/krt`. The 29 DSNs are the Windows exports used for Item 123.
They reproduce its grid and connection counts. The hashes in [results.json](results.json)
use `kicad_roundtrip.canonical_dsn_sha256`. This strips the directory from
the DSN header. The earlier WSL history has different DSN hashes.
For `bench/corpus/large`, use `corpus.bench_input` with each manifest entry.
This sets the PolarFire drill to 150 micrometres on a temporary copy. Make the
tiled boards with `tools/tiled_video.py` from the installed video demo.
Use `kicad_roundtrip.prepare` to strip tracks and pours and
`kicad_roundtrip.project_rules` for the rule options.

Use a new process per DSN with `--input`, `--output`, `--report`, the rule
options in the row and `--threads 16`. Only the six large boards use the
[large-board limit](../../../docs/BENCHMARKS.md) of `--time-limit-s 15`.
All six stopped early. Their peaks apply only to those limited jobs. All other jobs run to exit
without a time limit. The harness requires 42 GiB of available physical memory
before each large or tiled run. It stops the process if the working set exceeds
30 GiB or less than 18 GiB remains available.

Read `PeakWorkingSetSize` in bytes with `GetProcessMemoryInfo` on the child
process handle, including a final read at exit. Keep the largest value.
Check it against the maximum of `phases[].memory.peak_working_set_bytes`.
The phase figures for individual arrays are maxima of capacities sampled at
phase boundaries. They can occur at different times. Their sum is not RSS.

Read the same DSN with `read_dsn`. Apply class floors with `apply_rule_floors`
and pass the other project limits, time limit and thread count in `RouterOptions`.
Call `estimate_route_resources` on that input. Check grid dimensions,
connection count, worker count and scratch mode against the report. The measured
peak, the number of workers that became active and the phase counters are
outputs only. The `storage` object records pre-route sizes. The
`capacities` object records phase samples. In particular, the planned grid
includes the exact index. The sampled grid includes variable edge and
class caches and excludes the index. The `phase` field identifies the first
report sample with the highest recorded working set.

## Why the original point missed

The old fit uses just cell and connection counts. It assigns no bytes
to a particular structure. The table identifies the storage behind the errors.
A star marks an original absolute error above 15%.
For each row, see the four measured capacity fields in results.json. The
figures identify the largest allocations. They do not claim that one array
caused every byte of the difference.

* Each of the two search memo tables uses 65,536 sets of four 32-byte
  entries. These tables dominate the smallest runs. The additional 13 MiB
  is the fitted cost of the image, board and allocator on small inputs.
* The static cell, edge slot, two occupancy counts, stamp mark and history
  use 17 bytes per node before class and gap arrays. The via flag and two
  occupancy arrays use five bytes per site. The estimate counts the 8 by 8
  block summaries, the coarse cells, the exact track and via buckets, and
  their bitmaps separately. Near-edge values depend on the obstacles.
* Flat search uses a 16-byte NodeRec per node and an 8-byte SiteRec per
  site per active context. Contexts start on demand. For example, only
  nine of 16 became active on pic_programmer. The flat fine heuristic uses
  64 bytes per eight cells, rounded up on each row. The coarse table has
  eight bytes per corner and 32 bytes per square including goal storage.
* Paged search uses the router's scratch plan. It allocates 32 by 32 tiles
  and recycles slabs. Extra connections need not fill the whole grid.
  The 60 million cell limit coarsens the grid on video-8x and video-16x.
  Video-4x fits without coarsening. Doubling the connection count from 8x
  to 16x leaves the cell count almost constant and cuts the pool from eight
  to seven workers. The old fit kept increasing with the connection count.
  In the table, divide the sum of each worker's peak NodeRec tile count
  by the available 3D tiles times planned workers. These peaks can occur
  at different times. Retained slab bytes are the final pool size.
* The phase arrays omit retained priority queues. A separate Linux
  diagnostic summed the capacities of the 16 by 16 radix buckets in each
  worker's A*, corridor and three heuristic heaps after routing. The heap
  table below is a separate measurement. It is not added to Windows RSS.

On interf_u, the four fb_t2q boards and haasoscope_pro_max_test, the old
point is low. The flat arrays and retained heap storage both matter. On
the four fb_t2q boards the scratch and heuristic capacities alone exceed
the old point. On haasoscope_pro_max_test the retained A* buckets alone
exceed it in the Linux diagnostic. On StickHub, tigard and watchy only a
small part of the planned heuristic storage is active. On the other flat
overestimates see the active worker count, scratch and repair overlay in
each row. These structures scale with the worker pool and the grid even
when boards have quite different numbers of connections.

## Dynamic storage

The flat model estimates worker use from area, pitch and net count. It
weights lazy heuristic arrays by 0.65 per active worker. The extra bytes
per active node model queue growth and repair with layer count, pitch,
pads per site and nets per worker. The paged model starts from the scratch
planner's warm slabs, directories, coarse scratch and heuristic tables.
Pad density estimates the part of the pool that fills. Express transient
tiles and queues in units of a full node and site grid per worker. The
fraction starts at half a grid and increases by one eighth for each
doubling above 32 nets per worker, up to one grid. For limited runs, cap this
additional footprint at 64 tiles of 32 by 32 sites per worker per second
of requested budget. This empirical limit models how much extra scratch
a bounded run can touch. The only finite limit tested was 15 seconds.
The model never uses elapsed time or a measured peak.
These terms are calibrated on the listed inputs. The fixed array counts
follow the C++ layouts. The dynamic terms are empirical. The point is not a
guarantee on other hardware, allocators, inputs or runs.

## Ordinary pages

The point covers all 38 recorded peaks. The range is 101.83% to 121.96%.
The original point missed by more than 15% on 32 boards. The ratio is the
point divided by the peak. The context count shows ready over planned.

### KiCad demos

| Board | Old MiB | Old % | Estimate MiB | Peak RSS MiB | Ratio % | Dominant structures |
|---|---:|---:|---:|---:|---:|---|
| complex_hierarchy | 316.52 | 113.04 | 336.58 | 280.00 | 120.21 | Lazy NodeRec and SiteRec arrays, 13/16 contexts, 203.1 MiB scratch |
| ecc83-pp \* | 62.73 | 187.24 | 34.11 | 33.50 | 101.83 | Two 8 MiB search memo tables, 1/9 flat contexts, 2.2 MiB scratch |
| interf_u \* | 559.98 | 80.06 | 717.97 | 699.48 | 102.64 | Flat search 452.5 MiB scratch, 62.0 MiB heuristic tables, retained radix buckets (70 MiB A* on Linux) |
| kit-dev-coldfire-xilinx_5213 \* | 3960.26 | 165.74 | 2643.60 | 2389.39 | 110.64 | NodeRec tile peaks 32.8% of pool, 16/16 contexts, 837.0 MiB retained slabs, 361.4 MiB heuristic tables |
| multichannel_mixer-unrouted | 908.68 | 92.35 | 1132.88 | 983.93 | 115.14 | Flat search 767.9 MiB scratch, 82.9 MiB heuristic tables |
| pic_programmer \* | 513.73 | 129.44 | 443.40 | 396.88 | 111.72 | Lazy NodeRec and SiteRec arrays, 9/16 contexts, 267.3 MiB scratch |
| StickHub \* | 271.26 | 151.98 | 197.80 | 178.49 | 110.82 | Flat search 91.1 MiB scratch, 10.3 MiB heuristic tables |
| video \* | 11319.78 | 264.16 | 4534.05 | 4285.19 | 105.81 | NodeRec tile peaks 57.6% of pool, 16/16 contexts, 914.8 MiB retained slabs, 717.5 MiB heuristic tables |

### KRT

| Board | Old MiB | Old % | Estimate MiB | Peak RSS MiB | Ratio % | Dominant structures |
|---|---:|---:|---:|---:|---:|---|
| cap_chain \* | 44.45 | 137.15 | 39.53 | 32.41 | 121.96 | Two 8 MiB search memo tables, 1/4 flat contexts, 2.1 MiB scratch |
| esp_prog \* | 80.73 | 128.11 | 65.85 | 63.02 | 104.50 | Lazy NodeRec and SiteRec arrays, 11/16 contexts, 21.6 MiB scratch |
| fb_t2q_fresh \* | 429.25 | 46.89 | 950.30 | 915.54 | 103.80 | Flat search 399.4 MiB scratch, 143.7 MiB heuristic tables, retained radix buckets (185 MiB A* on Linux) |
| fb_t2q_human \* | 429.25 | 48.06 | 950.30 | 893.12 | 106.40 | Flat search 401.3 MiB scratch, 143.7 MiB heuristic tables, retained radix buckets (174 MiB A* on Linux) |
| fb_t2q_pairs \* | 429.25 | 47.80 | 950.30 | 897.96 | 105.83 | Flat search 398.7 MiB scratch, 143.7 MiB heuristic tables, retained radix buckets (179 MiB A* on Linux) |
| fb_t2q_pairs2 \* | 429.25 | 46.79 | 950.30 | 917.39 | 103.59 | Flat search 400.0 MiB scratch, 143.7 MiB heuristic tables, retained radix buckets (178 MiB A* on Linux) |
| flat_hierarchy \* | 1106.96 | 241.06 | 559.51 | 459.21 | 121.84 | NodeRec tile peaks 11.3% of pool, 12/16 contexts, 166.8 MiB retained slabs, 56.2 MiB heuristic tables |
| glasgow_revC \* | 1691.28 | 131.45 | 1497.76 | 1286.63 | 116.41 | Flat search 501.8 MiB scratch, 256.7 MiB heuristic tables, 104.7 MiB repair overlay |
| haasoscope_pro_max_test \* | 3374.32 | 41.74 | 8939.92 | 8083.98 | 110.59 | Flat search 1738.8 MiB scratch, 1022.2 MiB heuristic tables, retained radix buckets (5794 MiB A* on Linux) |
| lvds_converter_dualclk | 158.08 | 99.79 | 167.39 | 158.41 | 105.67 | Flat search 98.4 MiB scratch, 7.0 MiB heuristic tables |
| orangecrab_ext_pll \* | 916.28 | 123.50 | 807.47 | 741.90 | 108.84 | Flat search 216.5 MiB scratch, 117.2 MiB heuristic tables, 81.8 MiB repair overlay |
| qfn_csi_underpad_diff \* | 78.42 | 119.84 | 70.85 | 65.43 | 108.28 | Two 8 MiB search memo tables, 3/4 flat contexts, 18.8 MiB scratch |
| qfn_diffpair_escape \* | 37.08 | 122.07 | 32.84 | 30.38 | 108.12 | Two 8 MiB search memo tables, 1/1 flat contexts, 1.6 MiB scratch |
| qfn_interior_pads \* | 39.48 | 129.55 | 32.86 | 30.48 | 107.80 | Two 8 MiB search memo tables, 1/2 flat contexts, 1.6 MiB scratch |
| qfn_underpad_coupling \* | 35.38 | 118.66 | 32.63 | 29.82 | 109.41 | Two 8 MiB search memo tables, 1/1 flat contexts, 1.5 MiB scratch |
| rp2350_fpga_eensy_prePlane | 350.00 | 89.13 | 414.91 | 392.68 | 105.66 | Flat search 121.9 MiB scratch, 61.4 MiB heuristic tables |
| sonde_u | 266.32 | 88.36 | 355.89 | 301.39 | 118.08 | Flat search 230.0 MiB scratch, 8.9 MiB heuristic tables |
| splitflap_driver | 727.94 | 103.34 | 838.64 | 704.38 | 119.06 | Flat search 476.4 MiB scratch, 54.2 MiB heuristic tables |
| tigard \* | 641.37 | 151.06 | 516.82 | 424.59 | 121.72 | Flat search 246.7 MiB scratch, 40.3 MiB heuristic tables |
| ulx3s \* | 1871.67 | 116.04 | 1889.63 | 1613.00 | 117.15 | Flat search 586.5 MiB scratch, 313.4 MiB heuristic tables, 103.1 MiB repair overlay |
| watchy \* | 410.36 | 133.68 | 352.66 | 306.98 | 114.88 | Flat search 182.7 MiB scratch, 23.2 MiB heuristic tables |

### Large boards with the 15-second limit

| Board | Old MiB | Old % | Estimate MiB | Peak RSS MiB | Ratio % | Dominant structures |
|---|---:|---:|---:|---:|---:|---|
| data-center-rdimm-ddr4-tester \* | 34193.99 | 794.30 | 4526.30 | 4304.91 | 105.14 | Grid and edge cache 1016.2 MiB, NodeRec tile peaks 11.4% of pool, 9/9 contexts, 145.2 MiB heuristic tables at cutoff |
| data-center-rdimm-ddr5-tester \* | 38681.29 | 954.77 | 4585.38 | 4051.39 | 113.18 | Grid and edge cache 1399.1 MiB, NodeRec tile peaks 11.6% of pool, 8/8 contexts, 153.2 MiB heuristic tables at cutoff |
| jetson-agx-thor-baseboard \* | 46314.25 | 1255.46 | 4348.16 | 3689.02 | 117.87 | Grid and edge cache 1395.5 MiB, NodeRec tile peaks 13.2% of pool, 8/8 contexts, 153.4 MiB heuristic tables at cutoff |
| k410t-devboard \* | 43704.88 | 916.58 | 4907.50 | 4768.25 | 102.92 | Grid and edge cache 1894.6 MiB, NodeRec tile peaks 12.2% of pool, 9/9 contexts, 148.5 MiB heuristic tables at cutoff |
| lpddr4-test-board \* | 14928.01 | 408.74 | 4182.86 | 3652.19 | 114.53 | Grid and edge cache 502.0 MiB, NodeRec tile peaks 24.1% of pool, 14/14 contexts, 508.8 MiB heuristic tables at cutoff |
| polarfire-som \* | 11581.19 | 308.26 | 4087.63 | 3756.96 | 108.80 | Grid and edge cache 443.3 MiB, NodeRec tile peaks 25.4% of pool, 16/16 contexts, 681.9 MiB heuristic tables at cutoff |

### Tiled video

| Board | Old MiB | Old % | Estimate MiB | Peak RSS MiB | Ratio % | Dominant structures |
|---|---:|---:|---:|---:|---:|---|
| video-4x \* | 55905.59 | 656.72 | 9387.45 | 8512.86 | 110.27 | NodeRec tile peaks 72.0% of pool, 9/9 contexts, 592.4 MiB retained slabs, 1191.2 MiB heuristic tables |
| video-8x \* | 90798.34 | 939.96 | 10849.67 | 9659.85 | 112.32 | NodeRec tile peaks 82.8% of pool, 8/8 contexts, 506.5 MiB retained slabs, 1198.8 MiB heuristic tables |
| video-16x \* | 134256.31 | 1393.38 | 10210.99 | 9635.29 | 105.97 | NodeRec tile peaks 77.7% of pool, 7/7 contexts, 546.6 MiB retained slabs, 1045.9 MiB heuristic tables |

## Retained radix heap capacity on Linux

These extra diagnostics use the same DSNs and project rules on Linux x64.
After `GridRouter::run`, sum `extra.capacity() * 8` for every bucket of
each worker heap. Each entry holds a 32-bit key and a 32-bit node index.
Round each column down to whole MiB after summing across workers. Zero
means less than one MiB. Allocator growth and worker scheduling can differ
from Windows. These are capacity counts, separate from the process peaks.

| Board | A* | Corridor | Heuristic | Triangle | Fine |
|---|---:|---:|---:|---:|---:|
| StickHub | 13 | 0 | 0 | 0 | 0 |
| cap_chain | 0 | 0 | 0 | 0 | 0 |
| ecc83-pp | 0 | 0 | 0 | 0 | 0 |
| esp_prog | 2 | 0 | 0 | 0 | 0 |
| fb_t2q_fresh | 185 | 0 | 12 | 0 | 100 |
| fb_t2q_human | 174 | 0 | 12 | 0 | 85 |
| fb_t2q_pairs | 179 | 0 | 12 | 0 | 95 |
| fb_t2q_pairs2 | 178 | 0 | 13 | 0 | 95 |
| haasoscope_pro_max_test | 5794 | 14 | 282 | 0 | 955 |
| interf_u | 70 | 1 | 3 | 0 | 6 |
| orangecrab_ext_pll | 182 | 0 | 23 | 0 | 113 |
| qfn_csi_underpad_diff | 9 | 0 | 0 | 0 | 0 |
| qfn_diffpair_escape | 0 | 0 | 0 | 0 | 0 |
| qfn_interior_pads | 0 | 0 | 0 | 0 | 0 |
| qfn_underpad_coupling | 0 | 0 | 0 | 0 | 0 |
| tigard | 58 | 0 | 3 | 0 | 0 |
| ulx3s | 398 | 9 | 32 | 0 | 157 |
| watchy | 31 | 0 | 1 | 0 | 0 |
