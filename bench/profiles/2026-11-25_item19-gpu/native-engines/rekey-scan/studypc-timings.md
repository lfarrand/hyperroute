# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.156 [0.156–0.169] | 0.153 [0.151–0.175] | 0.530 [0.529–0.531] | 0.520 [0.514–0.544] |
| StickHub | 1.332 [1.299–1.348] | 1.293 [1.286–1.325] | 1.724 [1.637–1.804] | 1.711 [1.693–1.758] |
| video | 121.153 [120.153–121.624] | 121.566 [119.325–129.604] | 121.201 [121.190–121.843] | 123.340 [119.357–126.901] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.007 [0.006–0.007] | 0.007 [0.006–0.007] | 0.348 [0.345–0.352] | 0.336 [0.330–0.350] |
| StickHub | 0.033 [0.032–0.035] | 0.033 [0.031–0.033] | 0.354 [0.354–0.393] | 0.377 [0.361–0.381] |
| video | 0.956 [0.926–0.969] | 0.973 [0.959–0.973] | 0.864 [0.807–0.867] | 0.923 [0.867–0.953] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.006 [0.006–0.006] | 0.007 [0.007–0.007] |
| StickHub | 1.038 [1.007–1.048] | 0.997 [0.995–1.018] | 1.029 [0.992–1.072] | 1.043 [1.006–1.080] |
| video | 79.368 [78.218–79.610] | 79.508 [78.075–81.677] | 79.398 [78.562–79.679] | 80.489 [78.721–84.920] |
