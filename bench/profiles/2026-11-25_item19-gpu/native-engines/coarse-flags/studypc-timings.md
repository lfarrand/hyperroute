# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.169 [0.159–0.169] | 0.160 [0.160–0.165] | 0.517 [0.504–0.541] | 0.515 [0.513–0.518] |
| StickHub | 1.208 [1.180–1.265] | 1.271 [1.257–1.274] | 1.540 [1.531–1.662] | 1.600 [1.541–1.614] |
| video | 116.970 [114.921–118.514] | 115.184 [114.109–117.070] | 116.181 [114.866–116.856] | 113.002 [112.363–113.974] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.006] | 0.326 [0.315–0.340] | 0.321 [0.318–0.324] |
| StickHub | 0.033 [0.031–0.033] | 0.032 [0.031–0.032] | 0.336 [0.317–0.346] | 0.334 [0.322–0.348] |
| video | 0.958 [0.938–0.987] | 0.948 [0.947–0.961] | 0.836 [0.819–0.860] | 0.766 [0.750–0.767] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.007 [0.006–0.007] |
| StickHub | 0.917 [0.892–0.970] | 0.974 [0.963–0.977] | 0.921 [0.907–1.008] | 0.947 [0.926–0.981] |
| video | 76.094 [74.668–77.537] | 75.527 [74.755–77.265] | 74.829 [74.522–75.738] | 75.156 [74.855–75.253] |
