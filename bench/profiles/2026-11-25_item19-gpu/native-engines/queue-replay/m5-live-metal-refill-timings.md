# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-live-metal-refill-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.015 [0.014–0.016] | 0.015 [0.014–0.015] | 0.030 [0.030–0.031] | 0.031 [0.030–0.032] |
| StickHub | 0.899 [0.892–0.905] | 0.906 [0.905–0.913] | 0.924 [0.921–0.927] | 0.938 [0.935–0.963] |
| video | 98.910 [98.422–99.097] | 100.007 [99.642–100.203] | 98.902 [98.440–99.097] | 99.897 [98.934–99.960] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.018 [0.017–0.018] | 0.019 [0.017–0.019] |
| StickHub | 0.019 [0.019–0.019] | 0.019 [0.019–0.020] | 0.032 [0.032–0.032] | 0.033 [0.032–0.033] |
| video | 0.807 [0.805–0.810] | 0.811 [0.808–0.814] | 0.352 [0.350–0.354] | 0.358 [0.344–0.364] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.006] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.790 [0.784–0.794] | 0.797 [0.796–0.803] | 0.798 [0.796–0.799] | 0.810 [0.809–0.834] |
| video | 67.755 [67.388–67.860] | 68.562 [68.303–68.788] | 68.171 [67.726–68.307] | 68.797 [68.181–68.975] |

## Second chance

| Board | CPU control | CPU candidate | METAL control | METAL candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 15.912 [15.844–16.003] | 16.111 [16.063–16.136] | 15.962 [15.923–16.016] | 16.121 [15.977–16.136] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | METAL control | METAL candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.006] | 0.005 [0.005–0.006] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.792 [0.786–0.796] | 0.799 [0.798–0.805] | 0.799 [0.798–0.801] | 0.812 [0.811–0.836] |
| video | 83.667 [83.232–83.863] | 84.672 [84.367–84.924] | 84.132 [83.650–84.323] | 84.918 [84.157–85.111] |
