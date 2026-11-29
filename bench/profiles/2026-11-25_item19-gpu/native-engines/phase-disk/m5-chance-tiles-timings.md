# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-chance-tiles-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.015 [0.014–0.015] | 0.015 [0.015–0.015] | 0.032 [0.030–0.035] | 0.031 [0.031–0.032] |
| StickHub | 0.903 [0.902–0.907] | 0.921 [0.916–0.926] | 0.934 [0.929–0.939] | 0.951 [0.948–0.952] |
| video | 99.881 [99.823–99.889] | 102.204 [102.182–102.284] | 99.702 [99.402–99.739] | 102.045 [101.754–102.140] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.019 [0.018–0.023] | 0.018 [0.018–0.019] |
| StickHub | 0.020 [0.020–0.020] | 0.020 [0.019–0.020] | 0.032 [0.032–0.038] | 0.033 [0.032–0.037] |
| video | 0.819 [0.815–0.844] | 0.835 [0.814–0.835] | 0.359 [0.357–0.360] | 0.353 [0.351–0.371] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.793 [0.792–0.797] | 0.810 [0.805–0.813] | 0.805 [0.804–0.809] | 0.819 [0.818–0.823] |
| video | 68.367 [68.365–68.414] | 68.905 [68.836–68.910] | 68.515 [68.488–68.720] | 69.116 [68.921–69.203] |

## Second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.003 [0.003–0.003] | 0.002 [0.002–0.002] | 0.003 [0.003–0.003] |
| video | 16.118 [16.113–16.128] | 17.862 [17.775–17.869] | 16.046 [16.027–16.147] | 17.885 [17.804–17.903] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.795 [0.794–0.799] | 0.812 [0.808–0.816] | 0.806 [0.806–0.810] | 0.821 [0.821–0.826] |
| video | 84.493 [84.485–84.527] | 86.697 [86.686–86.774] | 84.662 [84.515–84.766] | 87.002 [86.725–87.106] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | metal | 0.006 | 0.000 | 0.006 | 0.032 |
| ecc83-pp | 1 | candidate-cpu | 0.005 | 0.000 | 0.006 | 0.015 |
| ecc83-pp | 1 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.031 |
| ecc83-pp | 1 | cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| StickHub | 1 | candidate-cpu | 0.805 | 0.003 | 0.808 | 0.916 |
| StickHub | 1 | candidate-metal | 0.819 | 0.003 | 0.821 | 0.951 |
| StickHub | 1 | cpu | 0.793 | 0.002 | 0.795 | 0.902 |
| StickHub | 1 | metal | 0.809 | 0.002 | 0.810 | 0.934 |
| video | 1 | candidate-metal | 68.921 | 17.804 | 86.725 | 101.754 |
| video | 1 | cpu | 68.367 | 16.118 | 84.485 | 99.881 |
| video | 1 | metal | 68.720 | 16.046 | 84.766 | 99.739 |
| video | 1 | candidate-cpu | 68.910 | 17.775 | 86.686 | 102.182 |
| video | 2 | cpu | 68.414 | 16.113 | 84.527 | 99.889 |
| video | 2 | metal | 68.488 | 16.027 | 84.515 | 99.402 |
| video | 2 | candidate-cpu | 68.905 | 17.869 | 86.774 | 102.284 |
| video | 2 | candidate-metal | 69.116 | 17.885 | 87.002 | 102.045 |
| StickHub | 2 | candidate-metal | 0.818 | 0.003 | 0.821 | 0.948 |
| StickHub | 2 | cpu | 0.792 | 0.002 | 0.794 | 0.903 |
| StickHub | 2 | metal | 0.805 | 0.002 | 0.806 | 0.939 |
| StickHub | 2 | candidate-cpu | 0.810 | 0.003 | 0.812 | 0.921 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.015 |
| ecc83-pp | 2 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.032 |
| ecc83-pp | 2 | cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| ecc83-pp | 2 | metal | 0.006 | 0.000 | 0.006 | 0.035 |
| ecc83-pp | 3 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.031 |
| ecc83-pp | 3 | cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| ecc83-pp | 3 | metal | 0.006 | 0.000 | 0.006 | 0.030 |
| ecc83-pp | 3 | candidate-cpu | 0.005 | 0.000 | 0.006 | 0.015 |
| StickHub | 3 | cpu | 0.797 | 0.002 | 0.799 | 0.907 |
| StickHub | 3 | metal | 0.804 | 0.002 | 0.806 | 0.929 |
| StickHub | 3 | candidate-cpu | 0.813 | 0.003 | 0.816 | 0.926 |
| StickHub | 3 | candidate-metal | 0.823 | 0.003 | 0.826 | 0.952 |
| video | 3 | metal | 68.515 | 16.147 | 84.662 | 99.702 |
| video | 3 | candidate-cpu | 68.836 | 17.862 | 86.697 | 102.204 |
| video | 3 | candidate-metal | 69.203 | 17.903 | 87.106 | 102.140 |
| video | 3 | cpu | 68.365 | 16.128 | 84.493 | 99.823 |
