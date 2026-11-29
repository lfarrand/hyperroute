# M5 Max cached via rejection with packed coarse flags

Both arms use packed coarse flags. The candidate also bypasses previously rejected via scans. Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-combined-flags-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.015 [0.014–0.015] | 0.015 [0.014–0.015] | 0.030 [0.030–0.046] | 0.030 [0.030–0.033] |
| StickHub | 0.905 [0.903–0.908] | 0.912 [0.910–0.916] | 0.932 [0.928–0.938] | 0.938 [0.930–0.941] |
| video | 98.761 [98.195–99.040] | 97.843 [96.882–97.914] | 98.758 [98.510–103.622] | 97.526 [96.627–97.742] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.018 [0.017–0.023] | 0.018 [0.017–0.019] |
| StickHub | 0.020 [0.019–0.020] | 0.019 [0.019–0.020] | 0.032 [0.031–0.032] | 0.033 [0.032–0.033] |
| video | 0.809 [0.807–0.825] | 0.812 [0.811–0.817] | 0.354 [0.354–0.354] | 0.351 [0.348–0.354] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.006] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.795 [0.794–0.795] | 0.800 [0.798–0.805] | 0.805 [0.804–0.812] | 0.811 [0.804–0.815] |
| video | 67.982 [67.770–68.176] | 67.979 [67.298–68.043] | 68.512 [68.239–71.850] | 68.080 [67.429–68.190] |

## Second chance

| Board | CPU control | CPU candidate | METAL control | METAL candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 15.646 [15.508–15.712] | 15.414 [15.252–15.449] | 15.657 [15.607–16.038] | 15.440 [15.338–15.543] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | METAL control | METAL candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.006] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.796 [0.796–0.797] | 0.801 [0.800–0.807] | 0.807 [0.805–0.814] | 0.813 [0.806–0.817] |
| video | 83.629 [83.278–83.888] | 83.393 [82.550–83.492] | 84.168 [83.846–87.888] | 83.520 [82.768–83.733] |

## Individual video runs

Seconds from each route, in journal order. Each sum uses the two phase times from the same run.

| Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---:|---|---:|---:|---:|---:|
| 1 | Metal candidate | 68.080 | 15.440 | 83.520 | 97.526 |
| 1 | CPU control | 68.176 | 15.712 | 83.888 | 99.040 |
| 1 | Metal control | 68.512 | 15.657 | 84.168 | 98.758 |
| 1 | CPU candidate | 67.979 | 15.414 | 83.393 | 97.843 |
| 2 | CPU control | 67.982 | 15.646 | 83.629 | 98.761 |
| 2 | Metal control | 68.239 | 15.607 | 83.846 | 98.510 |
| 2 | CPU candidate | 68.043 | 15.449 | 83.492 | 97.914 |
| 2 | Metal candidate | 68.190 | 15.543 | 83.733 | 97.742 |
| 3 | Metal control | 71.850 | 16.038 | 87.888 | 103.622 |
| 3 | CPU candidate | 67.298 | 15.252 | 82.550 | 96.882 |
| 3 | Metal candidate | 67.429 | 15.338 | 82.768 | 96.627 |
| 3 | CPU control | 67.770 | 15.508 | 83.278 | 98.195 |
