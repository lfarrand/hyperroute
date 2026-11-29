# Live square pricing on StudyPC Radeon RX 9070 XT

Three whole video routes per arm in the saved interleave, one routing thread. The audit ran separately. Both arms used the native neighbour engine. Numbers are medians with full three-run ranges. Setup includes first-use GPU initialization in the predictor arm. Search includes packing and polling. Device events can overlap CPU work. [All observations, build intervals, settings, device logs, sessions and reports](studypc-live.zip)

| Measurement | Scalar square control | Asynchronous GPU squares |
|---|---:|---:|
| Whole route (s) | 118.279 [115.069–118.924] | 118.383 [114.699–118.879] |
| Setup of six builds (ms) | 0.007 [0.007–0.007] | 10.769 [9.235–10.884] |
| Six coarse searches (ms) | 6.984 [6.786–7.181] | 9.306 [9.224–9.492] |
| Finish of six builds (ms) | 0.001 [0.001–0.001] | 2.479 [2.154–2.861] |
| Prices ready when requested | 0.000 [0.000–0.000] | 107.000 [88.000–134.000] |
| Submissions | 0.000 [0.000–0.000] | 21.000 [20.000–23.000] |
| Outputs produced | 0.000 [0.000–0.000] | 5352.000 [5096.000–5852.000] |
| Packing (ms) | 0.000 [0.000–0.000] | 0.469 [0.428–0.471] |
| Enqueue (ms) | 0.000 [0.000–0.000] | 0.665 [0.616–0.668] |
| Poll calls (ms) | 0.000 [0.000–0.000] | 0.121 [0.118–0.127] |

The separate audit checked 7,912 predicted outputs. It used 259 returned prices on 21,108 requests. The six ordered demand digests, canonical copper and non-time work matched their scalar references.

4 submissions returned a negative HIP event interval. Device-stage timings are unavailable for this comparison. Raw signed event readings are preserved for every submission. Host clocks measure packing, enqueue and observed completion.
