# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-terminal-box-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.015 [0.014–0.015] | 0.014 [0.014–0.015] | 0.031 [0.030–0.032] | 0.031 [0.030–0.033] |
| StickHub | 0.906 [0.904–0.922] | 0.899 [0.899–0.901] | 0.929 [0.921–0.933] | 0.936 [0.927–1.034] |
| video | 98.409 [98.344–98.978] | 97.696 [97.687–98.387] | 98.092 [97.927–98.979] | 98.286 [97.785–98.847] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.018 [0.018–0.019] | 0.018 [0.017–0.020] |
| StickHub | 0.020 [0.019–0.020] | 0.019 [0.019–0.019] | 0.034 [0.031–0.037] | 0.033 [0.032–0.054] |
| video | 0.808 [0.805–0.809] | 0.807 [0.805–0.809] | 0.353 [0.353–0.355] | 0.352 [0.350–0.353] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.798 [0.792–0.810] | 0.790 [0.789–0.790] | 0.802 [0.797–0.804] | 0.802 [0.800–0.872] |
| video | 67.471 [67.296–67.850] | 66.789 [66.751–67.237] | 67.678 [67.489–68.299] | 67.291 [67.159–67.599] |

## Second chance

| Board | CPU control | CPU candidate | METAL control | METAL candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 15.872 [15.809–15.880] | 15.816 [15.777–15.932] | 15.779 [15.771–15.925] | 15.929 [15.835–16.434] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | METAL control | METAL candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.799 [0.794–0.811] | 0.791 [0.790–0.792] | 0.804 [0.799–0.805] | 0.804 [0.802–0.874] |
| video | 83.343 [83.105–83.730] | 82.567 [82.566–83.169] | 83.457 [83.259–84.224] | 83.528 [83.125–83.593] |

## Individual trials

Seconds for each board in journal order. Each combined time uses both phases from the same route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | metal | 0.006 | 0.000 | 0.006 | 0.032 |
| ecc83-pp | 1 | candidate-cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| ecc83-pp | 1 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.031 |
| ecc83-pp | 1 | cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| ecc83-pp | 2 | candidate-cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| ecc83-pp | 2 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.033 |
| ecc83-pp | 2 | cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| ecc83-pp | 2 | metal | 0.006 | 0.000 | 0.006 | 0.030 |
| ecc83-pp | 3 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.030 |
| ecc83-pp | 3 | cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| ecc83-pp | 3 | metal | 0.006 | 0.000 | 0.006 | 0.031 |
| ecc83-pp | 3 | candidate-cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| StickHub | 1 | candidate-cpu | 0.789 | 0.002 | 0.790 | 0.899 |
| StickHub | 1 | candidate-metal | 0.800 | 0.002 | 0.802 | 0.936 |
| StickHub | 1 | cpu | 0.792 | 0.002 | 0.794 | 0.904 |
| StickHub | 1 | metal | 0.797 | 0.002 | 0.799 | 0.921 |
| StickHub | 2 | candidate-metal | 0.872 | 0.002 | 0.874 | 1.034 |
| StickHub | 2 | cpu | 0.810 | 0.002 | 0.811 | 0.922 |
| StickHub | 2 | metal | 0.802 | 0.002 | 0.804 | 0.929 |
| StickHub | 2 | candidate-cpu | 0.790 | 0.002 | 0.791 | 0.901 |
| StickHub | 3 | cpu | 0.798 | 0.002 | 0.799 | 0.906 |
| StickHub | 3 | metal | 0.804 | 0.002 | 0.805 | 0.933 |
| StickHub | 3 | candidate-cpu | 0.790 | 0.002 | 0.792 | 0.899 |
| StickHub | 3 | candidate-metal | 0.802 | 0.002 | 0.804 | 0.927 |
| video | 1 | candidate-metal | 67.291 | 15.835 | 83.125 | 97.785 |
| video | 1 | cpu | 67.296 | 15.809 | 83.105 | 98.344 |
| video | 1 | metal | 67.489 | 15.771 | 83.259 | 97.927 |
| video | 1 | candidate-cpu | 66.789 | 15.777 | 82.566 | 97.687 |
| video | 2 | cpu | 67.471 | 15.872 | 83.343 | 98.409 |
| video | 2 | metal | 67.678 | 15.779 | 83.457 | 98.092 |
| video | 2 | candidate-cpu | 66.751 | 15.816 | 82.567 | 97.696 |
| video | 2 | candidate-metal | 67.159 | 16.434 | 83.593 | 98.847 |
| video | 3 | metal | 68.299 | 15.925 | 84.224 | 98.979 |
| video | 3 | candidate-cpu | 67.237 | 15.932 | 83.169 | 98.387 |
| video | 3 | candidate-metal | 67.599 | 15.929 | 83.528 | 98.286 |
| video | 3 | cpu | 67.850 | 15.880 | 83.730 | 98.978 |
