# StudyPC complete-route comparison

Three interleaved runs per arm with one routing worker. Values are median seconds [minimum–maximum]. All 36 reports and sessions matched the independent scalar reference, including every non-time work counter. [Raw trials, settings, phase totals, sessions and reports](studypc-timings.zip)

## Whole route

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.166 [0.161–0.173] | 0.170 [0.168–0.179] | 0.534 [0.517–0.560] | 0.544 [0.513–0.551] |
| StickHub | 1.267 [1.257–1.267] | 1.273 [1.248–1.298] | 1.676 [1.655–1.716] | 1.653 [1.565–1.738] |
| video | 115.964 [113.442–117.097] | 115.859 [114.833–116.031] | 115.831 [113.932–116.512] | 117.632 [115.776–118.469] |

## Static build

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.007 [0.007–0.007] | 0.339 [0.325–0.347] | 0.337 [0.319–0.341] |
| StickHub | 0.033 [0.032–0.033] | 0.033 [0.032–0.034] | 0.362 [0.355–0.379] | 0.373 [0.340–0.394] |
| video | 1.008 [0.956–1.039] | 0.944 [0.938–0.945] | 0.972 [0.818–1.008] | 0.871 [0.841–1.062] |

## Negotiation

| Board | CPU control | CPU candidate | HIP control | HIP candidate |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.006 [0.006–0.006] | 0.006 [0.006–0.006] | 0.007 [0.006–0.007] | 0.006 [0.006–0.007] |
| StickHub | 0.954 [0.950–0.965] | 0.971 [0.953–0.980] | 0.988 [0.984–1.008] | 0.970 [0.930–0.985] |
| video | 75.879 [73.779–75.952] | 75.696 [75.426–76.158] | 75.949 [74.811–76.140] | 77.118 [75.849–77.557] |
