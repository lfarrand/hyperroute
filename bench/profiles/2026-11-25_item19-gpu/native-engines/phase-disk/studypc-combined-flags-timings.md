# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-combined-flags-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.043 [0.040–0.045] | 0.043 [0.040–0.044] | 0.483 [0.466–0.495] | 0.482 [0.476–0.487] |
| StickHub | 1.171 [1.136–1.183] | 1.161 [1.155–1.177] | 1.619 [1.538–1.647] | 1.620 [1.584–1.644] |
| video | 120.831 [112.080–123.293] | 115.280 [110.577–116.083] | 123.468 [121.529–125.352] | 117.164 [110.206–118.371] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.008 [0.006–0.008] | 0.007 [0.006–0.008] | 0.396 [0.388–0.410] | 0.400 [0.398–0.401] |
| StickHub | 0.036 [0.032–0.037] | 0.037 [0.032–0.038] | 0.427 [0.406–0.427] | 0.414 [0.410–0.427] |
| video | 1.023 [0.918–1.063] | 0.957 [0.947–0.965] | 1.051 [0.940–1.240] | 0.878 [0.815–1.111] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.006] | 0.007 [0.006–0.007] | 0.007 [0.006–0.007] |
| StickHub | 0.986 [0.952–1.007] | 0.974 [0.973–0.997] | 0.990 [0.927–1.042] | 1.011 [0.986–1.026] |
| video | 78.583 [73.573–80.460] | 77.061 [74.324–78.485] | 80.329 [79.107–83.379] | 78.399 [74.335–78.761] |

## Second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.003 [0.002–0.003] | 0.002 [0.002–0.003] | 0.003 [0.002–0.003] | 0.002 [0.002–0.002] |
| video | 21.984 [20.012–22.010] | 19.291 [18.985–20.476] | 21.951 [21.680–22.384] | 20.278 [18.675–20.900] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.006] | 0.007 [0.006–0.007] | 0.007 [0.006–0.007] |
| StickHub | 0.989 [0.954–1.009] | 0.976 [0.975–0.999] | 0.993 [0.929–1.044] | 1.013 [0.989–1.029] |
| video | 100.593 [93.585–102.444] | 97.536 [93.309–97.776] | 102.713 [101.057–105.059] | 98.677 [93.010–99.661] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | hip | 0.006 | 0.000 | 0.006 | 0.466 |
| ecc83-pp | 1 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.040 |
| ecc83-pp | 1 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.476 |
| ecc83-pp | 1 | cpu | 0.007 | 0.000 | 0.007 | 0.040 |
| StickHub | 1 | candidate-cpu | 0.997 | 0.003 | 0.999 | 1.177 |
| StickHub | 1 | candidate-hip | 0.986 | 0.002 | 0.989 | 1.584 |
| StickHub | 1 | cpu | 1.007 | 0.002 | 1.009 | 1.183 |
| StickHub | 1 | hip | 1.042 | 0.003 | 1.044 | 1.647 |
| video | 1 | candidate-hip | 78.761 | 20.900 | 99.661 | 118.371 |
| video | 1 | cpu | 80.460 | 21.984 | 102.444 | 123.293 |
| video | 1 | hip | 83.379 | 21.680 | 105.059 | 125.352 |
| video | 1 | candidate-cpu | 77.061 | 20.476 | 97.536 | 116.083 |
| video | 2 | cpu | 78.583 | 22.010 | 100.593 | 120.831 |
| video | 2 | hip | 80.329 | 22.384 | 102.713 | 123.468 |
| video | 2 | candidate-cpu | 78.485 | 19.291 | 97.776 | 115.280 |
| video | 2 | candidate-hip | 78.399 | 20.278 | 98.677 | 117.164 |
| StickHub | 2 | candidate-hip | 1.026 | 0.002 | 1.029 | 1.620 |
| StickHub | 2 | cpu | 0.986 | 0.003 | 0.989 | 1.171 |
| StickHub | 2 | hip | 0.927 | 0.002 | 0.929 | 1.538 |
| StickHub | 2 | candidate-cpu | 0.973 | 0.002 | 0.975 | 1.161 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.043 |
| ecc83-pp | 2 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.482 |
| ecc83-pp | 2 | cpu | 0.006 | 0.000 | 0.006 | 0.045 |
| ecc83-pp | 2 | hip | 0.007 | 0.000 | 0.007 | 0.483 |
| ecc83-pp | 3 | candidate-hip | 0.006 | 0.000 | 0.006 | 0.487 |
| ecc83-pp | 3 | cpu | 0.006 | 0.000 | 0.006 | 0.043 |
| ecc83-pp | 3 | hip | 0.007 | 0.000 | 0.007 | 0.495 |
| ecc83-pp | 3 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.044 |
| StickHub | 3 | cpu | 0.952 | 0.003 | 0.954 | 1.136 |
| StickHub | 3 | hip | 0.990 | 0.003 | 0.993 | 1.619 |
| StickHub | 3 | candidate-cpu | 0.974 | 0.002 | 0.976 | 1.155 |
| StickHub | 3 | candidate-hip | 1.011 | 0.002 | 1.013 | 1.644 |
| video | 3 | hip | 79.107 | 21.951 | 101.057 | 121.529 |
| video | 3 | candidate-cpu | 74.324 | 18.985 | 93.309 | 110.577 |
| video | 3 | candidate-hip | 74.335 | 18.675 | 93.010 | 110.206 |
| video | 3 | cpu | 73.573 | 20.012 | 93.585 | 112.080 |
