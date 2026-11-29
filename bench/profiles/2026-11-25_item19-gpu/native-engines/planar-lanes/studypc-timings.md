# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.128 [0.107–0.130] | 0.129 [0.110–0.130] | 0.482 [0.473–0.487] | 0.488 [0.463–0.519] |
| StickHub | 1.258 [1.198–1.329] | 1.236 [1.168–1.310] | 1.607 [1.546–1.649] | 1.671 [1.551–1.719] |
| video | 115.689 [113.123–121.146] | 113.603 [111.571–119.056] | 114.184 [112.340–120.065] | 120.457 [114.268–122.994] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.332 [0.324–0.332] | 0.330 [0.326–0.356] |
| StickHub | 0.032 [0.032–0.033] | 0.033 [0.032–0.035] | 0.353 [0.348–0.362] | 0.367 [0.356–0.385] |
| video | 0.999 [0.982–1.043] | 0.949 [0.943–0.962] | 0.867 [0.821–0.869] | 0.929 [0.865–1.155] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.007 [0.006–0.007] |
| StickHub | 0.993 [0.955–1.047] | 0.970 [0.926–1.034] | 0.988 [0.953–1.015] | 1.037 [0.935–1.053] |
| video | 75.809 [73.569–78.641] | 74.151 [72.481–77.105] | 74.614 [74.367–78.958] | 78.673 [74.133–79.413] |
