# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-search-modes-timings.zip)

The PC was in use. A separate 32-thread video timing harness started at 06:39:03 UTC on 27 November 2026 and ran throughout the four third-round video arms. The item 19 video reports closed at 06:41:04, 06:43:12, 06:45:26 and 06:47:38 UTC. The other harness recorded successive video routes of 170.822, 147.273 and 156.936 s, ending at 06:41:56, 06:44:23 and 06:47:00 UTC, and launched its next route at 06:47:00. The process inspection found the 32-thread router and the single-worker item 19 control active together. All original rows remain in the ranges below. The video phase and whole times cannot establish an isolated speed effect.

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.185 [0.181–0.198] | 0.191 [0.184–0.315] | 0.782 [0.693–2.098] | 0.757 [0.732–0.828] |
| StickHub | 1.430 [1.415–1.615] | 1.511 [1.504–1.552] | 2.125 [1.833–2.236] | 1.990 [1.808–2.056] |
| video | 132.878 [130.514–139.178] | 128.527 [127.231–134.199] | 133.898 [133.783–135.058] | 133.303 [131.902–137.111] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.008 [0.008–0.009] | 0.007 [0.007–0.007] | 0.470 [0.454–0.536] | 0.529 [0.513–0.586] |
| StickHub | 0.034 [0.033–0.035] | 0.034 [0.034–0.034] | 0.426 [0.426–0.540] | 0.462 [0.428–0.511] |
| video | 1.082 [1.029–1.097] | 1.028 [0.998–1.040] | 0.942 [0.914–1.019] | 1.003 [0.882–1.144] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.008 [0.007–0.008] | 0.007 [0.007–0.007] | 0.009 [0.007–0.009] | 0.008 [0.007–0.008] |
| StickHub | 1.093 [1.092–1.269] | 1.188 [1.046–1.203] | 1.101 [1.074–1.374] | 1.179 [1.064–1.219] |
| video | 84.809 [83.757–90.545] | 81.986 [80.705–86.591] | 87.025 [86.867–87.929] | 86.713 [85.193–87.171] |

## Second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.003] | 0.002 [0.002–0.003] | 0.002 [0.002–0.004] | 0.003 [0.002–0.003] |
| video | 25.001 [23.728–25.323] | 24.560 [23.084–24.895] | 24.236 [23.488–24.838] | 24.415 [24.382–26.053] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.008 [0.007–0.008] | 0.007 [0.007–0.007] | 0.009 [0.007–0.009] | 0.008 [0.007–0.008] |
| StickHub | 1.095 [1.094–1.272] | 1.191 [1.048–1.206] | 1.103 [1.076–1.378] | 1.182 [1.067–1.221] |
| video | 109.810 [107.485–115.868] | 105.600 [105.070–111.151] | 111.417 [111.261–111.705] | 111.128 [109.576–113.223] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | hip | 0.009 | 0.000 | 0.009 | 0.782 |
| ecc83-pp | 1 | candidate-cpu | 0.007 | 0.000 | 0.007 | 0.184 |
| ecc83-pp | 1 | candidate-hip | 0.008 | 0.000 | 0.008 | 0.732 |
| ecc83-pp | 1 | cpu | 0.008 | 0.000 | 0.008 | 0.181 |
| StickHub | 1 | candidate-cpu | 1.188 | 0.002 | 1.191 | 1.504 |
| StickHub | 1 | candidate-hip | 1.219 | 0.003 | 1.221 | 2.056 |
| StickHub | 1 | cpu | 1.269 | 0.003 | 1.272 | 1.615 |
| StickHub | 1 | hip | 1.374 | 0.004 | 1.378 | 2.236 |
| video | 1 | candidate-hip | 87.171 | 26.053 | 113.223 | 137.111 |
| video | 1 | cpu | 90.545 | 25.323 | 115.868 | 139.178 |
| video | 1 | hip | 86.867 | 24.838 | 111.705 | 135.058 |
| video | 1 | candidate-cpu | 81.986 | 23.084 | 105.070 | 127.231 |
| video | 2 | cpu | 83.757 | 23.728 | 107.485 | 130.514 |
| video | 2 | hip | 87.929 | 23.488 | 111.417 | 133.783 |
| video | 2 | candidate-cpu | 86.591 | 24.560 | 111.151 | 134.199 |
| video | 2 | candidate-hip | 85.193 | 24.382 | 109.576 | 131.902 |
| StickHub | 2 | candidate-hip | 1.179 | 0.003 | 1.182 | 1.990 |
| StickHub | 2 | cpu | 1.092 | 0.002 | 1.094 | 1.415 |
| StickHub | 2 | hip | 1.074 | 0.002 | 1.076 | 1.833 |
| StickHub | 2 | candidate-cpu | 1.203 | 0.003 | 1.206 | 1.552 |
| ecc83-pp | 2 | candidate-cpu | 0.007 | 0.000 | 0.007 | 0.191 |
| ecc83-pp | 2 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.757 |
| ecc83-pp | 2 | cpu | 0.007 | 0.000 | 0.007 | 0.185 |
| ecc83-pp | 2 | hip | 0.009 | 0.000 | 0.009 | 0.693 |
| ecc83-pp | 3 | candidate-hip | 0.008 | 0.000 | 0.008 | 0.828 |
| ecc83-pp | 3 | cpu | 0.008 | 0.000 | 0.008 | 0.198 |
| ecc83-pp | 3 | hip | 0.007 | 0.000 | 0.007 | 2.098 |
| ecc83-pp | 3 | candidate-cpu | 0.007 | 0.000 | 0.007 | 0.315 |
| StickHub | 3 | cpu | 1.093 | 0.002 | 1.095 | 1.430 |
| StickHub | 3 | hip | 1.101 | 0.002 | 1.103 | 2.125 |
| StickHub | 3 | candidate-cpu | 1.046 | 0.002 | 1.048 | 1.511 |
| StickHub | 3 | candidate-hip | 1.064 | 0.002 | 1.067 | 1.808 |
| video | 3 | hip | 87.025 | 24.236 | 111.261 | 133.898 |
| video | 3 | candidate-cpu | 80.705 | 24.895 | 105.600 | 128.527 |
| video | 3 | candidate-hip | 86.713 | 24.415 | 111.128 | 133.303 |
| video | 3 | cpu | 84.809 | 25.001 | 109.810 | 132.878 |
