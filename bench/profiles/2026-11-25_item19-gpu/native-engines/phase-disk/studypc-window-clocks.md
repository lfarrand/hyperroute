# How much StudyPC search time can be accelerated on video?

Six complete diagnostic routes measured each fine window with one worker and large pages. CPU and HIP ran in interleaved, rotated order, three trials each, using the same router image and board rules. The host was available for ordinary use. The HIP device was the RX 9070 XT. All six canonical sessions and every non-time report and phase field matched the independent scalar reference. KiCad 10.0.8 imported all six sessions and found zero new violations. The clock records add instrumentation and output to the run. Use the interleaved release screens for whole-route speed comparisons. [Complete sessions, signed clock budgets, source and image pins](studypc-window-clocks.zip) · [Six KiCad checks](studypc-window-clock-kicad.json)

Unless another unit is given, durations are in seconds, with medians and full ranges from the three actual routes per engine. The phase sum is formed within each route. Each of the 22,410 reported windows was matched by ordinal, phase, net, clipped bounds and accepted count to the original mode and key trace. The success and failure breakdown uses the independent CPU parent-path stream for those same windows. Coarse time measures calls to activate the coarse heuristic, including cache hits. Subtracting it leaves other work in the window, including queue operations, pricing and setup. The clock ends before printing the record. [Reader](clock_modes.py) · [Clock boundaries](window_clock.py) · [Original paths](m4-path-only-exit.zip)

| Quantity | StudyPC CPU | StudyPC HIP |
|---|---:|---:|
| Negotiation | 78.328 [73.593–79.244] | 75.558 [74.422–78.829] |
| Second chance | 21.562 [21.434–21.585] | 20.308 [19.989–21.038] |
| Negotiation plus second chance | 99.913 [95.155–100.678] | 95.866 [94.411–99.866] |
| Whole process | 119.915 [114.747–120.712] | 114.984 [113.189–120.513] |
| Whole with both phases hypothetically halved | 69.959 [67.170–70.373] | 67.051 [65.983–70.580] |

## Fine search and the half-phase target

The proposed device search starts at entry if the previous window in the same phase family with the same net and bounds exceeded 8,192 accepted pops. Other long searches would switch at the 8,193rd pop. The diagnostic timed the original search at both boundaries. The eligible time excludes nested coarse work. For a phase of duration *P* and eligible time *E*, a 3× improvement leaves **2E/3 − P/2** seconds for all extra work. A negative budget is a shortfall even with free setup. The per-start figure divides by all placements, including predictions that produce short searches. Nanoseconds per eligible pop divide *E − P/2* by the original covered pops and assume zero extra overhead. These are required budgets for a hypothetical implementation.

The independent M4 diagnostic recorded the stage, ordinal, accepted-pop count, activation result and backward expansions for every call. The StudyPC clock timed activations on each side of pop 8,193. A duration belongs to the block-grid or fine-grid backward search only when all calls in that interval used that stage. Intervals containing both stay unassigned. In second chance, 459 block-grid calls expanded 14,884,196 corners and 80 fine-grid calls expanded 15,426,138 nodes. [M4 source, trace, route, counts and fresh import](m4-activation-stages.zip) · [Stage classification](activation_stages.py)

### Negotiation

| Quantity | StudyPC CPU | StudyPC HIP |
|---|---:|---:|
| Total fine-window elapsed | 68.795 [64.717–69.641] | 66.388 [65.396–69.237] |
| Nested coarse activation | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Phase time outside measured windows | 9.533 [8.875–9.603] | 9.170 [9.026–9.592] |
| Fine suffix after crossing only | 57.031 [53.779–57.744] | 54.948 [54.166–57.129] |
| Eligible at entry or after crossing | 64.027 [60.270–64.771] | 61.628 [60.732–64.161] |
| Exclusive time in the two specialised loops | 53.424 [50.228–54.218] | 51.580 [50.918–53.777] |
| Integration allowance at 3× for the two specialised loops | -3.476 [-3.548–-3.311] | -3.392 [-3.563–-3.266] |
| Integration allowance at 3× for entry or crossing | 3.521 [3.383–3.559] | 3.306 [3.277–3.360] |
| Mean integration allowance per placement at 3× (µs) | 522.300 [501.921–527.932] | 490.479 [486.103–498.397] |
| Target phase duration at half time | 39.164 [36.796–39.622] | 37.779 [37.211–39.414] |
| Block-grid backward activation | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Fine-grid backward activation | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Mixed backward stages | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Replacement allowance per eligible pop (ns) | 52.682 [49.737–53.288] | 50.533 [49.838–52.435] |
| Exclusive time above 524,288 layer-cells | 42.080 [39.532–42.619] | 40.432 [39.799–42.134] |
| Coarse time above 524,288 layer-cells | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Exclusive time in adaptive windows | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Coarse time in adaptive windows | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Exclusive time in success windows | 68.795 [64.717–69.641] | 66.388 [65.396–69.237] |
| Exclusive time in failure windows | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Required speedup on the eligible work with free setup | 2.575 [2.568–2.575] | 2.584 [2.582–2.593] |
| Required speedup on the specialised loops with free setup | 3.739 [3.714–3.746] | 3.737 [3.715–3.744] |

### Second chance

| Quantity | StudyPC CPU | StudyPC HIP |
|---|---:|---:|
| Total fine-window elapsed | 21.108 [20.985–21.126] | 19.865 [19.564–20.584] |
| Nested coarse activation | 9.213 [9.054–9.324] | 8.735 [8.630–9.078] |
| Phase time outside measured windows | 0.454 [0.449–0.459] | 0.443 [0.424–0.454] |
| Fine suffix after crossing only | 11.056 [10.799–11.211] | 10.305 [10.122–10.649] |
| Eligible at entry or after crossing | 11.384 [11.131–11.532] | 10.613 [10.428–10.968] |
| Exclusive time in the two specialised loops | 8.966 [8.778–9.145] | 8.306 [8.183–8.575] |
| Integration allowance at 3× for the two specialised loops | -4.815 [-4.865–-4.684] | -4.617 [-4.802–-4.539] |
| Integration allowance at 3× for entry or crossing | -3.203 [-3.296–-3.093] | -3.079 [-3.207–-3.043] |
| Mean integration allowance per placement at 3× (µs) | -8847.705 [-9105.133–-8544.037] | -8504.866 [-8859.352–-8404.947] |
| Target phase duration at half time | 10.781 [10.717–10.792] | 10.154 [9.994–10.519] |
| Block-grid backward activation | 7.583 [7.445–7.680] | 7.195 [7.117–7.482] |
| Fine-grid backward activation | 1.630 [1.609–1.644] | 1.540 [1.513–1.597] |
| Mixed backward stages | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Required backward speedup at 3× eligible fine work and free integration (×) | 1.533 [1.519–1.547] | 1.545 [1.544–1.546] |
| Integration allowance at 3× fine and 2× both backward stages | 1.404 [1.366–1.434] | 1.289 [1.272–1.332] |
| Integration allowance at 3× fine and 2× block-grid alone, lower bound | 0.588 [0.544–0.630] | 0.519 [0.516–0.534] |
| Same allowance, upper bound | 0.588 [0.544–0.630] | 0.519 [0.516–0.534] |
| Replacement allowance per eligible pop (ns) | 9.911 [6.939–12.578] | 7.515 [7.256–7.684] |
| Exclusive time above 524,288 layer-cells | 10.976 [10.720–11.147] | 10.233 [10.050–10.581] |
| Coarse time above 524,288 layer-cells | 8.938 [8.789–9.047] | 8.481 [8.379–8.809] |
| Exclusive time in adaptive windows | 11.913 [11.661–12.054] | 11.130 [10.934–11.506] |
| Coarse time in adaptive windows | 9.213 [9.054–9.324] | 8.735 [8.630–9.078] |
| Exclusive time in success windows | 11.487 [11.225–11.640] | 10.712 [10.524–11.069] |
| Exclusive time in failure windows | 0.426 [0.414–0.436] | 0.418 [0.410–0.436] |
| Required speedup on the eligible work with free setup | 19.235 [15.353–26.861] | 24.065 [23.128–24.439] |
| Required speedup on the specialised loops with free setup | unattainable in all three runs | unattainable in all three runs |

## Individual diagnostic routes

| Round | Engine | Negotiation (s) | Second chance (s) | Within-run sum (s) | Whole (s) | Negotiation allowance at 3× (s) | Second-chance allowance at 3× (s) |
|---:|---|---:|---:|---:|---:|---:|---:|
| 1 | HIP | 78.829 | 21.038 | 99.866 | 120.513 | 3.360 | -3.207 |
| 1 | CPU | 78.328 | 21.585 | 99.913 | 119.915 | 3.521 | -3.203 |
| 2 | CPU | 79.244 | 21.434 | 100.678 | 120.712 | 3.559 | -3.296 |
| 2 | HIP | 75.558 | 20.308 | 95.866 | 114.984 | 3.306 | -3.079 |
| 3 | HIP | 74.422 | 19.989 | 94.411 | 113.189 | 3.277 | -3.043 |
| 3 | CPU | 73.593 | 21.562 | 95.155 | 114.747 | 3.383 | -3.093 |

## What to implement first

In negotiation, keep the queue and touched labels resident through long forward searches. Price and test neighbours on demand and preserve the original priority, cache mutations and path return. Include short mispredictions, transfers, queue setup and synchronization in the per-placement allowance. At 3×, accelerating only the two specialised loops would still leave negotiation 3.392 s short of half time on the median HIP trial.

For second chance, improve the four-by-four block-grid backward search as well as the forward expansion loop. Start with the track and via square callbacks. In an independent StudyPC sample these accounted for 110 and 114 second-chance samples. The original computes square minima lazily, clips at the window boundaries and may stop scanning at the first lower bound. An exact implementation must preserve the cells actually needed for work counters, cache effects, settled keys and stopping conditions. Measure the backward stage and the entire phase with setup included. The earlier packed-flags implementation is an existing reference for this part. [Profile and callback attribution](../coarse-flags/README.md)

The signed allowances are calculations on each instrumented run. Qualify a candidate against the scalar on held-out nets in both phases, and measure the integrated release on StudyPC across both board suites. The project target remains 41.997 s for whole video.
