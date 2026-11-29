# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-retained-pivot-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.015] | 0.015 [0.014–0.015] | 0.032 [0.030–0.032] | 0.030 [0.029–0.031] |
| StickHub | 0.906 [0.902–0.930] | 0.897 [0.895–0.909] | 0.929 [0.927–0.929] | 0.938 [0.926–0.950] |
| video | 98.925 [98.604–100.803] | 97.981 [97.619–98.150] | 98.848 [98.462–100.350] | 97.682 [97.236–97.815] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.019 [0.018–0.019] | 0.018 [0.017–0.019] |
| StickHub | 0.020 [0.019–0.020] | 0.020 [0.019–0.020] | 0.033 [0.032–0.034] | 0.033 [0.032–0.033] |
| video | 0.810 [0.808–0.819] | 0.828 [0.820–0.834] | 0.360 [0.359–0.434] | 0.358 [0.351–0.365] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.006] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.005–0.006] |
| StickHub | 0.797 [0.793–0.818] | 0.790 [0.786–0.799] | 0.802 [0.801–0.803] | 0.814 [0.798–0.823] |
| video | 67.566 [67.485–67.758] | 67.007 [66.735–67.052] | 68.052 [67.922–69.424] | 67.151 [66.927–67.220] |
