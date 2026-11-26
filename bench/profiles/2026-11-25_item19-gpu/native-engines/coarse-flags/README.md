# Terminal and neck flags for coarse square evaluation

The optimized StudyPC video profile contained 392 observations attributed to the call to `CoarseHeuristic::build` at `router_search.cpp:1086`. Resolving the recorded instruction addresses through their inline frames with the same pinned executable and PDB places 239 of those observations inside the via cost callback at `heuristic.hpp:213`. A further 196 observations across the route fell in the track square cost callback at line 201. These are exclusive callback counts from the same 7,818 observations. Both callbacks read terminal and neck flags from the 16-byte search-node array while scanning cells in a four-by-four square. Instruction samples locate the code but do not measure the latency of those flag loads. [Windows capture, phase markers and pins](../field-profile/studypc-video-profile.zip) · [All 1,348 unique address resolutions with inline frames](inline-symbols.jsonl.gz)

| Phase | Track square callback | Via square callback |
|---|---:|---:|
| Endgame | 37 | 52 |
| Second chance | 110 | 114 |
| Cleanup | 49 | 73 |

The experimental router prepares one 32-bit word per four-by-four square and layer, with a terminal bit and a neck bit for each cell. The coarse track and via scans load the word once per requested square that needs a scan. A cell's coordinates select its two bits. Occupancy, history, clipping, corridor checks, early returns and the order of frontier operations use the original implementation. The masks can also supply terminal and neck flags to future batched evaluations.

Each search context builds its words lazily when coarse search first needs them. The terminal and neck lists supply the bits. When either set of flags changes, the next coarse search clears the previously touched words and fills the new ones. This captures both normal routing and the separate explanation path. Storage is four bytes per layer-square plus one index per touched square and vector capacity. Net preparation and the extra storage are included in the whole-route comparison.

Use two fresh copies of the [dense owner-field experiment](../via-owners/README.md). Apply `python3 instrument.py SOURCE --audit` to the first and `python3 instrument.py SOURCE` to the second. In the audit build, every visited lookup that reaches the flag test checks both decoded flags against the original search node. Compile [check.cpp](check.cpp) with a C++20 compiler and run it to exercise every bit, duplicate marks, reset and resize. The standalone test passed with AddressSanitizer and UndefinedBehaviorSanitizer on the M5 Max.

The M5 Max job follows the coarse square demand diagnostic. It checks the audit and release routes on ecc83-pp, StickHub and video before timing the release candidate against the dense owner-field control. On StudyPC, [after-remaining.ps1](after-remaining.ps1) waits for the remaining cached-rejection timings. The [common driver](../via-cached-reject/study.ps1) performs three price-verified routes and 36 interleaved trials using the same HIP module in both arms.

To reproduce the inline attribution, extract the unique executable-relative addresses from the `pc` rows in `video.raw`. Send one hexadecimal address per line to `llvm-symbolizer --relative-address --inlining=true --output-style=JSON --obj=build/hyperroute.exe` on StudyPC with the matching PDB beside the executable. The two files' SHA-256 hashes must match the archived settings. Join each address to its original timestamp and phase, then count a callback once when its file and line occur in the frame list. External samples stay in the route total.

Both M5 Max executables completed ecc83-pp, StickHub and video with verified Metal pricing. The instrumented build agreed with the original node flags at each coarse lookup it checked. For all six runs the canonical copper, connectivity counts, searches, expansions and every non-time work counter matched the independent scalar baseline. The optimized video route retained 715,034,267 expansions and 37,011 searches. [Six complete sessions, reports, settings and device logs](m5-three-board-checks.zip)

Across 36 interleaved M5 Max timings, packed flags shortened the median complete video route by 0.654 s with CPU pricing and 0.859 s with Metal pricing. Both video comparisons had separated three-run ranges. The smaller boards had overlapping ranges in both modes. All sessions and non-time work matched scalar. These are measurements of the Mac hardware comparison. [Per-board medians, ranges and phases](m5-max-timings.md)
