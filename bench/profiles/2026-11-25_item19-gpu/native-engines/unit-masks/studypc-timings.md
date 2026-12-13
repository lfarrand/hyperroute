# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.183 [0.178–0.189] | 0.183 [0.182–0.194] | 0.511 [0.507–0.558] | 0.693 [0.692–0.728] |
| StickHub | 1.234 [1.219–1.248] | 1.231 [1.213–1.251] | 1.568 [1.541–1.695] | 1.811 [1.799–1.829] |
| video | 114.918 [112.519–117.787] | 114.542 [113.547–115.691] | 113.128 [113.094–114.281] | 115.532 [114.513–118.281] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.006] | 0.300 [0.295–0.316] | 0.472 [0.468–0.504] |
| StickHub | 0.032 [0.031–0.036] | 0.031 [0.031–0.033] | 0.340 [0.328–0.375] | 0.505 [0.495–0.527] |
| video | 0.947 [0.931–1.009] | 0.948 [0.928–0.963] | 0.847 [0.831–0.870] | 1.004 [0.959–1.366] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] |
| StickHub | 0.916 [0.907–0.917] | 0.917 [0.895–0.936] | 0.912 [0.899–0.965] | 0.968 [0.941–0.978] |
| video | 75.073 [73.689–78.436] | 74.899 [74.450–75.162] | 74.375 [74.049–74.983] | 75.727 [75.011–76.793] |
