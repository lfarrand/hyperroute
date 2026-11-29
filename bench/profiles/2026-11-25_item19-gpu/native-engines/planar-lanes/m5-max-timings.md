# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-max-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.014] | 0.015 [0.015–0.015] | 0.031 [0.030–0.032] | 0.031 [0.030–0.035] |
| StickHub | 0.908 [0.905–0.927] | 0.923 [0.906–0.962] | 0.942 [0.937–0.970] | 0.948 [0.937–0.952] |
| video | 99.929 [99.881–99.948] | 99.685 [99.493–99.719] | 99.918 [99.898–99.957] | 99.518 [99.512–99.541] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.019 [0.018–0.019] | 0.018 [0.018–0.021] |
| StickHub | 0.020 [0.019–0.020] | 0.020 [0.020–0.020] | 0.033 [0.033–0.036] | 0.033 [0.032–0.034] |
| video | 0.811 [0.811–0.815] | 0.804 [0.803–0.806] | 0.355 [0.355–0.359] | 0.344 [0.342–0.346] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.798 [0.795–0.814] | 0.810 [0.797–0.847] | 0.817 [0.811–0.825] | 0.821 [0.810–0.823] |
| video | 68.417 [68.391–68.492] | 68.033 [67.997–68.144] | 68.816 [68.776–68.851] | 68.338 [68.288–68.390] |
