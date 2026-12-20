# Radeon RX 9070 XT replay screen

Times are medians and [minimum–maximum] in milliseconds across six serial runs per backend and input. Query includes GPU submission, synchronization and result readback. Query + refinement adds the CPU geometry decisions for that run. Cold also includes device and index setup and teardown. Common file loading, shared replay preparation and the independent verification pass were outside the timers.

| Replay | Probes | Backend | Query ms | Query + refinement ms | Cold ms |
|---|---:|---|---:|---:|---:|
| fb-sparse.txt | 4096 | cpu | 0.338 [0.282–0.357] | 0.931 [0.762–0.964] | 0.944 [0.779–0.984] |
| fb-sparse.txt | 4096 | compute | 1.703 [1.607–2.208] | 2.308 [2.171–2.761] | 199.436 [188.892–292.651] |
| fb-sparse.txt | 4096 | rt | 0.182 [0.159–0.200] | 0.773 [0.641–0.826] | 220.598 [200.441–246.437] |
| fb-dense.txt | 4096 | cpu | 2.748 [2.415–3.042] | 4.801 [4.074–5.146] | 5.017 [4.267–5.396] |
| fb-dense.txt | 4096 | compute | 2.018 [1.830–2.313] | 4.035 [3.475–4.872] | 213.683 [165.888–337.760] |
| fb-dense.txt | 4096 | rt | 0.318 [0.285–0.343] | 2.349 [1.949–2.562] | 210.610 [192.323–231.573] |
| orange-sparse.txt | 4096 | cpu | 0.128 [0.122–0.130] | 0.236 [0.230–0.257] | 0.246 [0.239–0.268] |
| orange-sparse.txt | 4096 | compute | 1.697 [1.537–1.906] | 1.839 [1.661–2.044] | 168.632 [161.019–190.529] |
| orange-sparse.txt | 4096 | rt | 0.166 [0.144–0.225] | 0.305 [0.277–0.385] | 180.451 [167.581–206.878] |
| orange-dense.txt | 4096 | cpu | 0.741 [0.710–0.889] | 1.224 [1.141–1.722] | 1.324 [1.228–1.823] |
| orange-dense.txt | 4096 | compute | 1.754 [1.647–1.954] | 2.227 [2.074–2.392] | 171.821 [152.811–180.773] |
| orange-dense.txt | 4096 | rt | 0.217 [0.164–0.245] | 0.679 [0.633–0.695] | 179.046 [170.483–211.199] |
| fb-dense-32.txt | 32 | cpu | 0.041 [0.037–0.046] | 0.069 [0.066–0.076] | 0.316 [0.285–0.323] |
| fb-dense-32.txt | 32 | compute | 1.948 [1.805–2.290] | 1.994 [1.853–2.333] | 222.901 [192.741–231.399] |
| fb-dense-32.txt | 32 | rt | 0.229 [0.219–0.240] | 0.278 [0.254–0.294] | 220.760 [188.161–226.484] |
| fb-dense-256.txt | 256 | cpu | 0.175 [0.172–0.217] | 0.299 [0.288–0.415] | 0.511 [0.504–0.669] |
| fb-dense-256.txt | 256 | compute | 1.928 [1.820–2.918] | 2.073 [1.972–3.079] | 188.968 [174.758–225.539] |
| fb-dense-256.txt | 256 | rt | 0.228 [0.207–0.249] | 0.372 [0.349–0.484] | 190.699 [173.806–220.810] |

[All individual measurements and replay hashes](measurements.json) · [Build, inputs and limitations](README.md)
