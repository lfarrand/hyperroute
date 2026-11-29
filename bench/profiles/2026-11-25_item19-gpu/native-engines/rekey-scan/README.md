# Scanning the frontier when the heuristic changes

On video the original fine search changed its heuristic 991 times and drained 22,578,966 entries from its radix queue during those changes. It pops all current entries in priority order, filters out nodes already expanded, then sorts the surviving node indices and removes duplicates. At this point the router discards the old priorities. [Original complete-video observation](../indexed-search/m4-live-band-video.zip)

The private candidate walks the contiguous entries of the lower heap and all 65 radix buckets directly. It applies the same expanded-node filter and leaves the existing node sort, duplicate removal, queue clearing, heuristic evaluation and reinsertion in place. The change is confined to this rebuild. Regular A* pops still select the smallest full priority and node in the usual order. The audit walks the old frontier both ways at every live rekey and checks the sorted lists **with duplicates** before computing the new priorities. [Private source transformation](prepare.py)

An independent host test checked the visited keys against normal ordered removal on an empty frontier, the lower heap, bucket zero, higher buckets, duplicate priorities, and 200 seeded mixed push/pop sequences with clear and reuse. The test passed with address and undefined-behaviour sanitizers. [Host test](check_scan.cpp)

| M5 Max audit | Heuristic changes | Old entries visited | Unexpanded entries before duplicate removal |
|---|---:|---:|---:|
| ecc83-pp | 0 | 0 | 0 |
| StickHub | 10 | 10,640 | 10,135 |
| video | 991 | 22,578,966 | 17,175,244 |

The video frontier held a median of 5,083 entries at rebuild, ranging from 81 to 690,220. Both traversal orders gave identical surviving entries for all 991 rebuilds. The candidate removes the ordering work on these old entries. It still visits them and still sorts surviving node indices. [Counter validation](audit.py)

All three M5 Max audit routes and three release routes matched the independent scalar sessions and every non-time report and phase field with native Metal pricing. For the release, only the storage-order traversal runs at rebuild. The paired whole-route timing screens use the dense owner-field router as the control. StudyPC uses the same app-local nightly runtime for both arms. [Six complete routes, rekey logs, inputs and binary pins](m5-checked-routes.zip) · [Serialized StudyPC driver](../unit-masks/after-live.ps1)

On the M5 Max with Metal pricing the whole-video median went from 99.941 s [99.794–100.122] to 99.654 s [99.340–99.691]. With CPU pricing it went from 100.311 s [99.944–100.372] to 99.848 s [99.564–100.030]. The CPU ranges overlapped, as did both comparisons on the two smaller boards. All 36 sessions and non-time phase and work counters matched scalar. [Three-board hardware comparison and raw trials](m5-max-timings.md)

On StudyPC, all three HIP scan audits and all three release sessions matched scalar copper, input DSNs, project rules and every non-time work and phase field. The old and surviving entry counts at each of the 1,001 rebuilds across the three boards matched the M5 audit in order. Three fresh KiCad imports of the Radeon release sessions reproduced the scalar results, including connectivity, copper and zero new violations. [Six Radeon routes and per-rebuild logs](studypc-scan-checks.zip) · [KiCad imports](studypc-scan-kicad.json)

## Sorting the occupied bitmap words at a rebuild

The storage-order scan still sends every surviving occurrence to a comparison sort. A second experimental CPU implementation sets one bit for each surviving node. The first bit set in a 64-node word adds that word’s index to a list. The router sorts that shorter list, enumerates set bits in ascending order and clears each occupied word for reuse. This emits each node once, in the original order for computing and inserting its new priority. Each routing worker owns its own bitmap and allocates it on its first eligible rebuild. [Bitmap](rekey_bits.hpp) · [Router transformation](prepare_bits.py) · [Boundary, duplicate and reuse tests](check_bits.cpp)

| M4 Pro complete board | Rebuilds | Entries the scan sent to sort | Occupied word indices sent to sort | Unique nodes emitted in order | Bitmap bytes per active worker, excluding the index list |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 0 | 0 | 0 | 0 | 0 |
| StickHub | 10 | 10,135 | 1,401 | 9,533 | 33,336 |
| video | 991 | 17,175,244 | 895,684 | 11,991,763 | 2,034,280 |

The video bitmap reduced the number of entries submitted to the sort by 94.8%. It still inspected the old frontier, set bits and evaluated the new heuristic for every emitted node. The audit compared every emitted node, in order, against sorting and deduplicating the original entries. The audit and release routes on all three boards reproduced the independent scalar sessions and every non-time work and phase field with Metal pricing. Fresh KiCad 10.0.8 imports of all three release sessions matched scalar. [Six M4 routes, raw counts and pins](m4-bitmap-checks.zip) · [KiCad imports](m4-bitmap-kicad.json)

The paired StudyPC and M5 Max screens compare the bitmap release to the pinned storage-order scan release. This measures the incremental effect of changing how survivors are deduplicated and sorted. The M4 Pro release matched scalar on all 29 boards. The three M5 Max release checks also matched. Fresh KiCad imports of all 29 M4 release sessions matched the scalar connectivity and DRC counts on each board. [All 29 boards and exact route evidence](bitmap-all-boards.md) Before adopting the bitmap, account for its per-worker allocation and index-list capacity in the router’s thread memory budget. [StudyPC driver](../unit-masks/after-live.ps1)

The StudyPC storage-order scan finished all 36 trials. On whole video the CPU median went from 121.153 s [120.153–121.624] to 121.566 s [119.325–129.604]. With Radeon HIP pricing it went from 121.201 s [121.190–121.843] to 123.340 s [119.357–126.901]. The whole-route ranges overlapped on all three boards with either pricing backend. Each session and every non-time work and phase field matched scalar, including the 129.604 s CPU trial. [Per-board elapsed, preparation and negotiation ranges and all raw trials](studypc-timings.md)

In the M5 Max hardware comparison, the bitmap changed the whole-video CPU median from 98.670 s [98.103–98.748] to 98.172 s [97.945–98.253]. With Metal pricing it changed from 98.127 s [97.945–98.651] to 98.018 s [97.638–98.195]. All six board/backend pairs had overlapping whole-route ranges. All 36 reports and sessions matched scalar. [Three-board timings and all phase ranges](m5-bitmap-timings.md)

StudyPC's bitmap audit and release each reproduced all three scalar sessions with the pinned RX 9070 XT module and app-local nightly runtime. Each of the 1,001 rebuild records matched the M4 Pro audit in order, including the input frontier size, retained occurrences, unique nodes, occupied words and bitmap capacity. The release preserved every non-time phase and work field. Whole-route timing and fresh Radeon-session KiCad imports follow these six correctness checks. [Six Radeon sessions, audit logs, input manifest and pins](studypc-bitmap-six-checks.zip)

Fresh KiCad 10.0.8 imports of the three Radeon bitmap release sessions reproduced the independent scalar connectivity and DRC results on ecc83-pp, StickHub and video. All three had zero new violations. [Per-board results and session hashes](studypc-bitmap-kicad.json)

The StudyPC bitmap comparison against the storage-order scan finished all 36 trials. Video medians fell from 122.252 to 120.367 seconds with CPU pricing and 121.876 to 121.277 seconds with HIP. Both video ranges overlap. On StickHub the HIP median rose from 1.554 to 1.636 seconds, with all three candidate runs slower than the controls. Every timed session and non-time report field matched the scalar reference. [Per-board elapsed, setup and negotiation ranges](studypc-bitmap-timings.md)
