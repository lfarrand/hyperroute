# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-via-empty-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.041 [0.041–0.042] | 0.042 [0.041–0.045] | 0.449 [0.442–0.465] | 0.449 [0.441–0.462] |
| StickHub | 1.196 [1.191–1.245] | 1.214 [1.198–1.220] | 1.638 [1.600–1.640] | 1.636 [1.620–1.640] |
| video | 121.004 [120.495–121.413] | 122.929 [121.693–129.843] | 120.550 [120.294–121.502] | 121.781 [121.566–123.773] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] | 0.370 [0.367–0.386] | 0.375 [0.367–0.386] |
| StickHub | 0.032 [0.032–0.033] | 0.033 [0.032–0.036] | 0.394 [0.392–0.401] | 0.402 [0.393–0.409] |
| video | 0.984 [0.972–1.012] | 0.979 [0.972–0.995] | 0.896 [0.865–0.903] | 0.891 [0.880–0.955] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] |
| StickHub | 1.015 [1.011–1.061] | 1.030 [1.016–1.034] | 1.045 [1.022–1.048] | 1.040 [1.031–1.054] |
| video | 78.920 [78.594–79.209] | 79.870 [79.506–85.342] | 78.933 [78.777–79.075] | 79.651 [79.098–80.981] |

## Second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.003] | 0.002 [0.002–0.003] | 0.002 [0.002–0.002] |
| video | 21.669 [21.660–21.904] | 22.321 [21.745–23.113] | 21.391 [21.363–21.954] | 22.162 [21.822–22.321] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] |
| StickHub | 1.017 [1.013–1.063] | 1.032 [1.018–1.037] | 1.048 [1.024–1.051] | 1.042 [1.033–1.056] |
| video | 100.589 [100.254–101.113] | 102.191 [101.251–108.455] | 100.296 [100.168–101.029] | 101.473 [101.261–103.301] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | hip | 0.006 | 0.000 | 0.006 | 0.465 |
| ecc83-pp | 1 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.045 |
| ecc83-pp | 1 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.462 |
| ecc83-pp | 1 | cpu | 0.006 | 0.000 | 0.006 | 0.042 |
| StickHub | 1 | candidate-cpu | 1.016 | 0.002 | 1.018 | 1.198 |
| StickHub | 1 | candidate-hip | 1.031 | 0.002 | 1.033 | 1.620 |
| StickHub | 1 | cpu | 1.011 | 0.002 | 1.013 | 1.191 |
| StickHub | 1 | hip | 1.045 | 0.003 | 1.048 | 1.640 |
| video | 1 | candidate-hip | 79.098 | 22.162 | 101.261 | 121.781 |
| video | 1 | cpu | 78.594 | 21.660 | 100.254 | 120.495 |
| video | 1 | hip | 79.075 | 21.954 | 101.029 | 121.502 |
| video | 1 | candidate-cpu | 79.870 | 22.321 | 102.191 | 122.929 |
| video | 2 | cpu | 79.209 | 21.904 | 101.113 | 121.413 |
| video | 2 | hip | 78.933 | 21.363 | 100.296 | 120.294 |
| video | 2 | candidate-cpu | 79.506 | 21.745 | 101.251 | 121.693 |
| video | 2 | candidate-hip | 79.651 | 21.822 | 101.473 | 121.566 |
| StickHub | 2 | candidate-hip | 1.040 | 0.002 | 1.042 | 1.640 |
| StickHub | 2 | cpu | 1.061 | 0.002 | 1.063 | 1.245 |
| StickHub | 2 | hip | 1.048 | 0.002 | 1.051 | 1.638 |
| StickHub | 2 | candidate-cpu | 1.034 | 0.003 | 1.037 | 1.220 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.042 |
| ecc83-pp | 2 | candidate-hip | 0.006 | 0.000 | 0.006 | 0.449 |
| ecc83-pp | 2 | cpu | 0.006 | 0.000 | 0.006 | 0.041 |
| ecc83-pp | 2 | hip | 0.006 | 0.000 | 0.006 | 0.449 |
| ecc83-pp | 3 | candidate-hip | 0.006 | 0.000 | 0.006 | 0.441 |
| ecc83-pp | 3 | cpu | 0.006 | 0.000 | 0.006 | 0.041 |
| ecc83-pp | 3 | hip | 0.006 | 0.000 | 0.006 | 0.442 |
| ecc83-pp | 3 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.041 |
| StickHub | 3 | cpu | 1.015 | 0.002 | 1.017 | 1.196 |
| StickHub | 3 | hip | 1.022 | 0.002 | 1.024 | 1.600 |
| StickHub | 3 | candidate-cpu | 1.030 | 0.002 | 1.032 | 1.214 |
| StickHub | 3 | candidate-hip | 1.054 | 0.002 | 1.056 | 1.636 |
| video | 3 | hip | 78.777 | 21.391 | 100.168 | 120.550 |
| video | 3 | candidate-cpu | 85.342 | 23.113 | 108.455 | 129.843 |
| video | 3 | candidate-hip | 80.981 | 22.321 | 103.301 | 123.773 |
| video | 3 | cpu | 78.920 | 21.669 | 100.589 | 121.004 |
