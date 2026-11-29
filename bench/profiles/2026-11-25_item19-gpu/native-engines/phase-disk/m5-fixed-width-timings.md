# M5 Max complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](m5-fixed-width-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.014] | 0.015 [0.014–0.015] | 0.030 [0.030–0.032] | 0.030 [0.030–0.032] |
| StickHub | 0.907 [0.901–0.908] | 0.883 [0.879–0.889] | 0.934 [0.927–0.968] | 0.905 [0.904–0.909] |
| video | 99.468 [99.256–99.734] | 96.602 [96.426–96.777] | 99.253 [99.117–99.436] | 96.229 [96.201–96.319] |

## Static build

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.003 [0.003–0.003] | 0.003 [0.003–0.003] | 0.018 [0.018–0.019] | 0.018 [0.017–0.019] |
| StickHub | 0.020 [0.019–0.020] | 0.020 [0.020–0.020] | 0.033 [0.032–0.033] | 0.032 [0.032–0.033] |
| video | 0.814 [0.807–0.826] | 0.810 [0.802–0.824] | 0.358 [0.356–0.361] | 0.352 [0.351–0.354] |

## Negotiation

| Board | CPU control | CPU candidate | Metal control | Metal candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.796 [0.791–0.798] | 0.772 [0.770–0.778] | 0.809 [0.802–0.839] | 0.778 [0.778–0.785] |
| video | 68.076 [67.973–68.304] | 65.376 [65.284–65.524] | 68.412 [68.126–68.551] | 65.506 [65.437–65.608] |

## Second chance

| Board | CPU control | CPU candidate | METAL control | METAL candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 16.037 [16.015–16.082] | 15.904 [15.796–15.923] | 16.039 [16.019–16.061] | 15.830 [15.790–15.883] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | METAL control | METAL candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.005 [0.005–0.005] | 0.005 [0.005–0.005] | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] |
| StickHub | 0.798 [0.793–0.800] | 0.774 [0.772–0.780] | 0.811 [0.804–0.840] | 0.779 [0.779–0.787] |
| video | 84.113 [83.988–84.386] | 81.281 [81.081–81.447] | 84.452 [84.145–84.613] | 81.336 [81.320–81.398] |
