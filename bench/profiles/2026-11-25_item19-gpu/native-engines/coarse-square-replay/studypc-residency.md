# StudyPC timings for six captured video searches

Times are median milliseconds [minimum–maximum] over seven shuffled rounds. Each arm priced the same 21,108 requested squares. The native checker poisoned its output and compared every price with the saved scalar bits after both the warm-up and measured pass.

| Build | Squares | CPU | Staged HIP | Resident HIP |
|---|---:|---:|---:|---:|
| 161 | 122 | 0.002 [0.002–0.002] | 0.544 [0.453–0.703] | 0.412 [0.362–0.434] |
| 530 | 542 | 0.004 [0.004–0.004] | 0.887 [0.706–1.035] | 0.634 [0.487–0.705] |
| 540 | 8,266 | 0.057 [0.057–0.062] | 10.015 [9.621–11.608] | 7.749 [6.832–9.205] |
| 560 | 1,926 | 0.022 [0.022–0.028] | 2.649 [2.149–3.315] | 1.941 [1.524–2.007] |
| 1121 | 8,192 | 0.050 [0.049–0.060] | 10.246 [9.171–11.669] | 7.865 [6.136–8.657] |
| 1164 | 2,060 | 0.012 [0.011–0.013] | 3.005 [2.502–3.128] | 2.135 [1.816–2.378] |
| Six-build sum per round | 21,108 | 0.148 [0.146–0.157] | 28.088 [25.578–28.624] | 21.020 [17.344–22.366] |

Each timing process prepared one build. Setup includes initial device selection and allocation. The initial resident upload is a component of setup. Host packing, enqueue and wait are components of the measured pass. It also includes retrieving event readings and copying back the CPU-visible results.

| Six-build sum per round (ms) | CPU | Staged HIP | Resident HIP |
|---|---:|---:|---:|
| Setup | 0.001 [0.001–0.001] | 1726.267 [1680.055–1761.490] | 1725.813 [1660.879–2066.919] |
| Initial upload | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 2.199 [2.090–2.572] |
| Host packing | 0.000 [0.000–0.000] | 0.091 [0.080–0.098] | 0.000 [0.000–0.000] |
| Host enqueue | 0.000 [0.000–0.000] | 0.273 [0.246–0.388] | 0.235 [0.206–0.318] |
| Host wait | 0.000 [0.000–0.000] | 27.667 [25.197–28.210] | 20.711 [17.109–22.015] |

The nightly HIP runtime returned 63 negative event intervals. Device-stage durations are unavailable. The raw archive preserves the signed readings.

These are consecutive demand batches on prepared inputs with a host wait after every submission. The six-build sum adds each round’s observations. Whole-route time and asynchronous demand readiness are measured in the separate live study. [Every trial, submission, settings and build pins](studypc-residency.zip)
