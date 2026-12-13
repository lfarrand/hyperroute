# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-early-bound-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.039 [0.037–0.041] | 0.038 [0.038–0.047] | 0.377 [0.374–0.423] | 0.400 [0.379–0.431] |
| StickHub | 1.112 [1.101–1.112] | 1.110 [1.102–1.158] | 1.456 [1.431–1.464] | 1.454 [1.435–1.493] |
| video | 115.167 [114.763–119.622] | 112.385 [112.315–119.200] | 115.762 [115.065–120.945] | 113.274 [113.169–117.472] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.007 [0.006–0.007] | 0.006 [0.006–0.007] | 0.311 [0.307–0.348] | 0.333 [0.310–0.359] |
| StickHub | 0.033 [0.032–0.035] | 0.032 [0.031–0.033] | 0.335 [0.334–0.341] | 0.356 [0.343–0.358] |
| video | 0.978 [0.968–1.159] | 0.979 [0.966–1.040] | 0.857 [0.849–0.921] | 0.852 [0.850–1.049] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.006 [0.006–0.006] |
| StickHub | 0.934 [0.933–0.938] | 0.939 [0.932–0.981] | 0.945 [0.925–0.950] | 0.923 [0.918–0.964] |
| video | 75.184 [75.143–78.401] | 73.452 [73.134–77.931] | 76.603 [75.669–77.974] | 73.898 [73.422–76.809] |
