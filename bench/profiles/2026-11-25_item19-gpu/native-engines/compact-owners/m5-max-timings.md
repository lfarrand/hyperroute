# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-max-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.014] | 0.015 [0.014–0.015] | 0.030 [0.029–0.048] | 0.031 [0.029–0.046] |
| StickHub | 0.904 [0.892–0.912] | 0.904 [0.903–0.920] | 0.936 [0.919–0.949] | 0.948 [0.934–0.961] |
| video | 99.302 [98.727–99.580] | 98.279 [98.207–98.433] | 98.114 [96.545–98.466] | 98.561 [98.187–100.081] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.018 [0.017–0.034] | 0.018 [0.017–0.033] |
| StickHub | 0.019 [0.019–0.019] | 0.019 [0.019–0.020] | 0.032 [0.032–0.047] | 0.033 [0.032–0.049] |
| video | 0.808 [0.799–0.811] | 0.801 [0.791–0.810] | 0.349 [0.349–0.355] | 0.363 [0.353–0.377] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.005–0.006] | 0.006 [0.005–0.006] |
| StickHub | 0.795 [0.781–0.799] | 0.796 [0.792–0.809] | 0.808 [0.795–0.812] | 0.818 [0.810–0.821] |
| video | 68.087 [67.649–68.512] | 67.276 [67.176–67.453] | 67.611 [66.240–67.850] | 67.813 [67.676–68.890] |
