# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-max-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.015] | 0.015 [0.015–0.015] | 0.031 [0.030–0.032] | 0.032 [0.031–0.036] |
| StickHub | 0.911 [0.907–0.911] | 0.909 [0.909–0.912] | 0.937 [0.926–0.942] | 0.954 [0.934–0.961] |
| video | 100.311 [99.944–100.372] | 99.848 [99.564–100.030] | 99.941 [99.794–100.122] | 99.654 [99.340–99.691] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.019 [0.018–0.019] | 0.019 [0.018–0.023] |
| StickHub | 0.020 [0.020–0.020] | 0.020 [0.019–0.020] | 0.033 [0.031–0.038] | 0.032 [0.032–0.033] |
| video | 0.816 [0.814–0.820] | 0.809 [0.806–0.809] | 0.363 [0.355–0.366] | 0.362 [0.355–0.365] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.800 [0.797–0.802] | 0.800 [0.799–0.800] | 0.809 [0.803–0.810] | 0.828 [0.809–0.834] |
| video | 68.732 [68.516–68.737] | 68.780 [68.577–69.002] | 68.801 [68.769–68.900] | 68.991 [68.763–69.104] |
