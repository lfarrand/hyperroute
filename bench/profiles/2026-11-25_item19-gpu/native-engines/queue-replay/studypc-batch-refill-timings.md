# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-batch-refill-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.042 [0.042–0.189] | 0.043 [0.041–0.179] | 0.416 [0.411–0.748] | 0.430 [0.426–0.552] |
| StickHub | 1.231 [1.192–1.399] | 1.256 [1.245–1.367] | 1.608 [1.593–1.681] | 1.661 [1.595–1.686] |
| video | 120.922 [120.153–121.887] | 122.866 [121.365–124.384] | 122.045 [121.960–122.954] | 123.103 [121.490–124.739] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] | 0.340 [0.330–0.343] | 0.354 [0.339–0.358] |
| StickHub | 0.032 [0.032–0.033] | 0.032 [0.032–0.033] | 0.365 [0.360–0.365] | 0.362 [0.355–0.370] |
| video | 0.975 [0.952–0.986] | 0.988 [0.984–1.009] | 0.842 [0.832–0.887] | 0.839 [0.830–0.865] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] | 0.007 [0.006–0.007] |
| StickHub | 1.050 [1.010–1.068] | 1.061 [1.042–1.069] | 1.038 [0.988–1.059] | 1.044 [1.009–1.093] |
| video | 78.756 [78.353–79.373] | 80.355 [79.277–80.559] | 80.115 [79.402–80.178] | 80.310 [79.446–80.517] |

## Second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| StickHub | 0.002 [0.002–0.002] | 0.002 [0.002–0.004] | 0.002 [0.002–0.002] | 0.002 [0.002–0.002] |
| video | 21.857 [21.635–22.193] | 22.099 [22.029–22.906] | 22.101 [22.085–22.108] | 22.283 [22.041–23.055] |

## Negotiation plus second chance

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.007] | 0.006 [0.006–0.007] | 0.007 [0.006–0.007] |
| StickHub | 1.052 [1.012–1.070] | 1.065 [1.045–1.071] | 1.041 [0.990–1.061] | 1.046 [1.011–1.095] |
| video | 100.949 [99.989–101.230] | 102.384 [101.376–103.466] | 102.216 [101.510–102.263] | 102.592 [101.487–103.572] |
