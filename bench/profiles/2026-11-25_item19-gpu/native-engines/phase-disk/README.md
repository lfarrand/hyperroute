# Negotiation and second-chance routing on video

On the median StudyPC HIP control run in the retained-pivot screen, the 15 negotiation passes took 79.276 s and second chance took 21.373 s. Together they used 83.4% of the 120.636 s process time. These are elapsed times from the same route. The comparisons below sum the 15 pass times separately for each trial and take the combined cost from that same trial. [End-to-end timeline](../queue-replay/video-routing-timeline.png) · [Original trial reports and sessions](../queue-replay/studypc-retained-pivot-timings.zip)

## Which changes have helped these phases?

Each screen used its own interleaved control and three video runs per arm on StudyPC. The full data include the three CPU and three HIP runs for each executable, the combined time, and process time. Several screens used different builds, runtimes or measurement periods. Their changes cannot be added to predict a combined speedup. [All trial values, medians and ranges](studypc-video-phases.json) · [Phase reader](phase_times.py)

<!-- phase table -->

| StudyPC video, HIP | Negotiation control (s) | Negotiation candidate (s) | Second chance control (s) | Second chance candidate (s) |
|---|---:|---:|---:|---:|
| [Dense via owners](../via-owners/studypc-timings.zip) | 80.743 [80.272–83.155] | 77.033 [76.569–78.548] | 22.357 [22.183–23.577] | 21.460 [21.109–21.568] |
| [Cached via rejection](../via-cached-reject/studypc-timings.zip) | 76.237 [75.583–76.344] | 75.594 [74.615–75.811] | 20.375 [20.334–20.646] | 19.920 [19.918–20.133] |
| [Packed coarse flags](../coarse-flags/studypc-timings.zip) | 74.829 [74.522–75.738] | 75.156 [74.855–75.253] | 21.332 [20.801–21.353] | 19.479 [19.408–20.232] |
| [Early planar bounds](../planar-lanes/studypc-early-bound-timings.zip) | 76.603 [75.669–77.974] | 73.898 [73.422–76.809] | 20.283 [20.127–22.599] | 20.466 [20.114–20.968] |
| [Grouped planar bounds](../planar-lanes/studypc-timings.zip) | 74.614 [74.367–78.958] | 78.673 [74.133–79.413] | 20.521 [19.293–21.265] | 21.642 [20.417–22.928] |
| [Retained radix pivot](../queue-replay/studypc-retained-pivot-timings.zip) | 79.276 [78.358–79.631] | 78.986 [78.822–79.927] | 21.405 [21.373–21.889] | 22.015 [21.687–22.590] |
| [Eight-key batch](../queue-replay/studypc-batch-refill-timings.zip) | 80.115 [79.402–80.178] | 80.310 [79.446–80.517] | 22.101 [22.085–22.108] | 22.283 [22.041–23.055] |

Dense via owners produced separated ranges in both phases. Packed coarse flags had a separated improvement in second chance, while their negotiation ranges overlapped. Early planar bounds lowered the negotiation median with overlapping ranges. The eight-key CPU batch gave overlapping HIP ranges in both target phases.

## Reducing the cost of checking occupancy under a via

In the field-enabled StudyPC profile, the innermost loop for the maximum copper occupancy under a via accounted for 318 of 5,102 active samples in negotiation and 102 of 1,408 in second chance. The old implementation takes the maximum across short horizontal spans in a disk. The branch also runs during second-chance searches that permit penalized occupancy. The profile is an independent complete video route. These sampling fractions locate the hot loop and do not measure time saved by changing it. [Counts by negotiation pass and second chance](studypc-profile-sites.json) · [Join against the original profile and inline symbols](profile_sites.py)

The new candidate computes row offsets once per via class. It decomposes each row into disjoint groups of eight, four, two or one adjacent 16-bit occupancy values. Each query reads the same cells, accumulates lane maxima and returns the largest. Only interior sites in negotiation and second chance use the new path, after the original cache, static legality and occupancy-block checks. Clipped disks, hard occupancy rejection and soft-margin multiplicity use their existing routines. The change runs on the CPU alongside the original GPU pricing. [Implementation](span_max.hpp) · [Isolated build preparation](instrument.py)

| M4 Pro video audit | Interior disk queries compared | Occupancy cells in their disks |
|---|---:|---:|
| Negotiation | 116,442,655 | 10,357,636,115 |
| Second chance | 35,162,012 | 3,129,124,248 |

The audit compared the new answer to the original scan for every eligible query. Negotiation pass one issued none. Both the audit and the release used the saved project rules and reproduced independent scalar copper and every non-time report and phase field on video, StickHub and ecc83-pp. Video retained 1,347 of 1,458 connections and all 715,034,267 expansions. A sanitized fixture checked noncontiguous rows, row widths 1–31, every possible position of the largest value and an empty reset. The timed StudyPC comparison uses the pinned nightly control and identical app-local HIP dependencies, with three runs per board, per arm. [Six complete routes, audit counts, source and binary pins](m4-audit-release.zip) · [Fixture](check.cpp) · [StudyPC driver](after-partition.ps1)

The release also reproduced the other 26 independent M4 scalar sessions and their non-time reports. Across all 29 boards the result preserved 2,927,274,208 expansions. All 29 fresh KiCad 10.0.8 imports matched scalar connectivity and DRC on the same stripped boards and rules, with zero new violations. [Work for all 29 boards](all-boards.md) · [Remaining 26 sessions and reports](m4-remaining.zip)

## Reusing a neighbouring disk in the same search

The original via cache already records the occupancy of a disk at a queried site for the current search generation. A disk that was empty certifies zero in the overlapping region when a neighbouring site is queried. The candidate checks the four axial neighbours in fixed order. At the first cached zero it scans only the portion of the current disk outside that neighbour. It uses the ordinary full scan on a miss. Eligibility requires an interior disk with positive radius in the same two phases, during soft occupancy pricing with a positive pressure. The original static, block, per-site and search-generation checks remain in place. [Fringe offsets and scan](zero_neighbour.hpp) · [Integration](zero_neighbour.py)

| M4 Pro video | Eligible disk queries | Known-empty neighbour | Cells in those full disks | Cells scanned on a hit | Reduction across all eligible cells |
|---|---:|---:|---:|---:|---:|
| Negotiation | 116,442,655 | 4,987,080 | 443,191,780 | 54,792,046 | 3.75% |
| Second chance | 35,162,012 | 1,120,484 | 99,719,096 | 12,324,926 | 2.79% |

Every certified value matched the full original maximum. On video, 686,320 negotiation hits and 151,992 second-chance hits found positive occupancy in the new strip. The audit and release matched independent scalar sessions and every non-time report field on ecc83-pp, StickHub and video. The percentages count logical occupancy-cell reads and exclude the neighbour-cache probes. The positive-maximum experiment below extends this check. [Six full routes, per-pass counts, device logs and pins](m4-zero-neighbour-checks.zip) · [Sanitized fixture](check_zero_neighbour.cpp)

The fixed-width candidate also passed its three M5 Max release checks against the original scalar routes and logical reports. [M5 release checks and build pins](m5-max-checks.zip)

Across three interleaved M5 Max Metal runs per arm, the fixed-width CPU disk scan moved whole video from 99.253 s [99.117–99.436] to 96.229 s [96.201–96.319]. Negotiation moved from 68.412 to 65.506 s and second chance from 16.039 to 15.830 s. Both phase ranges separated. In the CPU-only arms whole video moved from 99.468 to 96.602 s, also with separated ranges. Both StickHub whole-route comparisons favoured the candidate with separated ranges. The ecc83-pp Metal ranges overlapped. These 36 verified runs are the M5 hardware comparison. [All per-board phase medians, full ranges and original trials](m5-fixed-width-timings.md)

StudyPC completed three HIP audit and three release routes for the fixed-width scan. Every audit phase reproduced the M4 query and cell counts. All six sessions and logical reports matched scalar. All three freshly imported Radeon release sessions matched scalar connectivity and DRC, with zero new violations. [Six routes and pins](studypc-fixed-width-checks.zip) · [Three KiCad comparisons](studypc-fixed-width-kicad.json)

On StudyPC the fixed-width HIP video runs reduced negotiation from 81.889 s [79.982–82.482] to 79.200 s [79.180–79.490]. Second chance went from 22.561 s [22.079–22.761] to 21.823 s [21.125–22.694]. The within-run sum fell from 103.968 s [102.543–105.243] to 101.022 s [100.306–102.184]. Whole video moved from 125.988 s [123.238–126.025] to 123.455 s [122.001–123.636], with overlapping ranges. All 36 original reports and sessions across the three-board screen matched scalar. [Every trial and per-board ranges](studypc-fixed-width-timings.md)

### Using a positive neighbouring maximum

A neighbouring disk with cached maximum *M* bounds the occupancy of every cell in the overlap. The release first computes the exact maximum in the new strip. If that value reaches or exceeds *M*, it has the answer. Otherwise it checks common cells, starting near the centre, until it finds *M* or has scanned the full overlap. If no neighbour has a usable result it runs the original full scan. The per-worker cache already binds its value to the current search generation and the frozen occupancy for that search. Both the illegal-site sentinel and the potentially saturated occupancy value are excluded. [Bounded scan](bounded_neighbour.hpp) · [Private experiment preparation](bounded_neighbour.py)

| Full M4 Pro video audit | Original eligible occupancy-cell reads | Candidate occupancy-cell reads | Reads avoided | Additional neighbour records probed |
|---|---:|---:|---:|---:|
| Negotiation | 10,357,636,115 | 1,880,266,450 | 81.85% | 171,161,817 |
| Second chance | 3,129,124,248 | 586,859,297 | 81.25% | 49,488,097 |

The audit compared the proposed answer against the original scan at 114,438,059 negotiation sites and 34,200,505 second-chance sites with a usable neighbour. The remaining eligible sites pay for their cache probes and still scan the full disk. Candidate cell counts above include those misses, every strip cell and every common cell visited. The counts measure logical reads, with no conversion to memory traffic or seconds. The randomized fixture checked both implementations against independent full maxima for 2,560 combinations of disk shape, neighbouring direction and occupancy, including unusable cache records. [Sanitized fixture](check_bounded_neighbour.cpp) · [Read accounting](neighbour_budget.py)

Both the audit and the release reproduced the original copper and every non-time work and phase field on all three M4 Pro boards. The separate StudyPC screen measured the four interleaved CPU and HIP arms against the same pinned dense-owner control as the fixed-width experiment. Each set of 36 trials records negotiation, second chance, their within-trial sum and the whole route. [Six complete audit and release routes](m4-bounded-neighbour-checks.zip) · [Video cell and probe counts](video-neighbour-reads.json) · [StudyPC launcher](after-partition.ps1)

The remaining 26 M4 Pro release routes also matched the independent scalar sessions, all logical report fields and saved project rules. The full set of 29 preserved 2,927,274,208 expansions. All 29 fresh KiCad 10.0.8 imports matched the independent scalar connectivity and DRC, with zero new violations. The three M5 qualification routes also matched every non-time field. [Fresh KiCad imports](m4-bounded-neighbour-kicad.json) · [M5 checks and pins](m5-bounded-neighbour-checks.zip) · [Per-board results](bounded-neighbour-all-boards.md) · [Remaining sessions, phase reports and pins](m4-bounded-neighbour-remaining.zip)

In the M5 Max hardware comparison, the whole-video Metal median fell from 99.241 s [98.697–99.391] to 94.522 s [93.939–94.697], a 4.75% reduction. Negotiation fell from 68.361 to 64.297 s and second chance from 16.007 to 15.332 s. Summing both phases within each run gave 84.391 s [83.919–84.531] for the control and 79.629 s [79.168–79.813] for the candidate. The CPU-only video median fell from 99.573 to 94.762 s. StickHub also improved in both whole-route comparisons with separated ranges. Both ecc83-pp ranges overlapped. All 36 sessions and logical reports matched scalar. The shortcut changes the CPU occupancy check in both arms. [Every board, phase, median, full range and raw trial](m5-bounded-neighbour-timings.md)

The M5 time saving was concentrated in later negotiation passes. Summed inside each Metal run, passes 2–15 fell from 66.102 s [65.724–66.270] to 62.021 s [61.680–62.203]. Pass one had no eligible occupancy scans and its timing ranges overlapped. The StudyPC comparison covers all 29 boards. Its queued extension uses the original pinned three-board binaries for the other 26 boards, with three interleaved runs per arm. [StudyPC driver](../planar-lanes/remaining-early-bound.ps1)

The three Radeon audit and three release checks matched the original scalar sessions, DSNs, rules and all non-time fields. All per-phase query, hit, fringe and common-cell counts matched the M4 audit. All three fresh KiCad imports of the Radeon releases matched scalar connectivity and DRC. [Import records](studypc-bounded-neighbour-kicad.json) · [Six Radeon checks and pins](studypc-bounded-neighbour-checks.zip)

Across the 36 StudyPC trials, the bounded scan reduced HIP video negotiation from 79.920 s [79.809–80.488] to 76.363 s [75.263–78.651] and second chance from 22.016 s [21.944–22.548] to 21.417 s [21.216–21.690]. Their within-trial sum fell from 102.432 s [101.825–102.468] to 98.053 s [96.480–100.069]. HIP whole-video time was 122.536 s [121.905–122.555] and 119.230 s [117.214–123.068], with overlapping ranges. CPU-only whole video fell from 123.142 s [123.007–128.593] to 116.874 s [115.214–117.018]. Every scalar session, logical report and non-time phase field matched. This three-board screen precedes the 26-board extension using the same images. [Every trial and per-board medians and ranges](studypc-bounded-neighbour-timings.md)

## Combining cached via rejection and packed coarse flags

Two earlier StudyPC screens improved whole-video HIP time with separated ranges. Cached rejection skipped destination-layer scans at sites already known to reject a via. Packed flags replaced scattered reads of terminal and neck flags with reads from one 4×4 square. The combined candidate enables both in the dense-owner build. Its diagnostic checks each packed flag against the original node and runs the original via test at every predicted rejection that has a candidate destination. Per-worker counts are collected at phase boundaries. [Combined build](combined.py) · [Original via experiment](../via-cached-reject/README.md) · [Original flag experiment](../coarse-flags/README.md)

| M4 Pro video, complete audit | Sites entering the via destination scan | Scans the release can bypass | Of those, scans that would call via_check | Track-cell flag lookups packed | Via-cell flag lookups packed |
|---|---:|---:|---:|---:|---:|
| Negotiation, 15 passes | 485,319,054 | 82,095,145 | 51,387,930 | 0 | 0 |
| Second chance | 60,455,144 | 16,523,867 | 11,593,494 | 85,337,254 | 189,178,030 |

Only the via shortcut fired during negotiation on this route. Second chance exercises both changes. Its packed counts describe cell lookups served from a packed word, which the callback can reuse across the square. The audit reconciles all phases with the independently recorded full-route via totals. The StudyPC comparison uses the pinned dense-owner control and identical nightly HIP dependencies. The M5 Max comparison uses the previously verified packed-flags control to isolate the incremental effect of cached rejection on that machine. Each comparison measures negotiation, second chance, their within-run sum and the whole route. [Count checks](combined_counts.py) · [StudyPC driver](after-partition.ps1)

Both combined builds matched the independent scalar sessions, searches, expansions and all non-time phase and work fields on ecc83-pp, StickHub and video. The video release routed 1,347 of 1,458 connections in 715,034,267 expansions. All six Radeon audit and release routes also matched the independent scalar session and every non-time field. On each of the three boards every per-phase count agreed with the M4 audit, including the 82,095,145 negotiation and 16,523,867 second-chance rejected sites on video. Fresh imports of all three Radeon release sessions matched scalar connectivity and DRC. StudyPC timing is underway. [Three Radeon KiCad records](studypc-combined-flags-kicad.json) · [Six M4 routes, phase audit and pins](m4-combined-checks.zip) · [Six Radeon routes, phase counts and pins](studypc-combined-flags-checks.zip)

Passes 2–15 took 76.632 s [75.608–77.000] on StudyPC when summed within each control run. They accounted for all 8.477 billion negotiation occupancy reads that the neighbouring bound avoided. Each of those passes also had at least 5 million cached via rejections. Pass one took 2.644 s [2.630–2.750] and had no eligible disk scans. [Per-pass times and operation counts](video-passes.md) · [Reproduce the join](video_passes.py)

The other 26 combined release routes on M4 Pro also matched scalar copper and all non-time fields. The 29-board total was 2,927,274,208 expansions. All 29 fresh KiCad 10.0.8 imports matched scalar connectivity and DRC, with zero new violations. Three M5 release checks also matched scalar. [KiCad comparisons](m4-combined-kicad.json) · [M5 checks and image pins](m5-combined-checks.zip) [Combined release on all 29 boards](combined-all-boards.md) · [Remaining sessions, reports, device logs and pins](m4-combined-remaining.zip)

On the M5 Max, adding cached via rejection to the packed-flags control reduced median whole-video Metal time from 98.758 s [98.510–103.622] to 97.526 s [96.627–97.742]. Negotiation fell from 68.512 to 68.080 s and second chance from 15.657 to 15.440 s. Their within-run sum fell from 84.168 s [83.846–87.888] to 83.520 s [82.768–83.733]. CPU-only video also improved with separated whole-route ranges. StickHub’s CPU runs were slower with the shortcut, while its Metal ranges and both ecc83-pp ranges overlapped. All 36 runs matched independent scalar copper and logical work. [Per-board ranges, individual video times and original trials](m5-combined-flags-timings.md)

## Reusing terminal bounds when forming negotiation batches

For each candidate net, the batch scheduler rebuilds an axis-aligned box by visiting its terminal nodes. The box can be shared by every batch that considers that net. The private release constructs it after pad, neck, escape and existing-copper terminals are finalized. It still inflates the box and widens it for the current global route at each use. Worker threads only read the saved coordinates. The audit recomputes the original box on each call, including worker clipping calls, and compares all four coordinates. [Build preparation](terminal_box.py)

| M4 Pro board | Batch candidate windows examined | Terminal visits in original batch selection | Boxes prepared | Terminal visits in new setup |
|---|---:|---:|---:|---:|
| ecc83-pp | 66 | 49,102 | 9 | 5,464 |
| StickHub | 3,358 | 7,946,202 | 45 | 37,424 |
| video | 244,555 | 995,129,168 | 371 | 711,223 |

All counted batch-selection calls occurred during negotiation. Second chance made none. Each of video's 2,619 batches accepted fewer than the 32-net cap. With the original 256-net lookahead, the count examined by each batch is therefore the smaller of 256 and the number of remaining nets. Replaying the earlier full-video batch trace in order independently predicted every pass's query count. The terminal visits above exclude additional calls to clip workers. In the archived StudyPC profile, 110 of 5,102 negotiation samples included the terminal loop at line 149 in their inline stack. The number of terminal visits measures the loop's work; StudyPC's paired phase and whole-route timings will measure its cost. [Audit and independent batch reconciliation](terminal_counts.py) · [Original full-video batch trace](../indexed-search/m4-video-batches.zip)

Both audit and release reproduced the independent scalar sessions and all non-time phase and work fields on ecc83-pp, StickHub and video. The video runs retained 1,347 of 1,458 connections and 715,034,267 expansions. [Six M4 Pro routes, per-pass counts, source and executable pins](m4-terminal-box-checks.zip)

The other 26 M4 Pro release routes matched every scalar session and non-time report field. Together the 29 boards preserved 2,927,274,208 expansions. All 29 fresh KiCad 10.0.8 imports matched scalar connectivity and DRC. All three M5 release checks matched scalar copper and phase work. [KiCad records](m4-terminal-box-kicad.json) · [M5 checks, device logs and pins](m5-terminal-box-checks.zip) [Per-board checks](terminal-box-all-boards.md) · [Remaining sessions, phase reports and device logs](m4-terminal-box-remaining.zip)

In the 36-run M5 Max terminal-box screen, median Metal negotiation on video moved from 67.678 to 67.291 s and second chance from 15.779 to 15.929 s. Their within-run sum moved from 83.457 s [83.259–84.224] to 83.528 s [83.125–83.593]. Whole video moved from 98.092 s [97.927–98.979] to 98.286 s [97.785–98.847]. Each of those Metal ranges overlapped. [All trials and per-board ranges](m5-terminal-box-timings.md)

## Where to look for a twofold phase improvement

On the 120.636 s reference route, halving negotiation and second chance individually means 39.638 s and 10.687 s. Holding the other 19.987 s fixed gives about 70.312 s end to end. Improving a path that occupies 75% of a phase would require a threefold speedup on that path to halve the phase. Active instruction samples and expansion counts locate candidates; the thresholds below need direct elapsed-time measurement.

The original 22,410 fine-window traces give a practical selection rule for long searches. At 8,192 completed fine expansions, a worker can identify a continuing search without knowing its final length. The table counts only work beyond that threshold. The last column instead ranks windows by their **final** size as a diagnostic.

| Phase | Fine expansions | Continuing windows / all windows | Expansions after 8,192 | Share | Largest windows containing half the work |
|---|---:|---:|---:|---:|---:|
| Negotiation | 498,241,676 | 6,330 / 19,225 | 428,844,982 | 86.07% | 886 |
| Second chance | 62,970,539 | 358 / 1,150 | 58,534,188 | 92.95% | 20 |

The StudyPC diagnostic measures elapsed time at entry, at the next accepted pop after 8,192, and at exit, including early exits. It times coarse-heuristic activation separately inside the window and the suffix to prevent double counting. Three interleaved CPU and HIP video runs per arm use one worker and save each window record. The two paths worth testing on the long windows are a cache-local CPU representation of fine-node and layer state, and a resident device frontier that can complete many exact ordered pops per submission. Charge the latter for preparing inputs, transferring live state, running the search, and recovering the path. Start with the windows where *elapsed time* concentrates; compare to the same CPU search and check every accepted key. [Expansion counts and thresholds](video-long-windows.json) · [Trace analysis](long_windows.py) · [StudyPC clock instrumentation](window_clock.py) · [Queued driver](after-bounded-all29.ps1)

A full M4 Pro route rebuilt and restored the active fine-search state in every one of the 6,688 continuing windows. All 22,410 ordered traces and the complete scalar session matched. A sparse one-way representation of the node records and queue keys totalled 3.132 GB in negotiation and 0.152 GB in second chance. A placement rule based only on the last completed search with the same net and bounds identified 5,033 long negotiation windows in advance, with 411 short starts. Starting those predicted windows on the device would avoid 2.489 GB of mid-search state transfer, with board preparation, packing, dispatch, compute and return costs still to measure. [Handoff counts, chronological prediction and original trials](frontier-handoff.md)

A native Metal prototype then used this entry rule in live negotiation. It constructed the graph from the current board and let Metal return the path, window-edge flag and expansion count for four searches. The integrated checks matched all 161,105 accepted keys and all four path lengths. Separate frozen replays matched every path node. The completed route reproduced all 22,410 ordered window digests and canonical copper. Eager graph construction increased four work counters, so the prototype fails the full work-equivalence gate. A separate device audit found that these searches consumed 24.44% of the distinct prepared graph words. Replaying the four graphs with unused fields corrupted preserved every ordered key and path. [Four live dispatches, counter differences and independent replay](long-entry.md)

### Does moving layer records closer together help the long searches?

A full M4 video route recorded logical node-record references from the fine loop in three long negotiation windows and three long second-chance windows. Each selected window contained the midpoint of an expansion-weighted stratum of searches exceeding 24,576 expansions in that phase. Their net, bounds, expansion count and SHA-256 over the full ordered pop stream matched the earlier radix trace. The whole session and non-time report matched the independent scalar route.

Interleaving all four layers at each site increased modeled 48 KiB fills in every sample. Keeping layers separate and packing 2×2 planar cells into each 64-byte line produced a different pattern. Across the three negotiation slices it increased modeled fills from 49,017 to 60,540 (+23.5%); across the three second-chance slices it reduced them from 91,148 to 79,356 (−12.9%). This is a node-table-only model using 709,557 measured references. It excludes address calculation and other router traffic. In twelve further disjoint windows, per-layer 2×2 packing reduced modeled 48 KiB fills in all six second-chance slices (155,665 → 134,206), but only two of six negotiation slices (110,694 → 114,044 in total). The private integrated experiment selects this layout only for second chance, retains all logical IDs and charges both conversions to the phase. [Each original window, layout and raw capture](video-node-locality.md)

The integrated release stores four adjacent cells from one layer in each 2×2 tile during second chance. It copies the current node records into a padded table on entry and copies them back before the phase ends. Parent IDs and heap keys retain their original logical numbering. Video temporarily uses 16,292,688 extra 16-byte records (248.6 MiB), in addition to its original table. The six M4 audit/release routes matched all scalar sessions and non-time phase fields on three boards. All 1,150 video second-chance windows reproduced every archived ordered-key digest, covering 62,970,539 accepted keys. The queued StudyPC screen will include both conversions and address arithmetic in elapsed time. [Audit and release results](m4-chance-tiles-checks.zip) · [Integration](chance_tiles.py)

The other 26 M4 Pro releases also matched their independent scalar sessions and complete non-time reports. Together the 29 boards retained 2,927,274,208 expansions. All 29 fresh KiCad imports matched scalar connectivity and DRC, with zero new violations. The three M5 release checks matched scalar and reproduced the M4 allocation sizes. [KiCad comparisons](m4-chance-tiles-kicad.json) · [M5 checks and pins](m5-chance-tiles-checks.zip) [All 29 boards](chance-tiles-all-boards.md) · [Remaining sessions, logs and pins](m4-chance-tiles-remaining.zip)

On the M5 Max, the tiled layout increased second-chance time on video in both configurations. Metal went from 16.046 s [16.027–16.147] to 17.885 s [17.804–17.903], including conversion and indexing. The two-phase sum rose from 84.662 s [84.515–84.766] to 87.002 s [86.725–87.106], and whole video from 99.702 s [99.402–99.739] to 102.045 s [101.754–102.140]. The six second-chance cache models on held-out windows predicted fewer node-table line fills, but the integrated implementation took longer on this hardware. StudyPC qualification remains queued. [All 36 M5 trials and per-board ranges](m5-chance-tiles-timings.md)

The queued StudyPC window clocks will test whether long searches contain enough elapsed time to halve these phases. For each run the reader reconciles all 22,410 window identities and counts with the archived video trace, removes nested coarse setup from the time after 8,192 pops, and computes the speedup that remaining interval would need. If a phase spends half its time or less there, speeding up that interval alone cannot halve it. [Clock reconciliation and budget](window_budget.py)

## Skipping an empty via destination scan

The StudyPC source line that tests the destination generation had 349 of 5,102 active negotiation samples and 70 of 1,408 second-chance samples. Within one fine search the static restrictions stay fixed and a seen destination's best path cost can only fall. If the original scan found no destination at source cost *g*, it will also fail at an equal or higher source cost. A different source layer can use that certificate because the previously omitted origin already had cost *g*. The release requires a nonnegative via step and the original nonnegative-history bound. It records the lowest failed source cost and its search generation. Each worker's site record grows from 8 to 16 bytes and the generation mark clears on wrap.

| Full M4 video audit | Eligible scans | Certified by prior empty scan | Certified by largest seen layer cost | Union | Union also rejected by prior occupancy cache |
|---|---:|---:|---:|---:|---:|
| Negotiation | 485,319,054 | 43,603,445 | 57,033,602 | 60,940,223 | 6,114,141 |
| Second chance | 60,455,144 | 6,799,628 | 8,836,474 | 9,817,597 | 1,527,095 |

The audit ran the original scan on every prediction. Each certified scan had no candidate, and every phase's scan count matched the independent combined-flags audit. Computing the second bound required additional layer-state reads after the original offers. The release implements just the prior-empty test, which reuses a failure already observed. Its ecc83-pp, StickHub and video sessions and full non-time reports matched scalar. Routing speed remains to be measured on StudyPC. [Source](via_dominance.py) · [All video audit counts and logs](m4-video-via-dominance.zip) · [Three release checks](m4-via-empty-release.zip)

The remaining 26 M4 release routes also preserved the independent scalar sessions, all phase work and project rules. The 29-board total was 2,927,274,208 expansions. All 29 fresh KiCad imports matched independent scalar connectivity and DRC, with zero new violations. All three M5 release checks also matched scalar. [KiCad records](m4-via-empty-kicad.json) · [M5 checks and pins](m5-via-empty-checks.zip) The StudyPC three-board timing comparison follows the six long-window diagnostic runs, using the same dense-owner control as the other phase screens. [All-board release checks](via-dominance-all-boards.md) · [Remaining 26 sessions and pins](m4-via-empty-remaining.zip)

On M5 Max, skipping a previously empty destination scan gave overlapping Metal video ranges. Negotiation moved from 68.533 to 68.468 s, second chance from 16.080 to 16.149 s and their within-run sum from 84.667 s [84.338–84.683] to 84.608 s [84.023–84.618]. Whole video moved from 99.566 s [99.251–99.580] to 99.513 s [98.949–99.623]. CPU-only whole video moved from 99.617 s [99.497–99.712] to 99.959 s [99.707–100.000]. The StudyPC screen remains queued. [All 36 hardware-comparison trials](m5-via-empty-timings.md)
