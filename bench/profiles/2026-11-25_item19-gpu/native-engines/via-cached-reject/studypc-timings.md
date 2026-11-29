# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.149 [0.146–0.153] | 0.150 [0.148–0.155] | 0.479 [0.475–0.484] | 0.486 [0.481–0.491] |
| StickHub | 1.176 [1.166–1.204] | 1.233 [1.225–1.239] | 1.540 [1.518–1.552] | 1.555 [1.540–1.601] |
| video | 114.890 [114.304–116.158] | 113.625 [112.648–116.014] | 115.912 [114.977–116.563] | 113.563 [112.836–113.932] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.295 [0.295–0.304] | 0.303 [0.300–0.306] |
| StickHub | 0.031 [0.031–0.032] | 0.031 [0.031–0.032] | 0.323 [0.316–0.329] | 0.327 [0.321–0.336] |
| video | 0.965 [0.965–0.966] | 0.986 [0.953–1.006] | 0.816 [0.797–0.873] | 0.843 [0.822–0.847] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.005–0.006] | 0.006 [0.006–0.006] | 0.007 [0.006–0.007] | 0.007 [0.006–0.007] |
| StickHub | 0.903 [0.893–0.928] | 0.952 [0.940–0.952] | 0.926 [0.910–0.936] | 0.951 [0.927–0.960] |
| video | 75.450 [74.649–75.873] | 74.768 [74.162–76.528] | 76.237 [75.583–76.344] | 75.594 [74.615–75.811] |
