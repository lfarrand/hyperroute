# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-fused-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.042 [0.040–0.153] | 0.043 [0.041–0.154] | 0.403 [0.398–0.532] | 0.407 [0.399–0.543] |
| StickHub | 1.186 [1.154–1.352] | 1.198 [1.196–1.368] | 1.584 [1.516–1.854] | 1.604 [1.536–1.765] |
| video | 123.902 [120.620–127.088] | 121.874 [120.628–123.965] | 122.171 [121.447–125.860] | 121.237 [119.943–127.612] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.333 [0.330–0.340] | 0.336 [0.326–0.356] |
| StickHub | 0.033 [0.032–0.034] | 0.033 [0.032–0.035] | 0.358 [0.357–0.432] | 0.365 [0.358–0.376] |
| video | 0.983 [0.965–1.032] | 0.984 [0.969–1.035] | 0.926 [0.829–0.959] | 0.848 [0.827–1.002] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] | 0.007 [0.007–0.008] |
| StickHub | 1.005 [0.977–1.058] | 1.013 [1.013–1.067] | 1.044 [0.978–1.105] | 1.054 [0.991–1.070] |
| video | 80.817 [78.846–82.298] | 79.403 [77.975–81.188] | 80.556 [79.147–81.582] | 78.940 [78.233–80.407] |
