# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-search-modes-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.015 [0.014–0.015] | 0.015 [0.014–0.015] | 0.033 [0.031–0.035] | 0.032 [0.030–0.036] |
| StickHub | 0.921 [0.908–0.977] | 0.904 [0.897–1.042] | 0.932 [0.924–0.953] | 0.933 [0.929–0.949] |
| video | 100.595 [99.334–102.242] | 98.263 [98.003–99.179] | 99.452 [99.408–99.608] | 98.302 [96.740–100.247] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.020 [0.019–0.022] | 0.018 [0.018–0.022] |
| StickHub | 0.019 [0.019–0.020] | 0.019 [0.019–0.020] | 0.035 [0.035–0.037] | 0.033 [0.032–0.034] |
| video | 0.811 [0.800–0.880] | 0.819 [0.815–0.852] | 0.356 [0.349–0.359] | 0.354 [0.349–0.361] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.005–0.006] | 0.006 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.809 [0.797–0.863] | 0.793 [0.790–0.922] | 0.804 [0.797–0.819] | 0.805 [0.804–0.813] |
| video | 67.976 [67.510–70.800] | 67.002 [66.922–67.684] | 68.491 [68.430–68.773] | 66.677 [66.345–67.465] |

## Second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.001–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 16.107 [16.050–17.528] | 15.902 [15.722–16.024] | 16.059 [16.054–16.062] | 15.965 [15.596–17.796] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.005–0.006] | 0.006 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.810 [0.798–0.865] | 0.794 [0.791–0.923] | 0.806 [0.798–0.821] | 0.807 [0.806–0.814] |
| video | 85.038 [84.026–86.906] | 82.824 [82.725–83.709] | 84.545 [84.490–84.835] | 83.431 [81.941–84.472] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | metal | 0.006 | 0.000 | 0.006 | 0.031 |
| ecc83-pp | 1 | candidate-cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| ecc83-pp | 1 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.030 |
| ecc83-pp | 1 | cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| StickHub | 1 | candidate-cpu | 0.790 | 0.001 | 0.791 | 0.897 |
| StickHub | 1 | candidate-metal | 0.804 | 0.002 | 0.806 | 0.929 |
| StickHub | 1 | cpu | 0.863 | 0.002 | 0.865 | 0.977 |
| StickHub | 1 | metal | 0.797 | 0.002 | 0.798 | 0.924 |
| video | 1 | candidate-metal | 66.345 | 15.596 | 81.941 | 96.740 |
| video | 1 | cpu | 67.510 | 17.528 | 85.038 | 100.595 |
| video | 1 | metal | 68.773 | 16.062 | 84.835 | 99.608 |
| video | 1 | candidate-cpu | 66.922 | 15.902 | 82.824 | 98.263 |
| video | 2 | cpu | 67.976 | 16.050 | 84.026 | 99.334 |
| video | 2 | metal | 68.491 | 16.054 | 84.545 | 99.408 |
| video | 2 | candidate-cpu | 67.684 | 16.024 | 83.709 | 99.179 |
| video | 2 | candidate-metal | 67.465 | 15.965 | 83.431 | 98.302 |
| StickHub | 2 | candidate-metal | 0.813 | 0.002 | 0.814 | 0.949 |
| StickHub | 2 | cpu | 0.809 | 0.002 | 0.810 | 0.921 |
| StickHub | 2 | metal | 0.819 | 0.002 | 0.821 | 0.953 |
| StickHub | 2 | candidate-cpu | 0.922 | 0.002 | 0.923 | 1.042 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.015 |
| ecc83-pp | 2 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.036 |
| ecc83-pp | 2 | cpu | 0.006 | 0.000 | 0.006 | 0.015 |
| ecc83-pp | 2 | metal | 0.006 | 0.000 | 0.006 | 0.033 |
| ecc83-pp | 3 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.032 |
| ecc83-pp | 3 | cpu | 0.006 | 0.000 | 0.006 | 0.015 |
| ecc83-pp | 3 | metal | 0.006 | 0.000 | 0.006 | 0.035 |
| ecc83-pp | 3 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.015 |
| StickHub | 3 | cpu | 0.797 | 0.002 | 0.798 | 0.908 |
| StickHub | 3 | metal | 0.804 | 0.002 | 0.806 | 0.932 |
| StickHub | 3 | candidate-cpu | 0.793 | 0.002 | 0.794 | 0.904 |
| StickHub | 3 | candidate-metal | 0.805 | 0.002 | 0.807 | 0.933 |
| video | 3 | metal | 68.430 | 16.059 | 84.490 | 99.452 |
| video | 3 | candidate-cpu | 67.002 | 15.722 | 82.725 | 98.003 |
| video | 3 | candidate-metal | 66.677 | 17.796 | 84.472 | 100.247 |
| video | 3 | cpu | 70.800 | 16.107 | 86.906 | 102.242 |
