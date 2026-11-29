# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-bitmap-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.041 [0.040–0.042] | 0.041 [0.039–0.041] | 0.402 [0.398–0.425] | 0.414 [0.406–0.430] |
| StickHub | 1.201 [1.173–1.226] | 1.238 [1.213–1.253] | 1.554 [1.513–1.570] | 1.636 [1.618–1.688] |
| video | 122.252 [121.441–122.561] | 120.367 [120.333–122.947] | 121.876 [121.096–122.615] | 121.277 [120.411–121.582] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.007 [0.006–0.007] | 0.330 [0.328–0.349] | 0.342 [0.335–0.359] |
| StickHub | 0.032 [0.031–0.032] | 0.032 [0.032–0.034] | 0.358 [0.345–0.372] | 0.362 [0.355–0.364] |
| video | 1.008 [0.964–1.017] | 0.991 [0.949–0.998] | 0.848 [0.846–0.872] | 0.859 [0.824–0.866] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] |
| StickHub | 1.022 [0.997–1.044] | 1.055 [1.031–1.064] | 1.003 [0.988–1.012] | 1.083 [1.061–1.126] |
| video | 79.659 [79.224–79.747] | 79.417 [79.207–80.342] | 79.894 [78.979–80.013] | 79.278 [79.228–79.584] |
