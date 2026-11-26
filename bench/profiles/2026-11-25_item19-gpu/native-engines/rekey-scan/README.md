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
