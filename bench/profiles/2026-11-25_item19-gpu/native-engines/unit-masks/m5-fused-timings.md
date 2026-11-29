# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-fused-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.015] | 0.015 [0.014–0.015] | 0.032 [0.030–0.032] | 0.030 [0.030–0.032] |
| StickHub | 0.908 [0.901–0.911] | 0.911 [0.903–0.936] | 0.932 [0.930–0.956] | 0.940 [0.930–0.944] |
| video | 100.291 [99.652–100.316] | 99.892 [99.827–100.152] | 99.751 [99.648–99.771] | 99.330 [99.312–99.892] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.019 [0.018–0.019] | 0.018 [0.017–0.018] |
| StickHub | 0.019 [0.019–0.020] | 0.019 [0.019–0.020] | 0.033 [0.033–0.034] | 0.033 [0.032–0.038] |
| video | 0.815 [0.812–0.820] | 0.821 [0.817–0.824] | 0.357 [0.354–0.360] | 0.353 [0.348–0.355] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.797 [0.790–0.800] | 0.799 [0.792–0.811] | 0.805 [0.805–0.831] | 0.811 [0.807–0.815] |
| video | 68.671 [68.216–68.709] | 68.619 [68.524–68.750] | 68.709 [68.641–68.715] | 68.545 [68.522–68.879] |
