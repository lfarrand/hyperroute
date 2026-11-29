# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-retained-pivot-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.042 [0.039–0.048] | 0.041 [0.040–0.043] | 0.401 [0.397–0.483] | 0.405 [0.399–0.437] |
| StickHub | 1.227 [1.216–1.241] | 1.209 [1.193–1.274] | 1.665 [1.595–1.666] | 1.585 [1.541–1.614] |
| video | 120.893 [120.850–121.405] | 121.601 [120.929–122.205] | 120.636 [119.548–122.593] | 121.403 [120.449–123.077] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.007 [0.006–0.007] | 0.007 [0.006–0.007] | 0.330 [0.327–0.359] | 0.335 [0.328–0.361] |
| StickHub | 0.033 [0.032–0.033] | 0.032 [0.032–0.033] | 0.357 [0.351–0.452] | 0.359 [0.347–0.399] |
| video | 1.014 [0.960–1.038] | 0.970 [0.955–1.000] | 0.853 [0.845–0.888] | 0.900 [0.835–1.191] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] |
| StickHub | 1.043 [1.033–1.059] | 1.032 [1.018–1.096] | 1.056 [1.021–1.084] | 1.000 [0.999–1.071] |
| video | 78.932 [78.800–79.826] | 78.877 [78.842–79.842] | 79.276 [78.358–79.631] | 78.986 [78.822–79.927] |
