# Batch pricing of real track squares

The [complete video diagnostic](../field-profile/README.md) found that 99.88% of demand for coarse track squares came from single-cell tracks without necking. We selected three hard and three negotiated heuristic builds from that trace, choosing the closest request counts to 128, 2,048 and 8,192 for each mode. These six windows measure spatial reuse over a range of sizes. They are a selected screen.

On the Mac mini, one untimed CPU routing run captured square inputs and the original returned float bits in request order. The full session, 715,034,267 expansions, 37,011 searches, 1,347 of 1,458 connections and every non-time work counter matched the independent scalar video reference. The captured build IDs and request counts also matched the earlier M5 Max demand trace.

A GPU lane handles one cell of a four-by-four square. It checks the captured clipped-window, corridor and forbid mask, terminal flag, static track permissions, occupancy and history. Sixteen lanes reduce their prices to a single square cost. A threadgroup evaluates eight squares together. One submission handles all requested squares from a captured build. The host keeps the expected CPU output separate from the kernel input. Both processors use the original floating-point operation order with contraction disabled.

| Build | Routing mode | Distinct squares requested |
|---:|---|---:|
| 161 | Hard | 122 |
| 530 | Negotiated | 542 |
| 540 | Negotiated | 8,266 |
| 560 | Negotiated | 1,926 |
| 1,121 | Hard | 8,192 |
| 1,164 | Hard | 2,060 |

The CPU replay, M4 Pro Metal kernel and RX 9070 XT HIP kernel matched all 21,108 original cost bit patterns. The verifier includes blocked and clipped squares and dispatches partial final groups. This replay stages known requests from the completed search. The production search discovers them over time, and live input preparation, transfers, overlapping execution and end-to-end speed remain to be measured.

## Predicting nearby work from the first request

On the first request in each aligned tile, the model issues every square in that tile on the same layer, clipped to the actual window. It retains results for that build only. The first request is always a miss. Each later request in the same tile counts as potentially covered. This counts coordinate reuse; whether a result is ready when required depends on lead time and GPU latency.

| Tile in coarse squares | Tiles issued | Squares issued | Issued squares eventually requested | Later requests in an already issued tile |
|---|---:|---:|---:|---:|
| 1 × 1 | 21,108 | 21,108 | 100.0% | 0.0% |
| 2 × 2 | 5,879 | 23,282 | 90.7% | 72.1% |
| 4 × 4 | 1,744 | 27,184 | 77.6% | 91.7% |
| 8 × 8 | 563 | 33,668 | 62.7% | 97.3% |

The four-by-four grouping supplies 19,364 later requests with 6,076 extra square outputs. Measuring the distance between issue and demand, and comparing it with a real asynchronous batch completion, is necessary to convert that coverage into avoided CPU work. [Six original binary captures, per-build prediction counts, scalar report and session, build pins and Metal verification](video-squares.zip)

## Grouping predicted tiles into submissions

The grouped model queues four-by-four tiles on first demand. It submits only after the requested number of distinct tiles has accumulated in that build. Until submission, the CPU serves misses. Each tile is issued at most once; a partial tail is discarded when the build ends. The columns count requests that arrived at least the specified number of subsequent square requests after submission. Percentages use all 21,108 original requests.

| Tiles per submission | Submissions over six builds | At least 1 request later | At least 16 later | At least 64 later | At least 256 later |
|---:|---:|---:|---:|---:|---:|
| 1 | 1744 | 19,364 (91.7%) | 17,646 (83.6%) | 15,780 (74.8%) | 10,648 (50.4%) |
| 4 | 434 | 18,179 (86.1%) | 17,104 (81.0%) | 15,317 (72.6%) | 10,398 (49.3%) |
| 16 | 106 | 15,139 (71.7%) | 14,623 (69.3%) | 13,146 (62.3%) | 9,241 (43.8%) |
| 64 | 23 | 8,838 (41.9%) | 8,654 (41.0%) | 8,099 (38.4%) | 6,100 (28.9%) |

Sixteen tiles describe up to 256 coarse squares (4,096 cell lanes) per GPU submission. This grouping is a candidate for measuring actual submission-to-ready latency and CPU fallback in a complete route. The replay only captured inputs for demanded squares; the extra outputs in the tile model were counted geometrically. Neither study times constructing those extra inputs.

## Reproduction

Apply [capture.py](capture.py) to a fresh dense owner-field source copy. Build the experimental router with floating-point contraction disabled. Point `HR_SQUARE_CAPTURE` to a new empty directory and route the saved video DSN with its original rules and one worker. Each little-endian file holds eleven 32-bit header words followed by 54 words per ordered square. The header identifies the format, version, build, net, hard mode, pressure bits, inclusive fine-cell window and layer count. Each record stores the layer and coarse coordinates, active and terminal masks, expected cost bits, and sixteen original static, occupancy and history words each. The active mask contains only the clipped-window, corridor and forbid predicates.

Compile `check_metal.mm` with C++20, `-O2 -ffp-contract=off -fobjc-arc -framework Metal -framework Foundation`. Run the executable with `square.metal` followed by the captured files. [spatial.py](spatial.py) aggregates their ordered requests. [fixture.py](fixture.py) supplies small hard and negotiated regression inputs separately. The Windows [HIP verifier](verify.ps1) uses the installed November 26 SDK, app-local runtime and pinned inputs.

## Prepared inputs on the Radeon

The [residency comparison](residency_main.hpp) runs the existing qualified native HIP kernel and C++ scalar evaluator on the same six saved builds. Each submission contains at most 256 consecutive requested squares. The staged arm copies prepared input into pinned host memory and uploads it. The resident arm uploads the same input once before warm-up and records that initial cost separately. Both GPU arms download every price, wait for completion and copy the CPU-visible results. Every warm-up and timed pass compares each output bit pattern with its original price. The scalar arm uses the same chunk boundaries and the original early return. The steady-state interval excludes loading captures, device setup, the warm-up and final validation. It includes per-submission instrumentation and collecting device-event timings.

[The driver](residency.py) shuffles three modes across six builds in each of seven rounds and saves each trial separately, including per-submission event and host times. [The StudyPC wrapper](after-board-masks.ps1) waits for the three-board mask suite and takes the timing mutex before compiling and running. This replay has an already ordered list of demanded coordinates. It isolates transfer and compute costs. The live predictor separately counts extra speculative outputs and readiness under CPU fallback.

The live Radeon run observed negative HIP event differences on the same nightly runtime. The replay preserves finite signed device-event readings for diagnosis and checks host monotonic intervals independently. If any event difference is negative, withhold the device-stage breakdown and use the measured host intervals to compare the arms.

On StudyPC, holding the prepared square inputs resident reduced the median six-build sum from 28.088 to 21.020 ms across seven rounds. The early-return CPU loop took 0.148 ms for the same requested prices. Median host waits accounted for 20.711 ms in the resident arm. It made 86 submissions per six captures and waited after each; this measures a synchronous interface. Residency removed repeated uploads but left a round trip to consume each batch. The original nightly kernel verified every price in all 126 trials. The raw archive includes 63 negative HIP event intervals, so only host intervals are used for the comparison. [Per-build medians and full ranges, setup and host intervals](studypc-residency.md) · [Report generator](report_residency.py)
