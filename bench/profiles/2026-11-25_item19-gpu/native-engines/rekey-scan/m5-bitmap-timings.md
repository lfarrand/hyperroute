# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-bitmap-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.015 [0.014–0.015] | 0.015 [0.014–0.015] | 0.034 [0.031–0.046] | 0.032 [0.032–0.032] |
| StickHub | 0.906 [0.899–0.907] | 0.903 [0.903–0.923] | 0.948 [0.930–0.951] | 0.927 [0.926–0.945] |
| video | 98.670 [98.103–98.748] | 98.172 [97.945–98.253] | 98.127 [97.945–98.651] | 98.018 [97.638–98.195] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.020 [0.018–0.023] | 0.019 [0.019–0.019] |
| StickHub | 0.019 [0.019–0.020] | 0.020 [0.019–0.020] | 0.032 [0.032–0.033] | 0.032 [0.032–0.033] |
| video | 0.804 [0.796–0.805] | 0.792 [0.791–0.810] | 0.355 [0.351–0.365] | 0.345 [0.339–0.347] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.005–0.006] | 0.006 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.798 [0.790–0.798] | 0.795 [0.794–0.813] | 0.815 [0.803–0.823] | 0.804 [0.798–0.819] |
| video | 68.001 [67.547–68.029] | 67.640 [67.438–67.709] | 67.953 [67.829–68.444] | 68.040 [67.743–68.056] |
