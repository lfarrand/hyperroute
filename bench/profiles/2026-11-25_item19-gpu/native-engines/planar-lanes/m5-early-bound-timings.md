# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-early-bound-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.015 [0.014–0.016] | 0.015 [0.015–0.019] | 0.033 [0.032–0.033] | 0.036 [0.031–0.039] |
| StickHub | 0.897 [0.883–0.924] | 0.906 [0.883–0.930] | 0.927 [0.925–0.933] | 0.926 [0.916–0.932] |
| video | 98.927 [98.551–99.113] | 97.309 [97.166–97.363] | 98.929 [98.732–98.963] | 97.081 [96.047–97.128] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.019 [0.019–0.020] | 0.022 [0.019–0.023] |
| StickHub | 0.019 [0.019–0.020] | 0.019 [0.019–0.019] | 0.032 [0.031–0.032] | 0.032 [0.032–0.033] |
| video | 0.811 [0.801–0.814] | 0.802 [0.793–0.804] | 0.350 [0.350–0.354] | 0.340 [0.337–0.341] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.005–0.006] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.005–0.008] |
| StickHub | 0.788 [0.776–0.815] | 0.797 [0.776–0.808] | 0.801 [0.798–0.807] | 0.796 [0.791–0.808] |
| video | 67.740 [67.506–67.848] | 66.513 [66.386–66.544] | 68.230 [68.022–68.272] | 66.667 [65.940–66.721] |
