# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-bounded-neighbour-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.040 [0.040–0.047] | 0.041 [0.040–0.042] | 0.465 [0.462–0.500] | 0.462 [0.457–0.473] |
| StickHub | 1.220 [1.174–1.221] | 1.159 [1.147–1.237] | 1.686 [1.643–1.703] | 1.656 [1.577–1.706] |
| video | 123.142 [123.007–128.593] | 116.874 [115.214–117.018] | 122.536 [121.905–122.555] | 119.230 [117.214–123.068] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.008] | 0.006 [0.006–0.007] | 0.393 [0.388–0.423] | 0.388 [0.383–0.402] |
| StickHub | 0.033 [0.032–0.034] | 0.033 [0.032–0.034] | 0.422 [0.417–0.425] | 0.427 [0.419–0.445] |
| video | 0.999 [0.974–1.002] | 0.955 [0.921–0.988] | 0.893 [0.869–0.898] | 0.863 [0.849–0.881] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] | 0.007 [0.006–0.007] | 0.006 [0.006–0.008] |
| StickHub | 1.030 [0.993–1.042] | 0.977 [0.966–1.048] | 1.066 [1.038–1.076] | 1.007 [0.973–1.081] |
| video | 81.524 [80.050–82.274] | 75.654 [74.579–76.136] | 79.920 [79.809–80.488] | 76.363 [75.263–78.651] |

## Second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.003] | 0.002 [0.002–0.003] | 0.002 [0.002–0.002] |
| video | 22.100 [21.651–23.257] | 20.670 [20.403–20.818] | 22.016 [21.944–22.548] | 21.417 [21.216–21.690] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] | 0.007 [0.006–0.007] | 0.006 [0.006–0.008] |
| StickHub | 1.032 [0.995–1.045] | 0.979 [0.969–1.050] | 1.069 [1.041–1.079] | 1.009 [0.975–1.083] |
| video | 103.175 [102.150–105.532] | 96.472 [95.249–96.539] | 102.432 [101.825–102.468] | 98.053 [96.480–100.069] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | hip | 0.007 | 0.000 | 0.007 | 0.500 |
| ecc83-pp | 1 | candidate-cpu | 0.007 | 0.000 | 0.007 | 0.041 |
| ecc83-pp | 1 | candidate-hip | 0.006 | 0.000 | 0.006 | 0.473 |
| ecc83-pp | 1 | cpu | 0.007 | 0.000 | 0.007 | 0.047 |
| StickHub | 1 | candidate-cpu | 1.048 | 0.003 | 1.050 | 1.237 |
| StickHub | 1 | candidate-hip | 1.007 | 0.002 | 1.009 | 1.656 |
| StickHub | 1 | cpu | 0.993 | 0.002 | 0.995 | 1.174 |
| StickHub | 1 | hip | 1.076 | 0.003 | 1.079 | 1.703 |
| video | 1 | candidate-hip | 76.363 | 21.690 | 98.053 | 119.230 |
| video | 1 | cpu | 81.524 | 21.651 | 103.175 | 123.142 |
| video | 1 | hip | 79.809 | 22.016 | 101.825 | 121.905 |
| video | 1 | candidate-cpu | 76.136 | 20.403 | 96.539 | 117.018 |
| video | 2 | cpu | 80.050 | 22.100 | 102.150 | 123.007 |
| video | 2 | hip | 79.920 | 22.548 | 102.468 | 122.555 |
| video | 2 | candidate-cpu | 74.579 | 20.670 | 95.249 | 115.214 |
| video | 2 | candidate-hip | 75.263 | 21.216 | 96.480 | 117.214 |
| StickHub | 2 | candidate-hip | 0.973 | 0.002 | 0.975 | 1.577 |
| StickHub | 2 | cpu | 1.030 | 0.002 | 1.032 | 1.220 |
| StickHub | 2 | hip | 1.066 | 0.002 | 1.069 | 1.686 |
| StickHub | 2 | candidate-cpu | 0.966 | 0.002 | 0.969 | 1.147 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.040 |
| ecc83-pp | 2 | candidate-hip | 0.006 | 0.000 | 0.006 | 0.462 |
| ecc83-pp | 2 | cpu | 0.006 | 0.000 | 0.006 | 0.040 |
| ecc83-pp | 2 | hip | 0.006 | 0.000 | 0.006 | 0.465 |
| ecc83-pp | 3 | candidate-hip | 0.008 | 0.000 | 0.008 | 0.457 |
| ecc83-pp | 3 | cpu | 0.006 | 0.000 | 0.006 | 0.040 |
| ecc83-pp | 3 | hip | 0.007 | 0.000 | 0.007 | 0.462 |
| ecc83-pp | 3 | candidate-cpu | 0.006 | 0.000 | 0.006 | 0.042 |
| StickHub | 3 | cpu | 1.042 | 0.002 | 1.045 | 1.221 |
| StickHub | 3 | hip | 1.038 | 0.002 | 1.041 | 1.643 |
| StickHub | 3 | candidate-cpu | 0.977 | 0.002 | 0.979 | 1.159 |
| StickHub | 3 | candidate-hip | 1.081 | 0.002 | 1.083 | 1.706 |
| video | 3 | hip | 80.488 | 21.944 | 102.432 | 122.536 |
| video | 3 | candidate-cpu | 75.654 | 20.818 | 96.472 | 116.874 |
| video | 3 | candidate-hip | 78.651 | 21.417 | 100.069 | 123.068 |
| video | 3 | cpu | 82.274 | 23.257 | 105.532 | 128.593 |
