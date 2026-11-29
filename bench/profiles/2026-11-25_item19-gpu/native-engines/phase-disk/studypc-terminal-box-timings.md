# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-terminal-box-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.040 [0.039–0.041] | 0.041 [0.041–0.046] | 0.450 [0.448–0.452] | 0.445 [0.441–0.451] |
| StickHub | 1.222 [1.216–1.245] | 1.193 [1.175–1.203] | 1.644 [1.591–1.652] | 1.625 [1.603–1.639] |
| video | 122.175 [120.965–126.007] | 119.115 [118.528–120.401] | 121.137 [120.980–124.471] | 120.891 [119.910–121.223] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.007 [0.006–0.007] | 0.376 [0.374–0.380] | 0.375 [0.368–0.381] |
| StickHub | 0.033 [0.033–0.036] | 0.032 [0.031–0.033] | 0.401 [0.389–0.406] | 0.402 [0.398–0.411] |
| video | 1.014 [0.981–1.042] | 0.954 [0.948–0.959] | 0.912 [0.862–0.912] | 0.859 [0.854–0.874] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.007 [0.006–0.007] | 0.007 [0.007–0.007] |
| StickHub | 1.039 [1.035–1.040] | 1.012 [0.993–1.015] | 1.055 [1.017–1.058] | 1.032 [1.007–1.048] |
| video | 79.687 [78.612–80.514] | 76.884 [76.706–78.117] | 79.160 [79.067–80.956] | 78.039 [77.887–78.231] |

## Second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 22.034 [21.866–24.874] | 21.919 [21.602–21.949] | 21.835 [21.755–23.177] | 22.474 [21.699–22.691] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.007 [0.006–0.007] | 0.007 [0.007–0.007] |
| StickHub | 1.041 [1.037–1.043] | 1.014 [0.996–1.018] | 1.057 [1.019–1.061] | 1.035 [1.009–1.050] |
| video | 101.554 [100.646–105.388] | 98.834 [98.308–100.035] | 100.995 [100.822–104.132] | 100.578 [99.738–100.705] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | hip | 0.006 | 0.000 | 0.006 | 0.450 |
| ecc83-pp | 1 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.046 |
| ecc83-pp | 1 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.441 |
| ecc83-pp | 1 | cpu | 0.006 | 0.000 | 0.006 | 0.041 |
| StickHub | 1 | candidate-cpu | 1.015 | 0.002 | 1.018 | 1.203 |
| StickHub | 1 | candidate-hip | 1.032 | 0.002 | 1.035 | 1.625 |
| StickHub | 1 | cpu | 1.039 | 0.002 | 1.041 | 1.222 |
| StickHub | 1 | hip | 1.058 | 0.002 | 1.061 | 1.652 |
| video | 1 | candidate-hip | 78.231 | 22.474 | 100.705 | 121.223 |
| video | 1 | cpu | 80.514 | 24.874 | 105.388 | 126.007 |
| video | 1 | hip | 80.956 | 23.177 | 104.132 | 124.471 |
| video | 1 | candidate-cpu | 78.117 | 21.919 | 100.035 | 120.401 |
| video | 2 | cpu | 78.612 | 22.034 | 100.646 | 120.965 |
| video | 2 | hip | 79.067 | 21.755 | 100.822 | 120.980 |
| video | 2 | candidate-cpu | 76.706 | 21.602 | 98.308 | 118.528 |
| video | 2 | candidate-hip | 78.039 | 21.699 | 99.738 | 119.910 |
| StickHub | 2 | candidate-hip | 1.007 | 0.002 | 1.009 | 1.603 |
| StickHub | 2 | cpu | 1.040 | 0.002 | 1.043 | 1.245 |
| StickHub | 2 | hip | 1.017 | 0.002 | 1.019 | 1.591 |
| StickHub | 2 | candidate-cpu | 1.012 | 0.002 | 1.014 | 1.193 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.041 |
| ecc83-pp | 2 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.451 |
| ecc83-pp | 2 | cpu | 0.006 | 0.000 | 0.006 | 0.040 |
| ecc83-pp | 2 | hip | 0.007 | 0.000 | 0.007 | 0.448 |
| ecc83-pp | 3 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.445 |
| ecc83-pp | 3 | cpu | 0.006 | 0.000 | 0.006 | 0.039 |
| ecc83-pp | 3 | hip | 0.007 | 0.000 | 0.007 | 0.452 |
| ecc83-pp | 3 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.041 |
| StickHub | 3 | cpu | 1.035 | 0.002 | 1.037 | 1.216 |
| StickHub | 3 | hip | 1.055 | 0.002 | 1.057 | 1.644 |
| StickHub | 3 | candidate-cpu | 0.993 | 0.002 | 0.996 | 1.175 |
| StickHub | 3 | candidate-hip | 1.048 | 0.002 | 1.050 | 1.639 |
| video | 3 | hip | 79.160 | 21.835 | 100.995 | 121.137 |
| video | 3 | candidate-cpu | 76.884 | 21.949 | 98.834 | 119.115 |
| video | 3 | candidate-hip | 77.887 | 22.691 | 100.578 | 120.891 |
| video | 3 | cpu | 79.687 | 21.866 | 101.554 | 122.175 |
