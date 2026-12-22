# OrangeCrab ECP5_VREF congestion evidence

The archived default-route comparison used HyperRoute source `3cc3823` and KiCad 10.0.8. Pass 3 already found a legal alternate for `Net-(D1-Pad4)`: (137650, -98650) µm, 282.843 µm from the control via and 570.132 µm from FID1 copper. Both alternatives use two vias and 26 grid nodes.

`ECP5_VREF` has identical conflict fingerprints through pass 5. Its first different conflict fingerprint is in pass 6, with 113 conflict cells in each run. GND differs in pass 3, and P1.35V and P3.3V in pass 4. The candidate stopped at pass 14 with the net still in conflict, and the repair phase reached its budget. The verifier dropped zero nets.

The control joins a 12-pad `ECP5_VREF` group. All 16 pads are isolated in the candidate. This accounts for 11 more opens, while the other nets gain a net one connection. The control VREF tree is at least 1,804.7 µm from any floored fiducial.

Overlaying the 57 control VREF copper primitives on the final candidate shows literal foreign-copper overlap. The same overlay on the control shows zero.

| Candidate net | Overlapping primitive pairs | Deepest overlap (µm) |
|---|---:|---:|
| GND | 19 | 376 |
| IO_11 | 6 | 459 |
| P1.35V | 2 | 200 |
| P3.3V | 1 | 200 |
| RAM_CKE | 4 | 200 |
| RAM_D7 | 8 | 300 |

The overlap shows why copying back the old tree would require rerouting other nets. The first changed via is one verified divergence. The relative contribution of FID1 and the other five floors is still under test.

Source sessions and profiles are in the [horizon run](https://github.com/lfarrand/hyperroute/actions/runs/45352864385). Run the Node script with the extracted artifact’s evidence directory as its sole argument. It compares the session copper as exported by HyperRoute, with through vias spanning all copper layers.
