# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-batch-refill-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.014] | 0.014 [0.014–0.014] | 0.032 [0.030–0.036] | 0.032 [0.030–0.033] |
| StickHub | 0.908 [0.901–0.921] | 0.907 [0.905–0.942] | 0.935 [0.932–0.966] | 0.932 [0.928–0.955] |
| video | 98.892 [98.692–99.175] | 96.400 [95.874–96.485] | 99.200 [98.730–99.216] | 96.093 [95.215–96.177] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.020 [0.017–0.023] | 0.019 [0.018–0.020] |
| StickHub | 0.019 [0.019–0.020] | 0.019 [0.019–0.020] | 0.034 [0.032–0.034] | 0.032 [0.032–0.033] |
| video | 0.808 [0.799–0.817] | 0.808 [0.805–0.812] | 0.352 [0.351–0.353] | 0.359 [0.352–0.365] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.005 [0.005–0.006] |
| StickHub | 0.797 [0.790–0.810] | 0.798 [0.794–0.830] | 0.807 [0.806–0.838] | 0.803 [0.800–0.832] |
| video | 67.758 [67.566–67.943] | 65.471 [65.254–65.735] | 68.238 [67.909–68.359] | 65.770 [65.209–65.931] |
