# Live square pricing on Apple M5 Max

Three whole video routes per arm in the saved interleave, one routing thread. The audit ran separately. Both arms used the native neighbour engine. Numbers are medians with full three-run ranges. Setup includes first-use GPU initialization in the predictor arm. Search includes packing and polling. Device events can overlap CPU work. [All observations, build intervals, settings, device logs, sessions and reports](m5-max-live.zip)

| Measurement | Scalar square control | Asynchronous GPU squares |
|---|---:|---:|
| Whole route (s) | 99.801 [98.776–99.844] | 99.341 [99.024–99.859] |
| Setup of six builds (ms) | 0.001 [0.000–0.001] | 0.531 [0.519–0.533] |
| Six coarse searches (ms) | 4.807 [4.806–4.831] | 5.845 [5.811–6.510] |
| Finish of six builds (ms) | 0.001 [0.000–0.003] | 2.438 [1.913–2.946] |
| Prices ready when requested | 0.000 [0.000–0.000] | 117.000 [88.000–181.000] |
| Submissions | 0.000 [0.000–0.000] | 30.000 [23.000–31.000] |
| Outputs produced | 0.000 [0.000–0.000] | 7644.000 [5852.000–7900.000] |
| Packing (ms) | 0.000 [0.000–0.000] | 0.341 [0.329–0.351] |
| Enqueue (ms) | 0.000 [0.000–0.000] | 0.209 [0.206–0.250] |
| Poll calls (ms) | 0.000 [0.000–0.000] | 0.019 [0.019–0.021] |
| Device upload (ms) | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |
| Device compute (ms) | 0.000 [0.000–0.000] | 0.430 [0.348–0.575] |
| Device download (ms) | 0.000 [0.000–0.000] | 0.000 [0.000–0.000] |

The separate audit checked 6,620 predicted outputs. It used 55 returned prices on 21,108 requests. The six ordered demand digests, canonical copper and non-time work matched their scalar references.
