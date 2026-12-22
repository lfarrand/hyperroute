# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-fixed-width-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.043 [0.040–0.241] | 0.050 [0.046–0.253] | 0.595 [0.563–1.324] | 0.580 [0.553–0.691] |
| StickHub | 1.271 [1.212–1.454] | 1.281 [1.196–1.400] | 1.906 [1.802–1.910] | 1.709 [1.634–2.041] |
| video | 126.656 [124.665–127.097] | 121.463 [121.114–135.612] | 125.988 [123.238–126.025] | 123.455 [122.001–123.636] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.007 [0.006–0.007] | 0.007 [0.006–0.008] | 0.480 [0.407–0.515] | 0.455 [0.402–0.492] |
| StickHub | 0.032 [0.032–0.033] | 0.033 [0.032–0.033] | 0.468 [0.456–0.497] | 0.437 [0.434–0.477] |
| video | 1.015 [1.009–1.028] | 0.995 [0.946–1.015] | 0.901 [0.879–1.036] | 0.942 [0.916–1.099] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.007 [0.006–0.007] | 0.006 [0.006–0.008] | 0.007 [0.007–0.008] | 0.007 [0.007–0.008] |
| StickHub | 1.062 [1.020–1.073] | 1.014 [0.996–1.093] | 1.112 [1.047–1.143] | 1.072 [0.997–1.123] |
| video | 83.010 [82.734–83.441] | 78.935 [78.497–94.048] | 81.889 [79.982–82.482] | 79.200 [79.180–79.490] |

## Second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.003] | 0.002 [0.002–0.002] | 0.002 [0.002–0.003] | 0.002 [0.002–0.002] |
| video | 22.598 [21.697–23.346] | 21.480 [21.158–21.845] | 22.561 [22.079–22.761] | 21.823 [21.125–22.694] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.007 [0.006–0.007] | 0.006 [0.006–0.008] | 0.007 [0.007–0.008] | 0.007 [0.007–0.008] |
| StickHub | 1.064 [1.022–1.075] | 1.016 [0.998–1.095] | 1.115 [1.049–1.145] | 1.075 [1.000–1.125] |
| video | 106.039 [104.432–106.357] | 100.415 [100.342–115.206] | 103.968 [102.543–105.243] | 101.022 [100.306–102.184] |

## Individual trials

Seconds for each board in journal order. Each combined time uses both phases from the same route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | hip | 0.007 | 0.000 | 0.007 | 1.324 |
| ecc83-pp | 1 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.253 |
| ecc83-pp | 1 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.691 |
| ecc83-pp | 1 | cpu | 0.007 | 0.000 | 0.007 | 0.241 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.046 |
| ecc83-pp | 2 | candidate-hip | 0.007 | 0.000 | 0.007 | 0.553 |
| ecc83-pp | 2 | cpu | 0.006 | 0.000 | 0.006 | 0.040 |
| ecc83-pp | 2 | hip | 0.008 | 0.000 | 0.008 | 0.563 |
| ecc83-pp | 3 | candidate-hip | 0.008 | 0.000 | 0.008 | 0.580 |
| ecc83-pp | 3 | cpu | 0.007 | 0.000 | 0.007 | 0.043 |
| ecc83-pp | 3 | hip | 0.007 | 0.000 | 0.007 | 0.595 |
| ecc83-pp | 3 | candidate-cpu | 0.008 | 0.000 | 0.008 | 0.050 |
| StickHub | 1 | candidate-cpu | 0.996 | 0.002 | 0.998 | 1.400 |
| StickHub | 1 | candidate-hip | 1.123 | 0.002 | 1.125 | 2.041 |
| StickHub | 1 | cpu | 1.062 | 0.003 | 1.064 | 1.454 |
| StickHub | 1 | hip | 1.047 | 0.002 | 1.049 | 1.906 |
| StickHub | 2 | candidate-hip | 1.072 | 0.002 | 1.075 | 1.709 |
| StickHub | 2 | cpu | 1.020 | 0.002 | 1.022 | 1.212 |
| StickHub | 2 | hip | 1.112 | 0.002 | 1.115 | 1.802 |
| StickHub | 2 | candidate-cpu | 1.093 | 0.002 | 1.095 | 1.281 |
| StickHub | 3 | cpu | 1.073 | 0.002 | 1.075 | 1.271 |
| StickHub | 3 | hip | 1.143 | 0.003 | 1.145 | 1.910 |
| StickHub | 3 | candidate-cpu | 1.014 | 0.002 | 1.016 | 1.196 |
| StickHub | 3 | candidate-hip | 0.997 | 0.002 | 1.000 | 1.634 |
| video | 1 | candidate-hip | 79.200 | 21.823 | 101.022 | 123.636 |
| video | 1 | cpu | 83.441 | 22.598 | 106.039 | 126.656 |
| video | 1 | hip | 79.982 | 22.561 | 102.543 | 123.238 |
| video | 1 | candidate-cpu | 94.048 | 21.158 | 115.206 | 135.612 |
| video | 2 | cpu | 82.734 | 21.697 | 104.432 | 124.665 |
| video | 2 | hip | 81.889 | 22.079 | 103.968 | 126.025 |
| video | 2 | candidate-cpu | 78.497 | 21.845 | 100.342 | 121.463 |
| video | 2 | candidate-hip | 79.180 | 21.125 | 100.306 | 122.001 |
| video | 3 | hip | 82.482 | 22.761 | 105.243 | 125.988 |
| video | 3 | candidate-cpu | 78.935 | 21.480 | 100.415 | 121.114 |
| video | 3 | candidate-hip | 79.490 | 22.694 | 102.184 | 123.455 |
| video | 3 | cpu | 83.010 | 23.346 | 106.357 | 127.097 |
