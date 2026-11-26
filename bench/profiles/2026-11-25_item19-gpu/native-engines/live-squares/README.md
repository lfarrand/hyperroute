# Can predicted square prices reach the router before demand?

In one untimed M4 Pro video route, 156 of 21,108 requests (0.74%) used a GPU price that had already returned. All 156 hits occurred in coarse heuristic build 540. The scalar route and the route using those prices produced identical copper, 1,347/1,458 connections, 37,011 searches, 715,034,267 expansions and identical non-time work counters. This experiment used six selected builds of the full route. [Session, report, executable pins and per-submission log](m4-live-audit.zip)

| Build | Requests | First in tile | Waiting in host queue | Submitted, still pending at lookup | Ready | GPU outputs audited |
|---:|---:|---:|---:|---:|---:|---:|
| 161 | 122 | 16 | 103 | 3 | 0 | 232 |
| 530 | 542 | 59 | 423 | 60 | 0 | 256 |
| 540 | 8,266 | 621 | 7,343 | 146 | 156 | 4,352 |
| 560 | 1,926 | 163 | 1,626 | 137 | 0 | 256 |
| 1,121 | 8,192 | 700 | 7,371 | 121 | 0 | 256 |
| 1,164 | 2,060 | 185 | 1,780 | 95 | 0 | 256 |
| **Total** | **21,108** | **1,744** | **18,646** | **562** | **156** | **5,608** |

Each first request queues the aligned tile containing that square. A tile covers up to 16 squares on one layer. When 16 tiles are available and the device is free, the router packs current inputs and issues a batch. The CPU polls the single in-flight batch every 16 requests and computes a missing price immediately. The final batch drains at build end. Of the 1,744 tiles encountered, 352 were submitted in 22 batches and 1,392 were still queued when their builds ended. The earlier geometric model counted 91.7% of requests in a previously seen tile. The live run shows how much coverage survives the queue, GPU execution and polling. [Model and exact capture](../coarse-square-replay/README.md)

The mini used Metal for square pricing and the CPU for ordinary neighbour pricing. The audit compared every returned square to a scalar calculation, including predicted squares the router never used. A second check compared the ordered digest of every request coordinate and returned cost to its saved scalar capture. The selected callbacks are for single-cell tracks without necking and their inputs stay fixed during each build.

The clocked StudyPC and M5 Max comparisons use the regular HIP or Metal neighbour engine in both arms. The same executable switches the additional predictor on and off. An audit precedes three interleaved video runs per arm. The driver records whole-process wall time, initialization, selected search intervals, host packing and enqueue, polling overhead and observed completion intervals. HIP events distinguish upload, kernel and download. Metal uses shared buffers and reports command-buffer GPU time. Completion observed at a poll or final drain is an upper bound on device completion. Clocking, logging and a final drain are included in these experimental measurements.

Apply [prepare.py](prepare.py) to a private owner-field source tree. Build the search with the square device backend and the existing native pricing module. [Windows build and launch](after-flags.ps1) · [Trial driver and verifier](study.py) · [Verifier regression tests](test_study.py)

On the M5 Max, all seven complete video observations matched scalar. In the three timed trials the CPU consumed 88, 117 and 181 GPU square prices before demand. The six coarse searches together took 4.807 ms [4.806–4.831] with scalar squares and 5.845 ms [5.811–6.510] with asynchronous Metal squares, before the final drain and reporting. The whole-route ranges overlapped. This implementation adds work to the measured coarse searches even though its prices are correct. [Whole-route ranges, host and device breakdown, and every submission](m5-max-live.md)

## Which submitted prices could still help?

The M5 Max issued each batch after serving the triggering request. Joining its actual issue positions to the scalar coordinate stream reconstructs exactly which 16 tiles it took from the queue and which squares lay inside the clipped window. In every build, the number of future requests for those outputs equalled the sum of the live ready and in-flight counters. All three runs spent most of their outputs on squares the CPU had already evaluated before issue. [Analysis](issue_analysis.py) · [Every submission, clock interval and output count](m5-max-issue-analysis.json)

| M5 Max trial | Outputs | CPU already served | Never requested | Requested after issue | Ready on demand | Median host-observed completion per batch (µs) | Median device compute per batch (µs) |
|---|---:|---:|---:|---:|---:|---:|---:|
| 1 | 7,900 | 6,116 | 996 | 788 | 88 | 164.3 | 10.7 |
| 2 | 7,644 | 5,870 | 985 | 789 | 117 | 171.2 | 10.7 |
| 3 | 5,852 | 4,340 | 722 | 790 | 181 | 191.2 | 11.6 |

Completion here is the first successful host poll or the build-end drain, measured from the beginning of enqueue. It includes the delay until the host checks. At the same observed issue positions, assigning each batch the 16 most recently discovered waiting tiles would cover 3,748, 3,731 and 2,787 future requests respectively. That model allows queue order to change while holding issue opportunities fixed. Its counts describe future demand regardless of when the device finishes.

With the newest-first policy compiled into a private M4 Pro router (`-DHR_SQUARE_NEWEST_FIRST`), one untimed full video route used **1,019 ready prices on 21,108 requests (4.83%)**. The earlier oldest-first mini audit used 156 (0.74%). All 1,019 hits occurred in build 540. The new audit checked all 5,304 predicted outputs from 21 submissions against scalar, the ordered costs and coordinates in all six builds, canonical copper and every non-time work counter. The mini runs are single observations of readiness, which can vary with scheduling. [Newest-first complete route, submission positions, oracle checks and build pins](m4-newest-live-audit.zip)

On StudyPC the November 26 HIP runtime returned successful event queries with negative stage durations on a completed trial. The verifier retains finite signed HIP event readings alongside the host intervals. A negative value suppresses the device-stage breakdown for the comparison. Host-observed completion and whole-process time have independent clocks. The resumed driver reopens the existing status, session, report and logs before advancing to the next trial.

On StudyPC the original oldest-first policy supplied 107, 88 and 134 ready prices across the three timed video routes. The host observed median batch completion 387, 462 and 445 µs after starting enqueue. Those times include the delay to the next successful poll or drain. Of the 5,852, 5,096 and 5,352 outputs, respectively, the CPU had already served 4,354, 3,785 and 4,004 before submission. The six coarse searches took 6.984 ms [6.786–7.181] with scalar fallback alone and 9.306 ms [9.224–9.492] with the predictor. Whole-video ranges overlapped. Every observation matched scalar copper and work. A fresh KiCad import of the first timed predictor session matched scalar connectivity and DRC. [Whole-route and host-stage medians and ranges](studypc-live.md) · [Every submission and demand position](studypc-issue-analysis.json) · [KiCad results](studypc-live-kicad.json)
