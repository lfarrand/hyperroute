# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-max-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.014] | 0.014 [0.014–0.014] | 0.033 [0.031–0.034] | 0.032 [0.030–0.034] |
| StickHub | 0.905 [0.903–0.916] | 0.899 [0.898–0.908] | 0.931 [0.921–0.931] | 0.928 [0.925–0.929] |
| video | 99.098 [98.912–99.267] | 98.444 [98.386–98.542] | 99.113 [98.826–99.293] | 98.254 [98.140–98.351] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.020 [0.019–0.022] | 0.019 [0.018–0.022] |
| StickHub | 0.019 [0.019–0.019] | 0.019 [0.019–0.019] | 0.033 [0.032–0.034] | 0.032 [0.032–0.037] |
| video | 0.807 [0.803–0.809] | 0.804 [0.803–0.804] | 0.352 [0.351–0.353] | 0.350 [0.348–0.357] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.794 [0.793–0.796] | 0.791 [0.787–0.798] | 0.804 [0.797–0.806] | 0.801 [0.799–0.805] |
| video | 67.855 [67.782–68.017] | 67.810 [67.806–67.974] | 68.280 [68.120–68.388] | 68.134 [68.028–68.154] |
