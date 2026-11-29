# M5 Max neighbouring-disk comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-bounded-neighbour-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.015] | 0.014 [0.014–0.015] | 0.031 [0.030–0.032] | 0.030 [0.030–0.033] |
| StickHub | 0.904 [0.904–0.907] | 0.883 [0.880–0.888] | 0.929 [0.925–0.930] | 0.915 [0.912–0.915] |
| video | 99.573 [99.103–99.637] | 94.762 [94.286–95.033] | 99.241 [98.697–99.391] | 94.522 [93.939–94.697] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.018 [0.018–0.019] | 0.018 [0.018–0.019] |
| StickHub | 0.019 [0.019–0.020] | 0.020 [0.019–0.020] | 0.033 [0.032–0.033] | 0.033 [0.032–0.033] |
| video | 0.815 [0.815–0.831] | 0.804 [0.804–0.817] | 0.353 [0.353–0.353] | 0.343 [0.343–0.345] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.006] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.795 [0.793–0.796] | 0.773 [0.769–0.777] | 0.803 [0.800–0.804] | 0.789 [0.787–0.790] |
| video | 68.188 [67.920–68.248] | 64.073 [63.708–64.328] | 68.361 [67.969–68.524] | 64.297 [63.919–64.477] |

## Second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 16.042 [15.956–16.066] | 15.344 [15.291–15.370] | 16.007 [15.950–16.030] | 15.332 [15.249–15.336] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.006] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.797 [0.794–0.797] | 0.775 [0.771–0.779] | 0.804 [0.802–0.806] | 0.790 [0.788–0.792] |
| video | 84.254 [83.876–84.290] | 79.443 [78.999–79.672] | 84.391 [83.919–84.531] | 79.629 [79.168–79.813] |

## Individual video runs

Seconds from each complete route, in journal order. Each combined value uses both phase times from that row.

| Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---:|---|---:|---:|---:|---:|
| 1 | Metal candidate | 63.919 | 15.249 | 79.168 | 93.939 |
| 1 | CPU control | 67.920 | 15.956 | 83.876 | 99.103 |
| 1 | Metal control | 67.969 | 15.950 | 83.919 | 98.697 |
| 1 | CPU candidate | 63.708 | 15.291 | 78.999 | 94.286 |
| 2 | CPU control | 68.188 | 16.066 | 84.254 | 99.637 |
| 2 | Metal control | 68.524 | 16.007 | 84.531 | 99.391 |
| 2 | CPU candidate | 64.328 | 15.344 | 79.672 | 95.033 |
| 2 | Metal candidate | 64.297 | 15.332 | 79.629 | 94.522 |
| 3 | Metal control | 68.361 | 16.030 | 84.391 | 99.241 |
| 3 | CPU candidate | 64.073 | 15.370 | 79.443 | 94.762 |
| 3 | Metal candidate | 64.477 | 15.336 | 79.813 | 94.697 |
| 3 | CPU control | 68.248 | 16.042 | 84.290 | 99.573 |
