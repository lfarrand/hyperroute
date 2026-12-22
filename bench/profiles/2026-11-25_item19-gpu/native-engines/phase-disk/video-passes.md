# Negotiation passes and second chance on video

StudyPC seconds are medians [minimum–maximum] of three HIP control runs. Counts come from two separate M4 Pro audits with identical copper and logical phase work. The bounded disk and cached rejection columns describe different candidates. A packed flag lookup uses a word shared with other cells in the same square.

| Phase | StudyPC seconds | Expansions | Cached via rejections | Packed cell flag lookups | Occupancy reads avoided by a neighbouring maximum |
|---|---:|---:|---:|---:|---:|
| negotiate 1 | 2.644 [2.630–2.750] | 20,046,706 | 1,843,334 | 0 | 0 |
| negotiate 2 | 6.055 [6.037–6.164] | 42,140,480 | 7,655,482 | 0 | 642,679,541 |
| negotiate 3 | 5.943 [5.884–5.992] | 39,479,879 | 7,110,881 | 0 | 642,272,437 |
| negotiate 4 | 5.703 [5.662–5.781] | 36,508,062 | 6,306,495 | 0 | 614,589,443 |
| negotiate 5 | 5.456 [5.453–5.499] | 35,563,865 | 6,016,556 | 0 | 606,449,107 |
| negotiate 6 | 5.277 [5.241–5.302] | 33,766,018 | 5,532,824 | 0 | 601,827,066 |
| negotiate 7 | 5.296 [5.232–5.379] | 33,545,236 | 5,492,506 | 0 | 586,428,346 |
| negotiate 8 | 5.108 [5.082–5.155] | 33,093,466 | 5,269,451 | 0 | 583,925,451 |
| negotiate 9 | 5.194 [5.059–5.225] | 32,611,433 | 5,228,215 | 0 | 574,721,302 |
| negotiate 10 | 5.454 [5.288–5.481] | 34,371,433 | 5,516,230 | 0 | 594,526,806 |
| negotiate 11 | 5.272 [5.122–5.287] | 33,287,721 | 5,298,468 | 0 | 585,797,649 |
| negotiate 12 | 5.388 [5.287–5.424] | 33,460,734 | 5,083,772 | 0 | 603,468,663 |
| negotiate 13 | 5.308 [5.244–5.391] | 33,288,825 | 5,068,404 | 0 | 610,449,689 |
| negotiate 14 | 5.514 [5.439–5.623] | 34,923,655 | 5,377,232 | 0 | 623,622,358 |
| negotiate 15 | 5.376 [5.338–5.827] | 34,618,249 | 5,295,295 | 0 | 606,611,807 |
| second chance | 21.405 [21.373–21.889] | 93,837,078 | 16,523,867 | 274,515,284 | 2,542,264,951 |

## Time available for the two phases

The existing project target is 41.997 s, one third of the paired scalar control median. For each StudyPC route, hold time outside negotiation and second chance fixed. Subtract that time from the target to find the time available for the two phases together.

| HIP control round | Whole route (s) | Negotiation + second chance (s) | Other time (s) | Available (s) | Required phase speedup |
|---:|---:|---:|---:|---:|---:|
| 1 | 122.593 | 101.520 | 21.073 | 20.924 | 4.85× |
| 2 | 119.548 | 99.763 | 19.785 | 22.212 | 4.49× |
| 3 | 120.636 | 100.649 | 19.986 | 22.011 | 4.57× |

[Original project target](../field-profile/video-phase-budget.json) · [All three control reports](../queue-replay/studypc-retained-pivot-timings.zip) · [Combined audit](m4-combined-checks.zip) · [Bounded disk audit](m4-bounded-neighbour-checks.zip)
