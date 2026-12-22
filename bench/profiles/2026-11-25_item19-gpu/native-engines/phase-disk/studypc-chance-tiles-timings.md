# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-chance-tiles-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.042 [0.042–0.043] | 0.043 [0.043–0.043] | 0.456 [0.447–0.472] | 0.444 [0.443–0.463] |
| StickHub | 1.215 [1.198–1.242] | 1.218 [1.188–1.221] | 1.641 [1.614–1.652] | 1.653 [1.613–1.664] |
| video | 120.149 [119.947–122.994] | 125.255 [123.995–125.785] | 121.626 [121.504–122.657] | 125.659 [124.873–130.339] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.379 [0.373–0.387] | 0.370 [0.367–0.387] |
| StickHub | 0.033 [0.032–0.033] | 0.032 [0.032–0.032] | 0.398 [0.391–0.412] | 0.405 [0.403–0.418] |
| video | 0.958 [0.956–0.969] | 0.936 [0.932–0.946] | 0.890 [0.888–0.895] | 0.851 [0.843–0.853] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.007 [0.006–0.007] | 0.006 [0.006–0.007] |
| StickHub | 1.028 [1.013–1.032] | 1.032 [1.007–1.033] | 1.049 [1.038–1.054] | 1.048 [1.018–1.056] |
| video | 78.245 [78.197–80.289] | 79.074 [78.454–79.384] | 79.801 [79.228–79.861] | 79.333 [79.000–82.789] |

## Second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.001 [0.001–0.001] | 0.000 [0.000–0.000] | 0.001 [0.001–0.001] |
| StickHub | 0.002 [0.002–0.002] | 0.004 [0.004–0.004] | 0.002 [0.002–0.002] | 0.004 [0.004–0.004] |
| video | 21.813 [21.684–22.088] | 25.974 [25.561–26.065] | 22.128 [21.771–22.330] | 26.221 [25.803–26.944] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.007 [0.007–0.007] | 0.007 [0.006–0.007] | 0.007 [0.007–0.008] |
| StickHub | 1.030 [1.015–1.034] | 1.036 [1.010–1.037] | 1.051 [1.040–1.056] | 1.052 [1.022–1.060] |
| video | 100.010 [99.929–102.377] | 105.139 [104.015–105.358] | 101.632 [101.356–102.131] | 105.554 [104.803–109.734] |

## Individual trials

Seconds in journal order. Each combined time sums phases within its own route.

| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |
|---|---:|---|---:|---:|---:|---:|
| ecc83-pp | 1 | hip | 0.007 | 0.000 | 0.007 | 0.456 |
| ecc83-pp | 1 | candidate-cpu | 0.006 | 0.001 | 0.007 | 0.043 |
| ecc83-pp | 1 | candidate-hip | 0.007 | 0.001 | 0.008 | 0.443 |
| ecc83-pp | 1 | cpu | 0.006 | 0.000 | 0.006 | 0.042 |
| StickHub | 1 | candidate-cpu | 1.007 | 0.004 | 1.010 | 1.188 |
| StickHub | 1 | candidate-hip | 1.018 | 0.004 | 1.022 | 1.613 |
| StickHub | 1 | cpu | 1.013 | 0.002 | 1.015 | 1.198 |
| StickHub | 1 | hip | 1.038 | 0.002 | 1.040 | 1.614 |
| video | 1 | candidate-hip | 79.000 | 25.803 | 104.803 | 124.873 |
| video | 1 | cpu | 80.289 | 22.088 | 102.377 | 122.994 |
| video | 1 | hip | 79.861 | 21.771 | 101.632 | 121.626 |
| video | 1 | candidate-cpu | 78.454 | 25.561 | 104.015 | 123.995 |
| video | 2 | cpu | 78.245 | 21.684 | 99.929 | 119.947 |
| video | 2 | hip | 79.228 | 22.128 | 101.356 | 121.504 |
| video | 2 | candidate-cpu | 79.384 | 25.974 | 105.358 | 125.785 |
| video | 2 | candidate-hip | 82.789 | 26.944 | 109.734 | 130.339 |
| StickHub | 2 | candidate-hip | 1.056 | 0.004 | 1.060 | 1.653 |
| StickHub | 2 | cpu | 1.028 | 0.002 | 1.030 | 1.215 |
| StickHub | 2 | hip | 1.049 | 0.002 | 1.051 | 1.652 |
| StickHub | 2 | candidate-cpu | 1.032 | 0.004 | 1.036 | 1.218 |
| ecc83-pp | 2 | candidate-cpu | 0.006 | 0.001 | 0.007 | 0.043 |
| ecc83-pp | 2 | candidate-hip | 0.006 | 0.001 | 0.007 | 0.463 |
| ecc83-pp | 2 | cpu | 0.006 | 0.000 | 0.006 | 0.043 |
| ecc83-pp | 2 | hip | 0.006 | 0.000 | 0.006 | 0.447 |
| ecc83-pp | 3 | candidate-hip | 0.006 | 0.001 | 0.007 | 0.444 |
| ecc83-pp | 3 | cpu | 0.006 | 0.000 | 0.006 | 0.042 |
| ecc83-pp | 3 | hip | 0.007 | 0.000 | 0.007 | 0.472 |
| ecc83-pp | 3 | candidate-cpu | 0.006 | 0.001 | 0.007 | 0.043 |
| StickHub | 3 | cpu | 1.032 | 0.002 | 1.034 | 1.242 |
| StickHub | 3 | hip | 1.054 | 0.002 | 1.056 | 1.641 |
| StickHub | 3 | candidate-cpu | 1.033 | 0.004 | 1.037 | 1.221 |
| StickHub | 3 | candidate-hip | 1.048 | 0.004 | 1.052 | 1.664 |
| video | 3 | hip | 79.801 | 22.330 | 102.131 | 122.657 |
| video | 3 | candidate-cpu | 79.074 | 26.065 | 105.139 | 125.255 |
| video | 3 | candidate-hip | 79.333 | 26.221 | 105.554 | 125.659 |
| video | 3 | cpu | 78.197 | 21.813 | 100.010 | 120.149 |
