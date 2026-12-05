# Whole-route native GPU screen on StudyPC and the MacBook Pro

The opt-in C++ router sends frozen destination prices to the native GPU while CPU A* continues. Both machines ran the same current KiCad exports and project rules at one routing worker. The CPU control selected the scalar path in the same executable. Each timed interval included process start, device initialization, routing, synchronization and output. Both machines were available for normal use. All 36 timed sessions, routing counts, searches and expansions matched their paired scalar controls across machines. The Metal times below precede the explicit contraction fix described under “Metal rounding”. [Build and reproduction](../../../../experiments/native_gpu/README.md)

| Board | StudyPC CPU, s | RX 9070 XT HIP, s | M5 Max CPU, s | M5 Max Metal, s |
|---|---:|---:|---:|---:|
| video | 120.668 [120.365–121.583] | 120.997 [119.970–122.260] | 108.498 [106.507–108.957] | 108.372 [108.319–109.406] |
| StickHub | 1.233 [1.212–1.251] | 1.557 [1.533–1.575] | 1.017 [1.015–1.039] | 1.058 [1.058–1.081] |
| ecc83-pp | 0.039 [0.038–0.039] | 0.366 [0.346–0.368] | 0.012 [0.012–0.013] | 0.044 [0.043–0.240] |

Each cell gives the median and full range of three interleaved trials. The Mac harness resumed after five completed trials and revalidated those rows. Both GPU arms took longer on the two smaller boards. On video both machines' GPU and CPU ranges overlap. The original Vulkan via-occupancy comparison exercised a different operation and older archived inputs. [HIP trials](hip-timed.jsonl) · [Metal trials](metal-timed.jsonl) · [Original 51-trial comparison](../dynamic-vias/mac-transfer.md)

StudyPC used the Ryzen 9 9950X3D2, RX 9070 XT (gfx1201), Windows 11 build 26300, Radeon driver 32.0.32029.2010, Clang 23.1.6 and the existing TheRock prefix at C:/TheRock/build (10.2.0, HIP 7.16.26363-b2099a6b87). Its HIP module imports amdhip64_7.dll. The Mac used the 18-core CPU and 40-core GPU M5 Max, 128 GB, macOS 27.2.1 and Apple Clang 21.0.0. Large pages were requested on both machines and supported on Windows. The ROCm and Metal routing code was built from the sources in 259936c. [Windows build and input hashes](hip-settings.json) · [Mac build and input hashes](metal-settings.json)

## Route checks

Six dispatches per device matched the CPU bit for bit. During three additional complete HIP verification routes, every consumed GPU price was checked in the live router. Video consumed 37,956,451 prices from 7,135 batches, StickHub consumed 34,118, and ecc83-pp consumed zero in that verification run. KiCad 10.0.8 imported all three HIP and all three scalar sessions on the exact stripped input boards. Their connectivity, track length, via count and DRC metrics matched. Video connected 1,347/1,458 with 707 vias, StickHub 224/226 with 65 vias, and ecc83-pp 20/20 with zero vias. Each had zero new DRC errors. [Live verification rows](hip-verify.jsonl) · [KiCad metrics and input hashes](hip-kicad.json)

## Where video spends its time

Across the three StudyPC HIP runs, negotiation occupied 65.4–65.7% of whole-process time. The medians were 79.476 s for negotiation, 21.308 s for second chance, 9.697 s for cleanup and 9.598 s for endgame. Subtracting the entire measured negotiation phase from each run still leaves 41.277–42.328 s, above the 40.223 s target from the paired CPU median. The next profile therefore includes search costs during both negotiation and the later recovery phases. [Phase times for all 12 video runs](video-phase-samples.json)

## Profiling native GPU work

The separately instrumented builds routed the current video DSN to the scalar reference session with identical searches and expansions. The host clock covered initialization, packing, submission and polling. Device intervals cover every 32nd submission. A result can be consumed many times, and both the CPU and device can work concurrently.

| Complete video profile | HIP, staged | HIP, mapped host memory | Metal, shared buffers |
|---|---:|---:|---:|
| Initialization (ms) | 337.3 | 308.0 | 69.6 |
| Window packing (ms) | 177.0 | 202.1 | 152.9 |
| Submission (ms) | 65.8 | 59.5 | 133.1 |
| Completion checks (ms) | 19.2 | 16.5 | 3.8 |
| Batches submitted | 7,151 | 8,149 | 6,826 |
| Windows observing a ready batch | 2,740 | 4,245 | 2,512 |
| GPU prices consumed | 39,207,882 | 49,934,191 | 37,039,336 |
| Sampled device submissions | 224 | 255 | 214 |

Over the 224 staged HIP samples, stream events measured 19.23 ms for uploads, 19.68 ms for kernels and 19.98 ms for downloads in total. In the mapped build the GPU read and wrote coherent host memory directly; it spent 4.51 ms between kernel events over 255 samples. Interconnect access is included in that interval. Metal command buffers accumulated 2.43 ms across 214 samples. Sampled intervals include event or command-buffer overhead. On StudyPC the mapped build published results in 52.1% of submitted windows versus 38.3% with staging. The complete unprofiled routes measure whether this translates into a speedup. [Staged HIP profile](hip-profile-staged.json) · [Mapped HIP profile](hip-profile-mapped.json) · [Metal profile](metal-profile.json)

During a separate 45-second stack sample of the profiled Metal route (10 ms requested interval), 4,000 of 4,047 main-thread samples were within negotiation. The process-wide leaf counts included 1,725 in the main search-window function, 1,080 in radix-heap pop, 464 in via checks, and 12 in GPU window preparation. Idle system threads are present in the raw collapsed counts. The search-window and heap samples motivated an opt-in experiment on the controlling CPU thread. It handles two-key radix buckets directly and combines the membership-bit writes while redistributing larger buckets. The order of keys, including duplicates and lower-than-last insertions, is preserved.

On StudyPC, seven shuffled rounds compared the two C++ replays on the same saved windows. Each invocation warmed up, timed the second pass over the loaded data and checked both passes against the production trace, boundary flag and path. On the 30 first-pass windows, baseline median was 0.819 ms [0.801–0.892] and the new refill was 0.810 ms [0.777–0.830]. On 160 congested windows the medians were 11.865 ms [10.491–12.424] and 10.750 ms [10.001–12.766]. Both ranges overlap. The opt-in whole-router comparison uses the same HIP path in both builds. [All replay samples and input hashes](pc-refill-replay.json) · [Replay driver](refill_replay.py)


## Metal rounding

A full video route with live price verification exposed a one-ULP error on the M5 Max. With history 0, occupancy 9 and pressure bits `0x3f59999a`, the CPU produced `0x410a6666` while Metal produced `0x410a6667`. The initial six-batch test and the timed final-session comparisons both missed this case. The hardware regression now checks the captured input against the exact expected bits. Explicitly disabling multiply-add contraction inside the Metal kernel makes that regression pass. The staged HIP route on the same current video input already checked every price it consumed.

Two complete corrected Metal routes on the current video DSN verified every consumed price against the CPU. The standard heap checked 38,143,930 prices and the experimental refill checked 37,770,863. Both reproduced the canonical CPU session, 715,034,267 expansions, 37,011 searches and 1,347/1,458 connections. The standard build also reproduced both smaller CPU routes. [Corrected live verification](metal-strict-verify.jsonl)

## Staged and mapped HIP on StudyPC

The unprofiled executable rotated all three modes over three rounds at one worker with large pages. The table gives whole-process medians and full ranges in seconds. The PC was available for normal use. Reopening all 27 reports and sessions confirmed the canonical CPU route, expansions, searches and connection counts on each exact input.

| Board | CPU | Staged HIP | Mapped HIP |
|---|---:|---:|---:|
| ecc83-pp | 0.038 [0.037–0.038] | 0.372 [0.371–0.385] | 0.382 [0.381–0.391] |
| StickHub | 1.211 [1.176–1.228] | 1.594 [1.535–1.657] | 1.570 [1.544–1.619] |
| video | 121.882 [118.378–122.043] | 121.109 [119.058–121.993] | 120.722 [120.301–121.078] |

Mapped HIP supplied 48.2–50.1 million consumed prices on video, up from 36.1–37.6 million with staging. All three timing ranges overlapped. Both HIP modes took longer than CPU on each smaller board. An additional mapped HIP route with live verification checked all 48,815,387 consumed video prices. Its route and work matched the same KiCad-checked scalar reference. The 337 ms staged initialization profile motivates testing deferred device startup on short routes. [All timed rows](hip-memory-timed.jsonl) · [Binaries and inputs](hip-memory-settings.json) · [Mapped verification](hip-mapped-verify.jsonl)

A separate native HIP probe replays the exact priority-queue operations from these 190 windows. It tests sharing each pop across 32 Radeon lanes while keeping the CPU's priority and node order. [Cooperative queue experiment](queue-replay/README.md)

## Corrected Metal timings on the MacBook Pro

The M5 Max ran the corrected binary on the same three current exports. Each cell gives the median and range in seconds over three interleaved trials. All 18 saved sessions and reports reproduced the scalar references. The two video ranges overlap. Both smaller boards took longer with Metal. StudyPC and Mac timings measure complete processes on their respective hosts.

| Board | M5 Max CPU | M5 Max Metal |
|---|---:|---:|
| ecc83-pp | 0.012 [0.012–0.013] | 0.028 [0.027–0.052] |
| StickHub | 0.989 [0.985–0.989] | 1.014 [1.008–1.018] |
| video | 106.354 [106.088–106.477] | 106.484 [106.459–106.754] |

KiCad 10.0.8 independently imported all three corrected Metal sessions and all three mapped HIP sessions against the exact stripped boards. Every board's DRC, connectivity and copper metrics matched the scalar import, including zero new violations. [Metal trials](metal-strict-timed.jsonl) · [Mac binaries and inputs](metal-strict-settings.json) · [Metal imports](metal-strict-kicad.json) · [Mapped HIP imports](hip-mapped-kicad.json)

## Whole-route heap refill on staged HIP

Both builds ran the same HIP cost engine with one worker and large pages. Three interleaved rounds used the same three DSNs and project rules. Reopening all 18 sessions and reports reproduced the scalar hashes, searches, expansion counts and connections. Each video run performed 715,034,267 expansions. The PC was in normal use. Times are whole-process seconds from the Windows A/B harness.

| Board | Original heap median [range] | Refill median [range] |
|---|---:|---:|
| ecc83-pp | 0.478 [0.471–0.480] | 0.498 [0.494–0.501] |
| StickHub | 1.659 [1.646–1.761] | 1.693 [1.667–1.720] |
| video | 122.827 [121.957–123.820] | 123.465 [120.383–124.174] |

The video and StickHub ranges overlap. Refill took longer on ecc83-pp. The congested-window replay improvement did not resolve into a whole-route video gain. [Every trial, including phase counters](hip-heap-timed.jsonl.gz)

## Deferring native initialization

With deferred startup enabled on StudyPC, ecc83-pp and StickHub completed their verification routes without loading HIP. Video crossed the experimental ten-million-expansion threshold, opened the Radeon, and verified all 36,064,721 consumed prices against the CPU. All three sessions and work counts matched their independent scalar references. The separate timing screen rotates CPU, eager HIP and deferred HIP. On the Mac the native Release build passed all 354 tests, including the deferred activation boundary and physical Metal checks. [HIP verification rows](hip-deferred-verify.jsonl)

## Native Metal verification on all 29 current exports

The standard native Metal build on the M5 Max matched all 29 current one-worker CPU session hashes, routed counts, expansion counts and searches. Live verification checked 123,366,150 consumed prices across 23 boards. Six boards finished without consuming a device result. Each of the 29 Metal sessions was independently imported into its exact stripped board with KiCad 10.0.8. DRC, connectivity, track length and via count matched the corresponding scalar import on every board, with zero new violations. [All native route checks](metal-current-29-verify.jsonl) · [All KiCad imports](metal-current-29-kicad.json) · [Paired scalar references](../neighbour-packets/current-all-boards.md)

The initial launch refused to combine results from different executable hashes after the completed three-board worker restarted and rebuilt the host program. The full suite used a pinned copy of the rebuilt binary (including the optional deferred-start code, with eager startup selected) and the unchanged strict Metal module. All 29 routes were verified with this binary. The earlier three-board timing rows retain their original binary hash. [Full-suite hashes](metal-current-29-settings.json)

The correctness-only driver `current_suite.py <router> <engine> <current-export> <out>` checks each input, rule set, resulting session and work count against the saved current scalar controls. Use `--deferred` to check the opt-in threshold and `--resume` to revalidate finished rows. The StudyPC deferred HIP suite reuses its three completed verification routes and runs the remaining 26 on the same executable and module.

## Deferred HIP on all 29 current exports

The deferred Radeon build matched the scalar canonical copper, searches, expansions and routed counts on every board. All 29 independent KiCad 10.0.8 imports matched their corresponding scalar connectivity, track length, vias and DRC, with zero new violations. HIP opened on 14 boards and verified 106,303,610 consumed prices. The other 15 finished on the CPU. The three earlier verification routes and the remaining 26 used the same binary and module. [Route comparisons](hip-deferred-current-29-verify.jsonl) · [KiCad imports](hip-deferred-current-29-kicad.json) · [26 new raw rows](hip-deferred-current-26-raw.jsonl) · [Verification settings](hip-deferred-current-26-settings.json)

Three interleaved rounds on StudyPC in normal use, one worker and large pages, gave the following whole-process seconds, median [range].

| Board | CPU | Eager HIP | Deferred HIP |
|---|---:|---:|---:|
| ecc83-pp | 0.037 [0.035–0.037] | 0.389 [0.371–0.396] | 0.036 [0.036–0.036] |
| StickHub | 1.182 [1.159–1.184] | 1.523 [1.520–1.570] | 1.175 [1.169–1.179] |
| video | 118.741 [118.403–119.509] | 124.178 [121.208–130.686] | 119.673 [119.385–121.972] |

Deferral avoided HIP startup on the two smaller boards. The CPU and deferred ranges overlap on video. A 3× identical-output speedup remains open. [All 27 timing rows](hip-deferred-timed.jsonl) · [Inputs and executable hashes](hip-deferred-settings.json)

The completed 29-board comparison contains 261 timed routes. Reopening every report and session reproduced the work and copper of the paired scalar route. Deferred HIP and CPU ranges overlap on 22 boards. CPU had the lower range on six boards that activated HIP. The only board with a lower deferred range, lvds_converter_dualclk, completed before HIP activation. [All 29 medians, ranges, engine states and raw trials](hip-deferred-all-boards.md)

## Checking the heuristic once per queue entry

The Mac stack profile attributed 1,725 leaf samples to the fine search window. Inspection of its queue loop found that every ordinary pop decoded the grid location and checked the heuristic again. Each insertion already excludes nonfinite heuristic values. The goal box is fixed within a window. When a coarse or fine map becomes active, the router drains the old queue and rebuilds it using the new map, checking finiteness again before each insertion. The experimental host therefore tests the expanded flag first and decodes coordinates only for a live entry. It keeps the original priority, tie order, path costs and rekey behaviour.

An audit build evaluated the old expression at every ordinary pop and would stop on the first nonfinite result. The following are counts from a complete one-worker video route using native Metal on the M5 Max. Entries popped to drain the queue during rekeying are outside these counts.

| Active heuristic | Pop checks | Already expanded | Accepted fine expansions |
|---|---:|---:|---:|
| Goal-box octile | 950,558,756 | 440,223,072 | 510,335,684 |
| Coarse map | 137,032,903 | 56,903,344 | 80,129,559 |
| Fine map | 93,818,961 | 41,800,998 | 52,017,963 |
| Total | 1,181,410,620 | 538,927,414 | 642,483,206 |

Every lookup was finite. The accepted-pop fingerprint, fine expansions, windows, total expansions, searches, routed connections and session hash matched the independent scalar references on video, StickHub and ecc83-pp. The optimized build without audit instrumentation also reproduced all three routes and verified 38,054,518 consumed GPU prices on video. KiCad independently imported each optimized session into its exact stripped board and matched all scalar DRC, connectivity, track and via metrics, including zero new violations. The optimized native Release build passed all 354 tests. [Stage counts and expansion fingerprints](finite-pop-metal-audit.jsonl) · [Audit hashes](finite-pop-metal-audit-settings.json) · [Optimized route checks](finite-pop-metal-verify.jsonl) · [Optimized hashes](finite-pop-metal-settings.json) · [KiCad imports](finite-pop-metal-kicad.json)

Apply `finite_pop.py <isolated-source>` to the source at `a6ccee0` and build the native router. Add `--audit` when preparing a separate diagnostic build. Run `current_suite.py` on the current exports. The timing screen uses `experiments/native_gpu/bench.py <control-router> <inputs> <out> <engine> ecc83-pp StickHub video --compare-router <optimized-router> --resume`. Three interleaved rounds exercise both hosts on CPU alone and with the same native module. Settings pin both executable hashes and the common module hash. The count of removed source-level checks does not measure their cost after compiler optimization.

The audit then finished on the other 26 current exports using the same executable and Metal module. Across all 29 boards, it rechecked 4,709,106,815 ordinary pop heuristics. All were finite. The per-board ordered fingerprints matched the paired scalar traces for all 2,672,978,761 accepted fine expansions. The 2,036,128,054 remaining entries were already expanded. The router checked 122,688,808 consumed GPU prices and reproduced the canonical scalar copper and work counts on every board. Fresh KiCad 10.0.8 imports of all 29 audit sessions matched the corresponding scalar imports, including zero new violations. These are correctness and operation-count results. [Remaining 26 audit rows](finite-pop-metal-26-audit.jsonl) · [Pinned settings](finite-pop-metal-26-settings.json) · [All 29 KiCad imports](finite-pop-metal-29-kicad.json)

### Matched host-loop timings on the Mac and StudyPC

Each row gives whole-process seconds, median [full range] for three interleaved rounds. Control and candidate shared the same GPU module within a machine. Every session and work count matched the scalar reference on the same exported board and rules. StudyPC used large pages. macOS reported them unsupported. Both machines were available for normal use. After StudyPC restarted, the harness revalidated the first 35 trials and ran only the missing final video CPU control. Its 141.689 s stays in the range.

| Machine / board | Control CPU | Control GPU | Candidate CPU | Candidate GPU |
|---|---:|---:|---:|---:|
| M5 Max / ecc83-pp | 0.012 [0.012–0.012] | 0.041 [0.041–0.391] | 0.012 [0.012–0.014] | 0.043 [0.043–0.044] |
| M5 Max / StickHub | 1.009 [0.989–1.009] | 1.052 [1.038–1.077] | 1.001 [0.956–1.041] | 1.046 [0.992–1.070] |
| M5 Max / video | 107.360 [106.933–107.952] | 108.420 [107.682–108.492] | 106.762 [106.054–106.815] | 106.377 [104.994–107.263] |
| StudyPC / ecc83-pp | 0.037 [0.036–0.038] | 0.379 [0.365–0.415] | 0.037 [0.036–0.061] | 0.376 [0.374–0.423] |
| StudyPC / StickHub | 1.220 [1.168–1.240] | 1.557 [1.519–1.585] | 1.164 [1.135–1.169] | 1.532 [1.503–1.562] |
| StudyPC / video | 120.793 [119.221–141.689] | 119.807 [118.281–120.278] | 116.318 [114.231–119.888] | 118.841 [115.372–124.579] |

On video, removing the redundant check shortened both Mac medians against their corresponding controls, with separated ranges. The candidate CPU and candidate Metal ranges overlap. All corresponding StudyPC video ranges overlap. [StudyPC trials](finite-pop-hip-timed.jsonl) · [StudyPC settings](finite-pop-hip-timing-settings.json) · [Mac trials](finite-pop-metal-timed.jsonl) · [Mac settings](finite-pop-metal-timing-settings.json)

## Start-to-finish video profile

The full diagnostic measures CLI processing, every routing phase, native host work, every HIP stream submission and individual CPU calls. The graph keeps elapsed, cumulative and overlapping device time distinct. [Timing graph and measurement method](whole-profile/README.md)

## Fine-search goal-box cache

The CPU profile led to an isolated test of reusing weighted octile values across fine-search windows. Its audit checks the returned distance bits and the complete video route before the interleaved CPU and HIP timings. [Experiment and reproduction](octile-cache/README.md)

## Fine-search via destination prefilter

The next screen targets the most sampled search source line, the destination node load in the via prefilter. It checks exact layer masks and ordered fine-search heap keys before timing the specialized scan on StudyPC. [Experiment and reproduction](via-prefilter/README.md)

## Batching static via checks

A native Metal dispatch now resolves every site of a via class up front. The complete 29-board audit matched 1,214,089,979 live via checks and all scalar sessions. KiCad imported both arms on every board. The StudyPC four-arm screen compares scalar scanning, CPU preparation and ROCm preparation in the complete router. [Method, board table and raw evidence](via-owners/README.md)

## Reusing a rejected via across destination layers

On the video route, 143,597,920 of 624,642,704 destination scans visited a via site already known to reject the move in the current search. The optimized Metal route skipped those scans and matched the scalar copper and reported work. [Method and six checked routes](via-cached-reject/README.md)

## Exact indexed search within captured windows

On StudyPC a 32-lane GPU search recovered every accepted priority, path and early-stop result in 190 captured four-layer video windows. The one-worker CPU replay completed the congested batch in 12.387 ms at the median and the resident Radeon in 60.649 ms. The check and timing start with prepared, independently available windows. [Capture scope, ranges and raw evidence](indexed-search/README.md)

## Phase costs after via-field preparation

The exact Radeon video screen spent 41.013–41.394 s outside negotiation. The phase-labelled CPU diagnostic will show which instructions consume time in negotiation, second chance, endgame and cleanup. [Paired phase calculations and diagnostic](field-profile/README.md)

## Compact static via permissions

Reusing identical eight-site groups reduced the retained video owner tables from 32,548,360 to 3,319,236 bytes. Every decoded value matched the original field on all 29 inputs. [Per-board storage sizes, checks and route experiment](compact-owners/README.md)

### Live prefetch and exact unit-cost masks

An integrated GPU square predictor supplied 156 prices before demand in six selected M4 Pro video builds. A separate kernel tested a mask the router can use without predicting a path or goal. It identified a guaranteed scalar price for 15,559 of the 21,108 captured requests. The first figure measures live availability. The second measures coverage on saved inputs. [Live results and timing method](live-squares/README.md) · [Unit-cost predicate and raw replay](unit-masks/README.md)

Across the full video route, the minimum-cost and impassable-square checks together identified 114.23 million visits within coarse track scans that current masks could bypass. The first integrated candidate maintains hard occupancy during stamping and computes the static mask once per board. [Full-route work counts and source](unit-masks/README.md)

The fused Metal via fields now reproduce all 29 complete scalar routes and their KiCad imports. On StudyPC the separate board-wide track mask increased whole-video HIP time from 113.128 to 115.532 s across three interleaved trials per arm. A six-capture transfer study found that resident inputs still left a median 20.711 ms waiting for 86 synchronized HIP submissions. The next ordered search experiment groups the eight CPU planar bounds per expansion. Its three-board audit and release preserved every scalar route. [Mask experiments](unit-masks/README.md) · [Radeon batch timings](coarse-square-replay/studypc-residency.md) · [Planar bound audit](planar-lanes/README.md)

Both the Radeon packed coarse flags and the M4 Pro grouped planar bounds have matched the scalar result on all 29 boards. A separate Metal replay now keeps each lane's heap minimum private in the exact GPU search. It reproduced all 167,057 accepted priorities and paths on the 190 saved windows. The Radeon timing comparison is queued. [Packed flags](coarse-flags/README.md) · [Planar bounds](planar-lanes/README.md) · [GPU queue](indexed-search/README.md)

KiCad qualification is complete for the Radeon packed coarse flags and Metal grouped planar bounds on all 29 boards. On the M5 Max, fused via fields and the cache-writing shortcut took 99.330 s [99.312–99.892] for the exact video route versus 99.751 s [99.648–99.771] for dense owners. All 36 timing rows matched scalar. The timing ranges overlapped. [M5 fused results](unit-masks/m5-fused-timings.md)

On 190 captured windows, the Metal search now selects the full priority and tie-breaking node with a single lane-wide minimum for 166,699 of 167,057 accepted pops. Every path and ordered priority matched. A separate observer on the complete CPU-ordered video route found the encoding fit 638,645,765 of 642,483,206 accepted fine expansions (99.40%). The paired Radeon timing is queued. [Method, checks and raw measurements](indexed-search/README.md)

The indexed host queue reproduced the ordered priority and node of all 642,483,206 accepted fine expansions on a complete video route. The M5 Max planar-direction screen, a separate change, saved 0.400 seconds at the whole-video Metal median. A new queue rebuild scan removed 22,578,966 ordered removals during video heuristic changes while retaining exactly the same entries and complete scalar output. [Live ordered traces](indexed-search/README.md) · [Planar timing ranges](planar-lanes/m5-max-timings.md) · [Rekey scans and audit](rekey-scan/README.md)

The live host indexed queue matched the scalar expansion order on all 29 boards. A separate native GPU candidate initialized node state only on demand, reducing initializations from 5,362,424 to 438,997 across 190 video windows on the M4 Pro while preserving every accepted key and path. StudyPC timing is queued. [All-board checks](indexed-search/live-queue-all-boards.md) · [Device bitmap audit](indexed-search/README.md)
