# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-via-signature-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.014] | 0.015 [0.014–0.015] | 0.033 [0.029–0.045] | 0.032 [0.031–0.033] |
| StickHub | 0.906 [0.882–0.936] | 0.912 [0.910–0.919] | 0.939 [0.915–0.959] | 0.938 [0.928–0.942] |
| video | 99.559 [99.355–99.999] | 99.497 [99.181–99.699] | 99.659 [99.435–99.954] | 99.427 [98.174–99.498] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.020 [0.017–0.031] | 0.020 [0.019–0.020] |
| StickHub | 0.019 [0.019–0.020] | 0.020 [0.019–0.020] | 0.033 [0.033–0.037] | 0.033 [0.033–0.037] |
| video | 0.815 [0.812–0.817] | 0.814 [0.813–0.816] | 0.353 [0.352–0.355] | 0.359 [0.354–0.359] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.797 [0.775–0.825] | 0.802 [0.798–0.811] | 0.810 [0.792–0.822] | 0.811 [0.803–0.812] |
| video | 68.048 [68.019–68.467] | 68.283 [67.960–68.356] | 68.542 [68.436–68.898] | 68.468 [67.498–68.558] |
