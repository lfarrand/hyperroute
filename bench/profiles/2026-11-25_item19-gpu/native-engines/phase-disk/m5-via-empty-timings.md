# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-via-empty-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.015 [0.014–0.015] | 0.015 [0.014–0.015] | 0.032 [0.030–0.032] | 0.032 [0.031–0.033] |
| StickHub | 0.901 [0.900–0.921] | 0.906 [0.904–0.931] | 0.933 [0.919–0.969] | 0.935 [0.926–0.937] |
| video | 99.617 [99.497–99.712] | 99.959 [99.707–100.000] | 99.566 [99.251–99.580] | 99.513 [98.949–99.623] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.018 [0.018–0.019] | 0.019 [0.018–0.020] |
| StickHub | 0.019 [0.019–0.020] | 0.020 [0.020–0.020] | 0.032 [0.032–0.036] | 0.032 [0.032–0.033] |
| video | 0.813 [0.813–0.821] | 0.821 [0.820–0.825] | 0.356 [0.354–0.375] | 0.357 [0.354–0.358] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.791 [0.790–0.811] | 0.796 [0.795–0.821] | 0.808 [0.795–0.838] | 0.810 [0.801–0.810] |
| video | 68.163 [68.129–68.334] | 68.428 [68.165–68.434] | 68.533 [68.331–68.587] | 68.468 [67.853–68.484] |

## Second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 16.054 [15.994–16.262] | 16.145 [16.101–16.182] | 16.080 [16.008–16.150] | 16.149 [16.124–16.170] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.793 [0.792–0.813] | 0.798 [0.796–0.823] | 0.810 [0.797–0.840] | 0.812 [0.802–0.812] |
| video | 84.328 [84.217–84.392] | 84.529 [84.310–84.616] | 84.667 [84.338–84.683] | 84.608 [84.023–84.618] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | metal | 0.006 | 0.000 | 0.006 | 0.032 |
| ecc83-pp | 1 | candidate-cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| ecc83-pp | 1 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.031 |
| ecc83-pp | 1 | cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| StickHub | 1 | candidate-cpu | 0.795 | 0.002 | 0.796 | 0.904 |
| StickHub | 1 | candidate-metal | 0.801 | 0.002 | 0.802 | 0.926 |
| StickHub | 1 | cpu | 0.790 | 0.002 | 0.792 | 0.900 |
| StickHub | 1 | metal | 0.795 | 0.002 | 0.797 | 0.919 |
| video | 1 | candidate-metal | 67.853 | 16.170 | 84.023 | 98.949 |
| video | 1 | cpu | 68.163 | 16.054 | 84.217 | 99.497 |
| video | 1 | metal | 68.331 | 16.008 | 84.338 | 99.251 |
| video | 1 | candidate-cpu | 68.165 | 16.145 | 84.310 | 99.707 |
| video | 2 | cpu | 68.334 | 15.994 | 84.328 | 99.617 |
| video | 2 | metal | 68.533 | 16.150 | 84.683 | 99.580 |
| video | 2 | candidate-cpu | 68.428 | 16.101 | 84.529 | 99.959 |
| video | 2 | candidate-metal | 68.484 | 16.124 | 84.608 | 99.513 |
| StickHub | 2 | candidate-metal | 0.810 | 0.002 | 0.812 | 0.935 |
| StickHub | 2 | cpu | 0.791 | 0.002 | 0.793 | 0.901 |
| StickHub | 2 | metal | 0.808 | 0.002 | 0.810 | 0.933 |
| StickHub | 2 | candidate-cpu | 0.821 | 0.002 | 0.823 | 0.931 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.015 |
| ecc83-pp | 2 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.032 |
| ecc83-pp | 2 | cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| ecc83-pp | 2 | metal | 0.006 | 0.000 | 0.006 | 0.032 |
| ecc83-pp | 3 | candidate-metal | 0.006 | 0.000 | 0.006 | 0.033 |
| ecc83-pp | 3 | cpu | 0.005 | 0.000 | 0.005 | 0.014 |
| ecc83-pp | 3 | metal | 0.006 | 0.000 | 0.006 | 0.030 |
| ecc83-pp | 3 | candidate-cpu | 0.005 | 0.000 | 0.005 | 0.015 |
| StickHub | 3 | cpu | 0.811 | 0.002 | 0.813 | 0.921 |
| StickHub | 3 | metal | 0.838 | 0.002 | 0.840 | 0.969 |
| StickHub | 3 | candidate-cpu | 0.796 | 0.002 | 0.798 | 0.906 |
| StickHub | 3 | candidate-metal | 0.810 | 0.002 | 0.812 | 0.937 |
| video | 3 | metal | 68.587 | 16.080 | 84.667 | 99.566 |
| video | 3 | candidate-cpu | 68.434 | 16.182 | 84.616 | 100.000 |
| video | 3 | candidate-metal | 68.468 | 16.149 | 84.618 | 99.623 |
| video | 3 | cpu | 68.129 | 16.262 | 84.392 | 99.712 |
