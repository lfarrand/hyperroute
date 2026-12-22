# Deferred corner via offers on StudyPC

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-corner-via-offers-timings.zip)

**Host overlap prevents an isolated speed verdict.** A separate 32-thread router shared StudyPC during all eight first-round ecc83-pp and StickHub trials and the first candidate HIP video trial. The latter was suspended for 989.281 s during second chance. It recorded 85.996 s negotiation, 1,013.690 s second chance, 1,099.686 s combined and 1,122.155 s whole process time. All nine observations remain in the tables and ranges below. [Affected processes and trials](studypc-corner-via-offers-host-use.json)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.044 [0.042–0.166] | 0.043 [0.041–1.265] | 0.486 [0.480–1.055] | 0.467 [0.454–0.732] |
| StickHub | 1.317 [1.209–1.452] | 1.251 [1.235–1.533] | 1.774 [1.723–1.965] | 1.707 [1.677–1.920] |
| video | 132.333 [128.060–143.354] | 130.359 [127.572–132.368] | 138.888 [127.912–162.902] | 130.210 [127.955–1122.155] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.009 [0.007–0.009] | 0.007 [0.006–0.007] | 0.402 [0.394–0.485] | 0.389 [0.378–0.541] |
| StickHub | 0.033 [0.033–0.036] | 0.033 [0.033–0.036] | 0.452 [0.404–0.507] | 0.396 [0.384–0.513] |
| video | 1.003 [0.954–1.025] | 0.979 [0.954–1.010] | 1.087 [0.902–1.128] | 0.920 [0.895–1.076] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.007 [0.007–0.007] | 0.007 [0.006–0.007] | 0.007 [0.007–0.009] | 0.007 [0.007–0.007] |
| StickHub | 1.040 [1.023–1.229] | 1.065 [1.052–1.209] | 1.132 [1.113–1.156] | 1.097 [1.061–1.128] |
| video | 84.384 [83.545–89.941] | 83.735 [82.211–84.104] | 91.791 [83.086–111.125] | 84.348 [83.192–85.996] |

## Second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.003] | 0.002 [0.002–0.003] | 0.002 [0.002–0.003] | 0.003 [0.002–0.003] |
| video | 23.745 [23.228–27.858] | 24.000 [23.451–25.076] | 24.575 [23.627–24.589] | 24.434 [22.694–1013.690] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.007 [0.007–0.007] | 0.007 [0.006–0.007] | 0.007 [0.007–0.009] | 0.007 [0.007–0.007] |
| StickHub | 1.043 [1.026–1.232] | 1.067 [1.054–1.212] | 1.134 [1.115–1.158] | 1.099 [1.063–1.130] |
| video | 108.129 [106.773–117.799] | 108.104 [105.662–108.811] | 116.366 [106.713–135.714] | 108.782 [105.885–1099.686] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | hip | 0.007 | 0.000 | 0.007 | 1.055 |
| ecc83-pp | 1 | candidate-cpu | 0.007 | 0.000 | 0.007 | 1.265 |
| ecc83-pp | 1 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.732 |
| ecc83-pp | 1 | cpu | 0.007 | 0.000 | 0.007 | 0.166 |
| StickHub | 1 | candidate-cpu | 1.209 | 0.003 | 1.212 | 1.533 |
| StickHub | 1 | candidate-hip | 1.097 | 0.003 | 1.099 | 1.920 |
| StickHub | 1 | cpu | 1.040 | 0.002 | 1.043 | 1.317 |
| StickHub | 1 | hip | 1.156 | 0.002 | 1.158 | 1.965 |
| video | 1 | candidate-hip | 85.996 | 1013.690 | 1099.686 | 1122.155 |
| video | 1 | cpu | 84.384 | 23.745 | 108.129 | 132.333 |
| video | 1 | hip | 91.791 | 24.575 | 116.366 | 138.888 |
| video | 1 | candidate-cpu | 83.735 | 25.076 | 108.811 | 132.368 |
| video | 2 | cpu | 89.941 | 27.858 | 117.799 | 143.354 |
| video | 2 | hip | 111.125 | 24.589 | 135.714 | 162.902 |
| video | 2 | candidate-cpu | 84.104 | 24.000 | 108.104 | 130.359 |
| video | 2 | candidate-hip | 84.348 | 24.434 | 108.782 | 130.210 |
| StickHub | 2 | candidate-hip | 1.128 | 0.003 | 1.130 | 1.707 |
| StickHub | 2 | cpu | 1.023 | 0.002 | 1.026 | 1.209 |
| StickHub | 2 | hip | 1.132 | 0.002 | 1.134 | 1.723 |
| StickHub | 2 | candidate-cpu | 1.052 | 0.002 | 1.054 | 1.235 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.041 |
| ecc83-pp | 2 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.454 |
| ecc83-pp | 2 | cpu | 0.007 | 0.000 | 0.007 | 0.042 |
| ecc83-pp | 2 | hip | 0.007 | 0.000 | 0.007 | 0.480 |
| ecc83-pp | 3 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.467 |
| ecc83-pp | 3 | cpu | 0.007 | 0.000 | 0.007 | 0.044 |
| ecc83-pp | 3 | hip | 0.009 | 0.000 | 0.009 | 0.486 |
| ecc83-pp | 3 | candidate-cpu | 0.007 | 0.000 | 0.007 | 0.043 |
| StickHub | 3 | cpu | 1.229 | 0.003 | 1.232 | 1.452 |
| StickHub | 3 | hip | 1.113 | 0.003 | 1.115 | 1.774 |
| StickHub | 3 | candidate-cpu | 1.065 | 0.002 | 1.067 | 1.251 |
| StickHub | 3 | candidate-hip | 1.061 | 0.002 | 1.063 | 1.677 |
| video | 3 | hip | 83.086 | 23.627 | 106.713 | 127.912 |
| video | 3 | candidate-cpu | 82.211 | 23.451 | 105.662 | 127.572 |
| video | 3 | candidate-hip | 83.192 | 22.694 | 105.885 | 127.955 |
| video | 3 | cpu | 83.545 | 23.228 | 106.773 | 128.060 |
