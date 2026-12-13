# Replaying the exact A* priority queue on the Radeon

The CPU heap accounted for 1,080 leaf samples during a 45-second sample of a video route. This experiment tests whether 32 Radeon lanes can share the work of choosing the next exact priority key. Each HIP block owns one captured search window. It deals pushes among lane-local binary heaps, reduces their minima across the wave and removes exactly one key. A duplicate minimum is removed from the lowest matching lane. The block checks every pop against the captured 64-bit priority and node, including stale entries. It keeps the order of pushes and pops at every search decision.

The input contains the operations from a completed CPU replay. The CPU replay first verifies the production expansion fingerprint, touched-edge flag and recovered path. Supplying future pushes from that trace makes this a queue microbenchmark. A live implementation would have to generate the next pushes from the current expansion on the device. First-pass and congested windows are separate batches. Putting all captured windows on the device at once measures an optimistic level of concurrency.

Build the existing forward replay with `-DHR_RECORD_QUEUE -std=c++20 -O3 -ffp-contract=off -Isrc`. Pass the output trace as its first argument and the windows in filename order. Send a single `run` line to stdin. The [window digests](../pc-refill-replay.json) identify the 30 first-pass and 160 congested inputs. These generated traces use little-endian words.

| Trace | Pushes | Pops checked | SHA-256 |
|---|---:|---:|---|
| First pass | 71,291 | 25,362 | `c0f8f042c180f128ce91ffdfecdf7f68281ee944c9f72e8f6437bf7b71724e24` |
| Congested | 552,614 | 268,104 | `4874db537583907baa10aac749d26dee2bb4cebfbb2bb26b1465fdacc11ba8cd` |

On StudyPC, compile `wave.hip` with TheRock's AMD Clang, `-x hip --offload-arch=gfx1201 -std=c++20 -O3 -ffp-contract=off`, the router's `src` include directory and the HIP runtime library. Run `python screen.py queue.exe first_pass.hrq first-pass.jsonl`, then repeat for the congested set. Round zero warms each variant. Seven shuffled rounds time the production CPU radix heap, one GPU lane with a binary heap, and 32 cooperating GPU lanes. The harness loads each trace and allocates scratch once. Each GPU measurement covers launch, the kernel, synchronization, and readback of one verification status per window.

## First StudyPC screen

Every pop matched in every warm-up and measured replay. The RX 9070 XT used TheRock at `C:/TheRock/build`, targeting gfx1201. The PC was available for normal use. Times are milliseconds per complete resident trace set, median [range] of seven shuffled rounds.

| Video windows | CPU radix heap | One Radeon lane per window | 32 cooperating lanes per window |
|---|---:|---:|---:|
| 30 first-pass | 0.428 [0.403–0.531] | 22.615 [17.865–27.539] | 14.201 [12.982–16.851] |
| 160 congested | 4.674 [4.510–4.916] | 52.156 [44.938–64.450] | 39.854 [34.845–48.690] |

Cooperation improved both GPU medians. The GPU ranges separated on the first-pass trace and overlapped on the congested trace. The CPU was faster on both. The first version kept all lane heaps in device global memory. Replaying the same deal on the host found that the largest individual lane heap reached 203 entries on the first-pass set and 223 on the congested set. The follow-up `--local-memory` screen keeps the first 32 or 256 entries per lane in on-chip shared memory, with global overflow. This uses 8 or 64 KiB per block. [First-pass trials](rx9070xt-first_pass.jsonl) · [Congested trials](rx9070xt-congested.jsonl)

## On-chip heap replay

Seven shuffled rounds gave the following milliseconds, median [range]. Every round checked the 25,362 first-pass pops and 268,104 congested pops.

| Video windows | CPU radix heap | Global heap | 32 on-chip entries/lane | 256 on-chip entries/lane |
|---|---:|---:|---:|---:|
| [30 first-pass](rx9070xt-lds-first_pass.jsonl) | 0.403 [0.397–0.408] | 14.832 [13.325–18.384] | 13.464 [11.635–15.938] | 12.808 [10.926–14.809] |
| [160 congested](rx9070xt-lds-congested.jsonl) | 4.430 [4.405–4.453] | 40.573 [33.322–64.146] | 37.084 [31.051–59.498] | 37.023 [29.794–54.860] |

The on-chip variants reduced both GPU medians. All three GPU ranges overlap within each suite. The exact priority queue remained faster on the CPU in these captured traces.

## How many stale entries could a GPU discard together?

A candidate exact queue could inspect a sorted group of keys against the current expanded flags. It can discard the stale prefix and return the first live key. Inspecting a larger key after expanding that node would require fresh state because the expansion may reopen its destination. The following replay treats each such prefix plus its live key as one group. It counts an ideal inspection of up to 4, 8 or 32 keys as one step and charges additional steps for longer groups.

| Captures | Serial pops | Stale pops | Steps at width 4 | At width 8 | At width 32 |
|---|---:|---:|---:|---:|---:|
| 30 first-pass | 25,362 | 10,931 | 16,925 | 15,604 | 14,647 |
| 160 congested | 268,104 | 115,478 | 176,391 | 163,461 | 154,814 |

The longest congested group held 766 stale keys and one live key. Width 8 eliminated 104,643 serial decisions on this trace. Width 32 eliminated a further 8,647. Delivering sorted keys, consulting live node state and retaining unconsumed keys still cost work on the device. These counts estimate the available grouping before paying those costs.

The replay reconstructs each queue from its pushes, checks every pop against an independent minimum heap, clears a destination's expanded flag on improvement, and matches the live CPU's accepted count and ordered node/priority fingerprint for each of the 190 windows. Run `stale_prefix.py <first_pass|congested> <trace.hrq> <capture-directory> <new-output.json>` with the traces described above. [First-pass groups by window](stale-first_pass.json) · [Congested groups by window](stale-congested.json)

## Keeping the larger key as the radix pivot

The StudyPC whole-video profile attributed 14.2% of active-thread samples to radix pop. When the lowest occupied radix bucket holds two keys, the candidate returns the smaller one and puts the survivor directly in bucket zero. Both keys share all the bits above the source bucket's differing bit, so every higher bucket retains its index. A later offer below the survivor enters the existing exact lower heap. Duplicate keys retain their multiplicity. The control is the owner-field router's standard radix heap with the earlier fast-refill option disabled. [StudyPC profile](../whole-profile/README.md) · [Private header preparation](retained_pivot.py)

The M4 Pro replay checked each raw pop, including stale ones, against both its captured 64-bit key and an independent minimum heap. The sanitized control and candidate also passed mixed insertions, duplicates, partial drains and queue reuse. Each row below sums counts from the same captured windows. The lower heap receives some extra pushes when the pivot advances beyond the last key returned.

| Video captures | Pops checked per arm | Single-key refills, control → candidate | Two-key refills, control → candidate | Lower-heap pushes, control → candidate | Entries in larger refills, both arms |
|---|---:|---:|---:|---:|---:|
| 30 first-pass | 25,362 | 11,739 → 6,580 | 5,155 → 5,155 | 2,379 → 2,388 | 131,361 |
| 160 congested | 268,104 | 118,339 → 71,396 | 46,702 → 46,695 | 31,695 → 32,161 | 1,561,459 |

These counts measure the two frozen traces. The whole-route StudyPC screen uses the pinned nightly control and identical app-local pricing/runtime DLLs. To reproduce the counts, run the preparation script on the pinned base header with `--observe`, adding `--candidate` for the second arm. Build the replay against each generated header using C++20, `-ffp-contract=off -O1 -fsanitize=address,undefined -fno-sanitize-recover=all`, then pass each HRQ1 file named above. [Replay and boundary checks](retained_replay.cpp) · [Per-window counts and source, image and input hashes](m4-retained-pivot-replay.zip) · [StudyPC whole-route driver](after-early-bound.ps1)

The integrated release then reproduced the independent scalar session, every non-time phase and work field, and the original project rules on ecc83-pp, StickHub and video. All three opened verified Metal pricing on the M4 Pro. Video reproduced 715,034,267 expansions and 1,347 of 1,458 connections. [Three whole routes, device logs, build settings and source pins](m4-retained-pivot-checks.zip)

In the archived field-enabled StudyPC video sample, 1,143 of 7,818 active observations had an inline frame for radix pop. Of these, 430 mapped to the destination bucket append at line 187 and 271 to the minimum-finding loop at lines 172–174. Both regions serve multiple bucket sizes. The retained-pivot replay left the number of entries in refills of three or more unchanged in every window. Those larger refills remain a distinct opportunity. [Sample counts by line and phase](studypc-refill-samples.json) · [Attribution from the saved profile](refill_samples.py)

Across all 29 boards the M4 Pro integrated release reproduced every scalar session and all 2,927,274,208 expansions. Fresh KiCad 10.0.8 imports matched the independent scalar connectivity and DRC records on every board, with zero new violations. [Per-board route and import results](retained-pivot-all-boards.md)

On the M5 Max, the retained pivot reduced the video median from 98.925 to 97.981 seconds with CPU pricing and from 98.848 to 97.682 seconds with Metal pricing. Both video ranges separated, while the ranges overlapped on ecc83-pp and StickHub. All 36 sessions and logical reports matched scalar. [Interleaved whole-route and phase ranges](m5-retained-pivot-timings.md) · [M5 device verification and build settings](m5-retained-pivot-checks.zip)

### Bucket sizes on a complete video route

An untimed M4 Pro run counted every nonempty source bucket selected for refill in the original owner-field radix heap. Its final session and every non-time report field matched scalar. Across all uses of this heap on video, 1,199,859,512 refills processed 9,610,019,639 source entries. This total counts an entry again each time redistribution moves it. There were 230,924,898 two-key refills. The largest source bucket held 584,275 keys.

Buckets of 32 or more accounted for 33,734,638 refills (2.81%) and 6,278,687,209 entries (65.33%). At 1,024 or more keys, 795,834 refills processed 2,609,027,489 entries (27.15%). This concentration motivates testing contiguous batches within a redistribution. Any saving must cover grouping and destination writes while preserving the next exact minimum. [Every size bin, route, device log and build pins](m4-video-refill-sizes.zip) · [Counter](refill_sizes.hpp) · [Private source preparation](refill_sizes.py)

The first batched candidate checks eight consecutive keys together in source buckets of at least 32. After XOR with the popped minimum, a group has a common nonzero destination if every key has the highest bit set anywhere in the group. Such a group can use one contiguous append. Mixed groups and the trailing keys take the original scalar path in the original order.

In the 30 first-pass captures, 6,963 of 10,823 tested groups qualified. In the 160 congested captures, 83,010 of 134,375 qualified. Both sanitized replays matched every captured pop, the independent minimum heap, and all of the original per-window refill and lower-heap counts. This measures the opportunity to replace eight individual appends while paying for the group test on every block. [Private source preparation](batch_refill.py) · [Per-window results, test driver and pins](m4-batch-refill-replay.zip)

The batched release also reproduced the complete scalar sessions and every non-time work and phase field on ecc83-pp, StickHub and video on the M4 Pro. All three fresh KiCad imports matched scalar connectivity and DRC. [Routes, device checks and build pins](m4-batch-refill-checks.zip) · [KiCad comparison](m4-batch-refill-three-kicad.json)

On the RX 9070 XT, the retained-pivot release reproduced the independent scalar session and every non-time report and phase field on ecc83-pp, StickHub and video. The candidate and control used the same pinned nightly pricing module and app-local runtime. Fresh KiCad 10.0.8 imports matched scalar connectivity and DRC for all three. [Radeon checks and pins](studypc-retained-pivot-checks.zip) · [KiCad imports](studypc-retained-pivot-three-kicad.json)

The eight-key batch release subsequently reproduced all 29 M4 scalar sessions and all 2,927,274,208 expansions. Fresh KiCad imports on the same boards and project rules matched scalar connectivity and DRC throughout, with zero new violations. [Every board and import](batch-refill-all-boards.md)

### Exact GPU redistribution of large radix buckets

An untimed M4 Pro video route captured the first source bucket in each power-of-two size interval starting at 4,096 keys. The capture stores the preceding pivot, the selected source bucket, every input key, the minimum popped by the real router, and its 65 destination counts and ordered surviving keys. An independent CPU implementation and a second reader reopened every array. The route reproduced the scalar session, all 715,034,267 expansions and every non-time report field. This selection covers eight sizes. The earlier full-route histogram counted 129,862 refills of at least 4,096 keys, representing 14.37% of all entries processed at refill. [Captured arrays, checked route, device output and pins](m4-refill-partitions.zip) · [Capture instrumentation](capture_refill.py)

Metal took only the input keys and their count. Five device dispatches found the minimum within each 64-key tile, reduced those minima, classified the keys, computed exclusive offsets in original tile order, and scattered each key to its stable position. The first minimum is the pop. Later equal minima remain in bucket zero. One command buffer ran all five stages without a CPU decision between them. On the M4 Pro all eight minima, all 520 bucket counts, and every one of the 1,215,195 ordered survivors matched the actual CPU refills. Three further fixtures exercised a singleton, all-equal keys, and duplicate minima spanning tiles. [Metal kernels](refill.metal) · [Device comparison](refill_metal.mm) · [Independent CPU partition](refill_input.hpp)

| Keys in captured source | 64-key device tiles | Surviving keys checked |
|---:|---:|---:|
| 5,993 | 94 | 5,992 |
| 13,272 | 208 | 13,271 |
| 19,423 | 304 | 19,422 |
| 43,771 | 684 | 43,770 |
| 80,666 | 1,261 | 80,665 |
| 198,449 | 3,101 | 198,448 |
| 320,401 | 5,007 | 320,400 |
| 533,228 | 8,332 | 533,227 |

The StudyPC screen compares three costs on the same eight captures. CPU finds the minimum and refills its persistent bucket vectors. Resident HIP measures all five launches through synchronization with keys already on the device. Staged HIP also uploads the keys, downloads the popped minimum, counts and stable survivors, and fills host bucket vectors. Each trial verifies every key outside the timed interval. One warm-up and seven shuffled rounds per size and mode give 24 warm-ups and 168 measured intervals. The screen follows the existing all-board StudyPC suite under its timing lock. Whole-video timing would also need a live choice of when to offload and integration with the CPU open list. [HIP implementation](refill_hip.hip) · [Trial order and validation](refill_screen.py) · [StudyPC driver](after-all29.ps1)

The M5 Max eight-key CPU batch also completed all three Metal verification routes with the same scalar session and logical work. [Source and binary pins, device logs and three complete routes](m5-batch-refill-checks.zip)

To reproduce the Metal check on Apple silicon, extract the eight HRR1 files from the archive, compile `refill_metal.mm` with `clang++ -std=c++20 -O2 -ffp-contract=off -fobjc-arc -framework Metal -framework Foundation`, and pass `refill.metal` followed by the eight capture filenames to the executable.

### Whole-route video timeline on StudyPC

The median of the three HIP control wall times was round 3 of the retained-pivot screen. The same trial supplies every box in the timeline. Its 15 negotiation passes took 79.276 s and the second chance took 21.373 s, together 83.4% of the 120.636 s from process launch to exit. Endgame took 9.495 s and cleanup took 9.431 s. The measured phases account for 120.519 s. Startup, input/output and other work outside those timers share the remaining 0.117 s. KiCad import and DRC were separate checks. [Full-resolution timeline](video-routing-timeline.png) · [Journal and original phase reports](studypc-retained-pivot-timings.zip)

The StudyPC retained-pivot candidate’s video HIP median was 121.403 s [120.449–123.077], against 120.636 s [119.548–122.593] for the control. Both CPU and HIP video ranges overlapped. On the M5 Max, the separate eight-key CPU batch gave video Metal 99.200 s [98.730–99.216] with the control and 96.093 s [95.215–96.177] with the batch. CPU video also had separated ranges. StickHub and ecc83-pp had overlapping ranges on both arms of that M5 screen. Every session and non-time report field matched the independent scalar output in all 72 trials. The eight-key candidate also passed three Radeon whole-route checks and three fresh same-export KiCad comparisons. [StudyPC retained-pivot phases and ranges](studypc-retained-pivot-timings.md) · [M5 Max eight-key batch phases and ranges](m5-batch-refill-timings.md) · [Radeon eight-key route evidence](studypc-batch-refill-checks.zip) · [Radeon KiCad metrics](studypc-batch-refill-three-kicad.json)

### Metal refills in the live A* queue

A private release now uses Metal to refill a real CPU radix heap once the source bucket reaches 262,144 keys. This threshold selects the two largest size intervals in the saved video histogram. The device finds the minimum and partitions the survivors in stable order. The CPU installs them in the live queue and resumes A* from the returned minimum. Per-thread pipelines and scratch are reused. The scalar path handles smaller buckets, CPU mode and device unavailability.

On a complete M4 Pro video route, the release consumed 39 GPU refills containing 13,579,874 input keys, with zero fallbacks. An independent audit compared all 13,579,835 surviving keys and their order before each refill took effect. The audit and release reproduced the canonical copper, all 715,034,267 expansions and every non-time phase and work field. Both smaller boards reproduced the scalar result and had zero eligible buckets. The selected refills cover 0.14% of the 9,610,019,639 source entries in the video histogram. Their cost in seconds still needs a complete-route timing comparison. [Implementation](live_refill.mm) · [Heap integration](live_refill.py) · [Device and scalar fixtures](check_live_refill.cpp) · [Audit, release sessions, device logs and pins](m4-live-metal-refill.zip)

Across all 29 M4 Pro boards, three used the live GPU refill. Video issued 39 calls (13,579,874 keys), kit-dev-coldfire-xilinx_5213 issued eight (2,738,208 keys), and haasoscope_pro_max_test issued one (477,451 keys). The other 26 stayed on the scalar refill path throughout. All 29 release sessions, all 2,927,274,208 expansions and every non-time phase field matched scalar. Fresh KiCad 10.0.8 imports on the same stripped boards and project rules matched each scalar result with zero new violations. [Per-board work, GPU use and KiCad results](live-metal-refill-all-boards.md)

The M5 Max live Metal release subsequently matched the three independent scalar routes. On video it consumed the same 39 refills and 13,579,874 keys as the M4 Pro, with zero fallbacks. [M5 checks and pins](m5-live-metal-refill-checks.zip)

On StudyPC the eight-key batch completed all 36 interleaved trials on ecc83-pp, StickHub and video. Video HIP took 122.045 s [121.960–122.954] with the control and 123.103 s [121.490–124.739] with the candidate. The ranges also overlapped for both negotiation and second chance. The M5 video improvement therefore remains specific to the hardware comparison. [Every board, arm and phase range](studypc-batch-refill-timings.md) · [Negotiation and second-chance experiments](../phase-disk/README.md)

The M5 Max live Metal screen finished all 36 interleaved routes. On video the Metal control took 98.902 s [98.440–99.097] and the live candidate took 99.897 s [98.934–99.960]. Negotiation plus second chance took 84.132 s [83.650–84.323] and 84.918 s [84.157–85.111] respectively. Both pairs of ranges overlap. The candidate CPU arm also ran slower than its control despite doing no Metal refills, so the difference between executable medians includes host-side effects. Every candidate Metal video trial consumed 39 device refills and 13,579,874 input keys with zero fallback. Every timed session, non-time report and saved device log was independently checked. [All board and phase ranges](m5-live-metal-refill-timings.md) · [36 reports, sessions and raw trials](m5-live-metal-refill-timings.zip) · [All hashed device logs](m5-live-metal-refill-device.zip)

On StudyPC the staged RX 9070 XT path took longer than the CPU in every measured size stratum, with separated seven-run ranges. At the largest captured refill (533,228 keys), resident HIP took 0.317 ms [0.281–0.473], CPU 0.658 ms [0.643–0.785] and staged HIP 1.688 ms [1.337–2.214]. The first startup selected the integrated Radeon and stopped with zero trial rows. The corrected host selects the RX 9070 XT before allocating buffers. All 24 warm-ups and 168 measurements on the selected device or CPU checked the exact stable partition. Live CPU-owned queue offload would pay the staged interval. [All eight buckets, warm-ups, raw rows and ranges](studypc-refill-partitions.md)
