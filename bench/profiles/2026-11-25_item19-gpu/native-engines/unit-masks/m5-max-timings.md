# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-max-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.014] | 0.015 [0.014–0.015] | 0.031 [0.030–0.034] | 0.035 [0.034–0.038] |
| StickHub | 0.903 [0.895–0.903] | 0.901 [0.898–0.902] | 0.928 [0.923–0.931] | 0.931 [0.931–0.940] |
| video | 99.490 [99.023–99.564] | 99.523 [99.233–100.151] | 99.117 [98.834–99.202] | 99.176 [99.092–99.305] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.018 [0.017–0.022] | 0.023 [0.021–0.024] |
| StickHub | 0.019 [0.019–0.020] | 0.019 [0.019–0.020] | 0.033 [0.032–0.035] | 0.036 [0.036–0.037] |
| video | 0.808 [0.806–0.809] | 0.809 [0.809–0.812] | 0.357 [0.353–0.360] | 0.363 [0.359–0.367] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.006] | 0.006 [0.005–0.006] | 0.006 [0.005–0.006] |
| StickHub | 0.793 [0.787–0.793] | 0.792 [0.790–0.792] | 0.801 [0.796–0.807] | 0.803 [0.800–0.809] |
| video | 68.119 [67.739–68.201] | 68.280 [68.073–68.743] | 68.251 [68.106–68.257] | 68.387 [68.292–68.604] |
