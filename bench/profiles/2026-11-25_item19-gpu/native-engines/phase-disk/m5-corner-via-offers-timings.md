# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-corner-via-offers-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.015 [0.014–0.015] | 0.014 [0.014–0.015] | 0.032 [0.031–0.035] | 0.031 [0.030–0.032] |
| StickHub | 0.913 [0.909–0.933] | 0.905 [0.904–0.916] | 0.934 [0.932–0.936] | 0.933 [0.931–0.937] |
| video | 99.099 [98.544–99.908] | 99.809 [99.105–99.959] | 99.459 [98.597–99.558] | 99.520 [98.865–99.673] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.019 [0.018–0.022] | 0.018 [0.018–0.020] |
| StickHub | 0.019 [0.019–0.021] | 0.019 [0.019–0.020] | 0.033 [0.032–0.034] | 0.034 [0.033–0.036] |
| video | 0.806 [0.800–0.813] | 0.801 [0.800–0.801] | 0.352 [0.348–0.357] | 0.352 [0.351–0.354] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.801 [0.801–0.818] | 0.794 [0.794–0.803] | 0.806 [0.803–0.809] | 0.804 [0.804–0.810] |
| video | 67.844 [67.519–68.425] | 68.245 [67.630–68.272] | 68.528 [67.948–68.604] | 68.465 [68.168–68.628] |

## Second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 16.015 [15.841–16.052] | 16.144 [16.094–16.145] | 16.032 [15.933–16.079] | 16.101 [15.930–16.121] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.803 [0.802–0.820] | 0.796 [0.795–0.805] | 0.807 [0.805–0.811] | 0.806 [0.806–0.812] |
| video | 83.859 [83.360–84.477] | 84.391 [83.724–84.416] | 84.559 [83.881–84.683] | 84.586 [84.098–84.729] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | metal | 0.006 | 0.000 | 0.006 | 0.032 |
| ecc83-pp | 1 | candidate-cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| ecc83-pp | 1 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.031 |
| ecc83-pp | 1 | cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| StickHub | 1 | candidate-cpu | 0.794 | 0.002 | 0.795 | 0.905 |
| StickHub | 1 | candidate-metal | 0.810 | 0.002 | 0.812 | 0.937 |
| StickHub | 1 | cpu | 0.801 | 0.002 | 0.803 | 0.913 |
| StickHub | 1 | metal | 0.803 | 0.002 | 0.805 | 0.936 |
| video | 1 | candidate-metal | 68.168 | 15.930 | 84.098 | 98.865 |
| video | 1 | cpu | 67.519 | 15.841 | 83.360 | 98.544 |
| video | 1 | metal | 67.948 | 15.933 | 83.881 | 98.597 |
| video | 1 | candidate-cpu | 67.630 | 16.094 | 83.724 | 99.105 |
| video | 2 | cpu | 67.844 | 16.015 | 83.859 | 99.099 |
| video | 2 | metal | 68.528 | 16.032 | 84.559 | 99.459 |
| video | 2 | candidate-cpu | 68.245 | 16.145 | 84.391 | 99.809 |
| video | 2 | candidate-metal | 68.465 | 16.121 | 84.586 | 99.520 |
| StickHub | 2 | candidate-metal | 0.804 | 0.002 | 0.806 | 0.933 |
| StickHub | 2 | cpu | 0.818 | 0.002 | 0.820 | 0.933 |
| StickHub | 2 | metal | 0.809 | 0.002 | 0.811 | 0.934 |
| StickHub | 2 | candidate-cpu | 0.803 | 0.002 | 0.805 | 0.916 |
| ecc83-pp | 2 | candidate-cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| ecc83-pp | 2 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.032 |
| ecc83-pp | 2 | cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| ecc83-pp | 2 | metal | 0.006 | 0.000 | 0.006 | 0.031 |
| ecc83-pp | 3 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.030 |
| ecc83-pp | 3 | cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| ecc83-pp | 3 | metal | 0.006 | 0.000 | 0.006 | 0.035 |
| ecc83-pp | 3 | candidate-cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| StickHub | 3 | cpu | 0.801 | 0.002 | 0.802 | 0.909 |
| StickHub | 3 | metal | 0.806 | 0.002 | 0.807 | 0.932 |
| StickHub | 3 | candidate-cpu | 0.794 | 0.002 | 0.796 | 0.904 |
| StickHub | 3 | candidate-metal | 0.804 | 0.002 | 0.806 | 0.931 |
| video | 3 | metal | 68.604 | 16.079 | 84.683 | 99.558 |
| video | 3 | candidate-cpu | 68.272 | 16.144 | 84.416 | 99.959 |
| video | 3 | candidate-metal | 68.628 | 16.101 | 84.729 | 99.673 |
| video | 3 | cpu | 68.425 | 16.052 | 84.477 | 99.908 |
