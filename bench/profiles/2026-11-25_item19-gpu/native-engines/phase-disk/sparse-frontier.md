# Writable node storage in long video searches

In one second-chance window the coarse heuristic read flags at millions of sites to guide 60,038 fine expansions. Routing these flag reads directly to the existing board table reduced the writable node store from 185.2 MiB to 4.5 MiB. Another second-chance search expanded 5,113,513 nodes and still needed 154.0 MiB after the same change. A resident search needs to handle both cases. These are allocations in two complete M4 Pro correctness runs. StudyPC will determine the elapsed budget for accelerating each phase.

## What ran on the device

During 18 complete fine searches, the first access to a logical node copied its 16-byte record into a shared Metal slab. A four-byte directory entry addressed each 64-node page. Slabs grew in groups of 256 pages and stayed in place until the search returned. The host ran the original fine loop with its original queue, pathmax, legality and pricing against these writable pages. At window exit Metal gathered every accessed record in first-touch order and independently followed parents from the goal back to a seed. The host checked all returned bytes against the live pages and compared each path before consuming the device output. The second build changed only the selected window set and the source for terminal and neck flag reads during coarse activation. [Build transformation](sparse_pages.py) · [Host integration](sparse_pages.hpp) · [Metal kernels and dispatch](sparse_pages.mm)

The first build used the six expansion-weighted and twelve chronological holdout windows from the previous node-locality study, nine per phase. The independent earlier slices contained 2,054,573 negotiation and 2,359,756 second-chance node references. Every reference occurred in its full window. The returned paths contained 12,737 and 7,455 nodes respectively. Both complete video routes matched the baseline's 22,410 ordered priority digests, every mode and phase record, 642,483,206 fine expansions and 715,034,267 total expansions. Both matched the independent scalar session and every non-time logical report field. Fresh KiCad 10.0.8 imports on the same stripped board reproduced 1,347 of 1,458 connections, 707 vias and zero new violations. [Original slice selection](video-node-locality.md) · [First import](m4-sparse-pages-kicad.json) · [Paired import](m4-sparse-page-flags-kicad.json)

## Where the memory went

The live column counts the shared page directory and the actual slabs reserved, including unused slots. The exit column adds the slab addresses, first-touch indices, compact return buffer, page masks and path capacity that the implementation explicitly allocates on Metal. Both exclude the original dense host backing, host tracking arrays, heap, pricing state and driver overhead. The dense comparison is a model of 16 bytes per node in the clipped window. The whole host process retains the original backing array.

| First build, nine windows per phase | Live MiB, median [full range] | Including exit MiB, median [full range] | Live smaller than clipped dense | Including exit smaller than clipped dense |
|---|---:|---:|---:|---:|
| Negotiation | 8.72 [2.72–10.72] | 17.64 [4.51–23.36] | 9/9 | 5/9 |
| Second chance | 98.22 [3.22–185.22] | 236.99 [5.93–426.54] | 8/9 | 3/9 |

For the second build we selected two windows per phase using the first result. We took the most fine expansions in the weighted group and the highest ratio of touched records to current-generation records in the chronological holdout. This selects two contrasting cases in each phase and does not give a population estimate. All four device paths and every retained 16-byte label were identical by logical node ID. The independent decoder reconstructs even the changed physical page numbers and checks the original payload hashes.

| Window | Phase | Fine expansions | Touched records, first → split | Current-generation records, both | Live MiB, first → split | Including exit MiB, first → split |
|---|---|---:|---:|---:|---:|---:|
| 3775 | Negotiation pass 3 | 440,167 | 470,610 → 470,610 | 441,983 | 10.72 → 10.72 | 23.36 → 23.36 |
| 11422 | Negotiation pass 9 | 164,624 | 341,737 → 341,737 | 292,522 | 8.72 → 8.72 | 17.91 → 17.91 |
| 19950 | Second chance | 60,038 | 8,983,319 → 110,792 | 91,971 | 185.22 → 4.47 | 426.54 → 7.45 |
| 20411 | Second chance | 5,113,513 | 8,256,920 → 7,822,522 | 6,794,032 | 161.47 → 153.97 | 383.21 → 364.05 |

Window 20411 still exceeds the 248.32 MiB clipped dense model once exit buffers are included. A speed candidate should leave writable labels resident across successive expansions, return the path and required state, and charge the actual setup, synchronization and transfers once per handoff. Proving which records need writeback requires accounting for persistent flags and generations on later searches. The StudyPC window clocks separate coarse activation from exclusive fine search. Charge a proposed fine-loop improvement only to that exclusive time and compare its signed integration budget to the cost of halving each phase. [Phase budget](window_budget.py)

## Reopening the evidence

Run `python3 check_sparse_archive.py` from this directory. It checks the build and image pins, reopens both complete window streams against the original video, decodes every first-touch entry and label, validates physical addresses, resolves every path and reconciles the prior slice references and measured allocations. The metadata ZIP contains both captured source trees, executables, pricing modules, sessions, reports, device logs, imports, per-window counts and the complete raw and encoded SHA-256 index. Each original array is losslessly stored by byte column. The four paired windows reference identical bytes or use runs of original record indices to recover their own first-touch order. [Verifier](check_sparse_archive.py) · [Routes and array index](m4-sparse-node-pages.zip) · [Arrays 1](m4-sparse-node-arrays-1.zip) · [Arrays 2](m4-sparse-node-arrays-2.zip) · [Arrays 3](m4-sparse-node-arrays-3.zip) · [Arrays 4](m4-sparse-node-arrays-4.zip)

## Returning only the device path

A follow-up kept the sparse labels private to a single search. A newly touched record received the four persistent terminal, goal, neck and target flag bits from the host and fresh default values for its generation, cost, parent and direction. Coarse activation read its persistent flags directly. When a window succeeded, the Metal kernel followed the goal's parent chain and supplied the path used by the rest of the route. When it failed, the host discarded the sparse state. Neither exit copied any labels back. Fine expansion, queue selection and legality still ran on the host. [Integration](path_exit.py) · [Metal parent walk](path_exit.mm)

We took every window on the nine nets per phase represented by the prior 18 samples. This extends the check to intervening searches and later passes, including failed windows. The same net sometimes appeared in both phases. Two independent original parent walks captured the success or failure and entire path of **all 22,410 windows** in the original video route. The first reference launch left the engine unset and the build opened Metal. The harness rejected it as a CPU run. Its original settings, log, report, session and assertion are archived. A second launch of the pinned executable explicitly selected the CPU and recorded zero native prices. Both parent-path streams matched byte for byte. The path-only route matched the CPU reference on all 510 selected windows, all ordered key digests and mode records throughout the route, every non-time report field and the scalar session. Fresh KiCad 10.0.8 imports of the explicit CPU and path-only sessions each reproduced 1,347 routed connections, 707 vias and zero new violations. [Source for the original parent-path capture](window_paths.py) · [Three route records, both fresh imports, raw paths and device evidence](m4-path-only-exit.zip)

| Video phase on the selected nets | Windows | Success / failure | Fine expansions | Labels first touched | Path nodes returned | Metal dispatches |
|---|---:|---:|---:|---:|---:|---:|
| Negotiation | 405 | 405 / 0 | 34,352,199 | 47,691,847 | 242,998 | 526 |
| Second chance | 105 | 69 / 36 | 27,634,320 | 41,093,110 | 37,491 | 91 |

The returned paths occupied **971,992 bytes** in negotiation and **149,964 bytes** in second chance. The explicit output buffers allocated over the respective phases totalled 1,583,984 and 219,056 bytes, including length words and unused capacity. Each first dispatch had room for up to 512 nodes. A longer path required a second dispatch sized to the length counted by the first, which happened 121 and 22 times. The two phases also supplied 9,240,952 and 7,166,064 bytes of slab addresses and page validity masks at exit. These are logical payload and allocation totals on shared-memory Metal. A discrete GPU must also account for making the labels, directory, occupancy and other inputs resident and synchronizing the host. The 18 paths from the earlier sparse audit were independently reopened as a further check. [Archive verifier](path_exit_check.py)

Across the **whole video** all 19,225 negotiation windows returned paths. In second chance 652 windows returned paths and consumed 59,433,974 fine expansions. The 498 failed windows consumed 3,536,565, or 5.62% of that phase's fine expansions. Identifying failures alone therefore leaves most second-chance expansion work in place. Trial-specific StudyPC clocks can now be joined to these outcomes and to each window's size, rules and adaptive heuristic, separating nested coarse work from exclusive fine time. [Elapsed-time and outcome reconciliation](clock_modes.py)

## Device writes during live planar expansion

Metal wrote real frontier labels in eighteen long windows of one complete M4 Pro video route. Nine windows came from negotiation and nine from second chance. Six were the earlier expansion-weighted sample and twelve were the chronological holdout. In each, two fixed 128-pop slices began at accepted pop 8,193 and at three quarters of the original window length. At other pops the same search continued on the host. The host evaluated geometry, eligibility callbacks and the heuristic in their original order, and supplied live occupancy, history and direction costs for up to eight planar neighbours. No prepared graph was required. [Integration](live_relax.py) · [Kernel and dispatch](live_relax.mm)

The device computed each offered path cost, checked it against the resident label and wrote accepted labels directly into the sparse pages. It returned the priority and via-cache invalidation bit. The host compared all 16 bytes of each resulting label, the cost bits, the admission decision, each accepted priority and the invalidation bit against its independent scalar calculation. It inserted the **device** priorities in original direction order before trying a via. Later expansions used the updated labels. Metal returned the final parent paths from those same pages.

| Phase | Windows | Dispatches | Neighbours priced | Queue entries returned | Priorities raised by pathmax | Via-cache invalidations |
|---|---:|---:|---:|---:|---:|---:|
| Negotiation | 9 | 2,109 | 5,054 | 3,693 | 0 | 0 |
| Second chance | 9 | 1,935 | 4,188 | 3,811 | 602 | 35 |

Across these windows the returned paths contained 20,192 nodes, matching the independent CPU parent stream byte for byte. All 22,410 ordered pop digests, window modes, non-time phase and work fields and the canonical session matched. The full route contained 715,034,267 fine and coarse expansions and 1,347 routed connections. This is a correctness experiment with a synchronous command for each sampled pop that offered a neighbour. The remaining latency problem is to run consecutive ordered pops together with on-demand legality, heuristic updates and queue operations on the device. [Complete route, inputs and image pins, returned paths, source and original per-pop masks](m4-live-planar-relax.zip) · [Independent checks](live_relax_check.py)

KiCad 10.0.8 imported the live planar session into the original stripped video board and matched the independent scalar connectivity and DRC result, with 1,347 of 1,458 connections and zero new violations. [Fresh import and board pins](m4-live-planar-relax-kicad.json)

## How often a resident search would have to call the host

One further complete M4 video route marked individual accepted pops that called the default edge-cache miss path, the direct exact track check, the via-site check or its generation-cache miss path, and the recent-via parent walk. A heuristic rekey ends an uninterrupted run before the next accepted pop. Stale queue pops are excluded. The diagnostic saved per-window counts for all 19,225 negotiation windows and 1,150 second-chance windows, and the individual masks for the eighteen earlier sample windows. Independent decoding reproduced both the full-window and post-8,192 counts in all eighteen. Every original ordered stream and mode matched across the route, as did the independent scalar session, non-time report, and fresh KiCad 10.0.8 import. The first local staging attempt rejected an ambiguous source anchor before building. [Route, settings, image and source pins, per-window results, eighteen mask streams and fresh import](m4-pop-callbacks.zip) · [Recorder](pop_callbacks.py) · [Independent reader](callback_spans.py)

The table applies the established net-and-bounds prediction with fallback to the last search on the same net. It covers 474,898,909 eligible negotiation pops and 60,389,722 eligible second-chance pops. Percentages use **all eligible pops** as the denominator. A run ends at a marked host call, a heuristic rekey or the window boundary. The underlying route and its work are identical in each row.

| Operations handled by the device in addition to ordinary planar expansion | Negotiation runs | Negotiation pops in runs ≥256 | Second-chance runs | Second-chance pops in runs ≥256 |
|---|---:|---:|---:|---:|
| All marked calls handled by host | 31,046,978 | 2.73% | 3,626,513 | 3.20% |
| Via-site cache hits | 32,657,752 | 9.24% | 4,794,871 | 6.02% |
| Cache hits and recent-via parent walks | 29,474,140 | 13.66% | 4,396,517 | 14.91% |
| Cache hits, parent walks and fresh via-site decisions | 679,202 | 94.95% | 58,120 | 96.36% |

On the twelve chronological holdout windows, the last two configurations covered 23.74% and 92.90% of negotiation pops in runs of at least 256. Second chance rose from 20.36% to 97.42%. Those percentages use the entire held-out windows. A device that only serves cache hits still encounters 191,515,493 negotiation pops and 18,200,288 second-chance pops with a fresh via-site decision across the complete phases. Moving the generation test, owner lookup, occupancy check and cache update together is the next candidate for consecutive device pops.

The last row leaves two marked track-geometry paths on the host. These are optimistic lengths for an implementation that supplies everything else locally. The diagnostic did not mark class-specific geometry and disk-cache paths, host pricing updates, data movement or unported queue operations. It also makes no prediction at runtime about which run will last 256 pops.

If every uninterrupted run under the placement rule needs its own dispatch, the six StudyPC clocks give an optimistic ceiling for integration per run. Give even the interrupted forward work the assumed 3× speed and the entire block-grid backward stage 2×. With fresh via decisions still on the host, the HIP ceilings are **0.123 µs [0.121–0.125]** in negotiation and **0.139 µs [0.138–0.143]** in second chance. Handling fresh decisions on device raises them to **5.320 µs [5.265–5.428]** and **10.525 µs [10.435–10.843]**. This allowance must cover all integration, including setup and transfers. The archive includes each CPU and HIP trial, both phase times, their within-run sum and whole time. Actual device throughput and phase speed still require an integrated StudyPC run. [Original clock measurements](studypc-window-clocks.md) · [Placement assumption](frontier-handoff.md#when-to-start-a-fresh-device-search)
