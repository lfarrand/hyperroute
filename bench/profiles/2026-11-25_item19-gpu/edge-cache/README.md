# Precomputing clearance checks for forward A*

A complete video route asked the default-class edge cache 31,841,874 times and issued 1,868,071 exact CPU geometry queries. This experiment sends the static obstacles and the grid's edge-slot index to Vulkan once during preparation. For each directed edge near an obstacle, a GPU thread compares its endpoints against conservative inner and outer obstacle rectangles. A definite hit and all possible hits must agree on their owner, or two definite blockers must already make the edge impassable. An ambiguous result leaves the CPU cache entry unknown, so the ordinary exact query runs on first use. Holes and unsupported polygons have an outer bound only. The shader works on integer grid bounds computed on the CPU.

Three boards, one route worker, large pages requested, `cf53e5e`, Clang 23.1.6 Release. The PC was available for ordinary use. A separate verification route checked each certificate that the running router actually needed against an exact CPU query before accepting it for the measurements. Three rotated pairs of fresh processes followed. Every route produced the same session hash as the [KiCad-checked outputs](../native-via/kicad.json) and preserved expansions, searches and connections. The GPU times include preparing bounds, device startup, transfers, dispatch, filling the CPU cache, and the rest of routing. [PC samples](pc.jsonl)

| Board | Exact CPU queries in control | Queries answered by GPU certificate | CPU wall s, median [range] | GPU wall s, median [range] |
|---|---:|---:|---:|---:|
| ecc83-pp | 7,707 | 4,094 (53.1%) | 0.101 [0.039–0.101] | 0.248 [0.238–0.852] |
| StickHub | 102,101 | 18,705 (18.3%) | 1.292 [1.268–1.314] | 1.473 [1.417–3.738] |
| video | 1,868,071 | 647,704 (34.7%) | 118.354 [117.942–121.438] | 120.087 [119.019–121.284] |

The reduction in exact queries is reproducible. The video wall-time ranges overlap, and the two smaller boards took longer with the GPU. This is a screen of three boards. Its 3× video target remains unmet.

To reproduce, run `python integrate.py <separate-cf53e5e-source>` with the adjacent native-via directory present, compile `glslc -O edges.comp -o edges.spv`, and build that source tree in Release in `build`. From the directory containing the shader and `build/hyperroute.exe`, run `python route_ab.py <repo> <PC-input-capture> <new-output-directory> ecc83-pp StickHub video`. One shader thread writes eight directional slots for each near cell. The experimental buffer must fit the adapter's maximum storage buffer range.

## Which requested edges could the GPU answer in advance?

The M4 Pro capture records the actual cache endpoint, direction and exact geometry result for every default-class cache miss in one complete owner-field video route. Across 31,841,761 lookups, all 1,867,939 misses had distinct cacheable slots. The grid had 3,445 × 1,181 cells on four layers and 2,200,189 cells with edge slots. The route matched the independent scalar session, project rules, work counters and 715,034,267 expansions. [Demand trace, slot bitmap, report, settings and session](m4-video-demand.zip)

A native Metal kernel then evaluated the requested edges against conservative obstacle bounds. The host supplied all query locations in advance. The kernel received the board bins, shape bounds and owners, and the host compared its answers with the captured exact results after dispatch. Metal gave 647,371 definite answers (34.7% of misses), all correct. The remaining 1,220,568 would still require the normal geometry query. The route that performed the replay also reproduced the scalar session and work. [Every GPU result, verified route and pins](m4-metal-certificates.zip)

The table estimates the work of issuing a tile on first demand. The all-directions policy issues all eight directions of every cacheable cell in that tile. The single-direction policy issues one direction per tile when a request first uses that direction. Lead is measured in subsequent cache misses. It measures how early the router could issue work. A live implementation must also finish and deliver the result before use.

| Tile | Directions per issue | Slots offered | Certified later requests | Certified with lead ≥64 misses |
|---|---|---:|---:|---:|
| 4 × 4 | All eight | 8,549,896 | 607,036 | 463,799 |
| 4 × 4 | One | 4,985,215 | 467,499 | 257,004 |
| 8 × 8 | All eight | 12,563,864 | 628,796 | 517,014 |
| 8 × 8 | One | 8,573,333 | 559,252 | 381,072 |
| 16 × 16 | All eight | 15,916,352 | 639,889 | 561,304 |
| 16 × 16 | One | 13,830,776 | 604,285 | 476,432 |

For example, 104,703 distinct 4 × 4 tiles activated in the all-directions policy. Doubling tile width from four to eight adds 4,013,968 proposed slots for 53,215 additional certified requests with at least 64 misses of lead. The archive records all six policies at leads of 1, 64, 256 and 1,024. [Replay analysis](demand_tiles.py)

## Time spent on those misses

Three M5 Max video runs each sampled one miss per consecutive group of 32, using a different deterministic seed. The last group had three misses, giving 58,374 samples per run. The clock starts after the original cache lookup reports a miss and stops after the exact result is stored. Each sample contributes its block size times the measured duration. A second pair of adjacent clock reads estimates clock overhead. Every miss matched its saved endpoint, direction and exact owner in sequence. All three complete routes reproduced the scalar session and all non-time report fields. [Raw samples, three reports and sessions, binary pins and weighted totals](m5-miss-timings.zip)

| M5 Max estimated time per complete video, ms | Timed geometry and store, median [range] | Empty clock pair, median [range] | Difference per run, median [range] |
|---|---:|---:|---:|
| GPU certificate available | 29.572 [29.307–29.771] | 7.607 [7.278–7.626] | 22.029 [21.965–22.145] |
| Geometry still required | 98.317 [97.590–100.568] | 14.546 [14.360–14.700] | 83.618 [83.230–86.022] |
| All misses | 127.889 [126.897–130.339] | 22.172 [21.638–22.307] | 105.582 [105.259–108.167] |

Even with every definite answer ready at first use, this particular optimization addresses approximately 22 ms of measured CPU work on a roughly 100 s Mac video route. Scheduling, dispatch, transfer and installing the certificates would consume some of that budget. Sampling and clock calibration add uncertainty at this scale. Cache hits and wider-class clearance queries lie outside the timed interval. For this board the Mac measurements favour spending the next integration effort on the search frontier. The queued [StudyPC diagnostic](after-lazy.ps1) measures the same three seeds before making a project speed decision.

To reproduce the weighting, extract the original trace and certificates from the two M4 archives. Run `python3 time_evidence.py join video.edges.gz certificates.bin oracle.bin`, then `python3 time_evidence.py check oracle.bin samples-0.tsv checked-0.json 0` and repeat for seeds 1 and 2. The oracle hash is in the M5 timing archive.

### StudyPC geometry budget

Three complete field-enabled routes on the RX 9070 XT reproduced all 1,867,939 recorded default-class cache misses in order. Each run checked the original node, direction and owner against the oracle and reproduced the independent scalar session and all non-time work and phase fields. The stratified sample weights include the final three-miss block. The PC was available for normal use. Each cell gives the median and full range in milliseconds per complete video route. The last column subtracts the clock overhead within each run before summarizing. [All 175,122 samples, journals, sessions, reports and pins](studypc-miss-timings.zip)

| Misses | Timed geometry and store | Empty clock pair | Difference per run |
|---|---:|---:|---:|
| GPU certificate available | 47.491 [47.427–47.670] | 13.046 [12.822–13.366] | 34.605 [34.125–34.624] |
| Geometry still required | 202.548 [201.802–205.543] | 25.670 [25.268–26.272] | 176.534 [176.276–179.873] |
| All misses | 249.975 [249.293–253.213] | 38.717 [38.634–39.094] | 210.881 [210.659–214.497] |

Even if every existing GPU certificate arrived before demand, it would cover about 35 ms of measured geometry on a roughly two-minute StudyPC route. This budget excludes the original cache lookup, other classes of clearance query and the cost of preparing and delivering certificates.
