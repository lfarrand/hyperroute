# Five Metal qualification runs on the M5 Max

30 December 2026. These are measurements of specific workloads on one Mac.
They leave the CPU defaults and every production source file unchanged.

| Items | Source revision | Build |
|---|---|---|
| 546, 212, 217 | `ea3fdcd7a5bbe9025348bd0de59318fc67143e77` | Release, Metal fields, raster and placer |
| 202 | `3427f6ae299ddcf73417a0df10fecf2c20613d5d` | Standalone MIS and BGA module with its own core |
| 919 | `a583c7274264cc8d6c2c84092c681f6951f70797` | Standalone materials and keymap suite with its own core |

## Findings

- NEON had the lowest end-to-end time on all three field grids. On the
  largest grid the median was 274.83 ms for NEON, 308.71 ms for Metal
  and 338.06 ms for scalar.
- Metal cut the large synthetic raster total from 275.03 to 63.75 ms.
  Most of the difference came from the distance transform.
- Metal placement saved one via on ecc83-pp. It took longer on both
  boards. Both arms routed every connection with zero KiCad errors.
- CPU advice was faster for both MIS sizes, escape and layer scoring.
  All proposed scores and selections matched.
- The material solvers agreed bit for bit. Scalar versus NEON was
  **not resolved**. Metal took longer on all four small fixtures.

## Host and gates

| Check | Observed |
|---|---|
| Host | Mac17,6, macOS 27.3 (26C62), Apple M5 Max, 128 GiB |
| CPU | 18 active, physical and logical cores. Two levels, 6 Super and 12 Performance. |
| Metal | Apple M5 Max, unified memory, threadgroup limits 1024 × 1024 × 1024 by dimension, SIMD width 32 in the advisory test |
| Device limits | 86,586,540,032 bytes per buffer, 115,448,725,504 bytes recommended working set |
| Toolchain | Apple Clang 21.0.0, arm64, `-O3 -ffp-contract=off`, Catch2 v3.7.1 |
| KiCad | CLI and bundled Python `pcbnew` both 10.0.9. The exported demo DSN has host version 10.0.9. |
| Power | AC, automatic mode 0, Low Power Mode off. `caffeinate -dims` covered every block. |
| Scheduling | Interactive QoS checked on process entry. macOS provides no hard core pinning. Ordinary pages. |
| Slot | Exclusive at both boundaries of every retained block. No matching competitors or processes at or above 80% CPU on either side of each sample. |
| Thermal | No throttling. The OS reported no recorded warning or CPU power status. Missing numeric limits remain null. |

Each item JSON contains both `bench.py --check-env` outputs, the Metal probe,
thermal notes, UTC timestamps and process counts. Load is the one-minute
average at entry and exit. Drift is the largest absolute wall-clock minus
monotonic elapsed difference sampled after a measured arm or at block end.
The cutoff is 1,000 ms. Spotlight and Contacts activity blocked starts
before measurement. We waited for those processes to quiet down.

| Item | UTC | Load | Thermal | Battery % | Max drift ms |
|---|---|---|---|---|---:|
| 546 | 18:55:16–18:55:49 | 7.16 / 5.42 | nominal / nominal | 79 / 79 | 0.1498 |
| 212 | 18:55:49–18:55:58 | 5.42 / 5.28 | nominal / nominal | 79 / 79 | 0.0402 |
| 217 | 18:56:17–18:56:47 | 4.48 / 5.39 | nominal / nominal | 79 / 79 | 0.1519 |
| 202 | 18:56:48–18:57:02 | 5.12 / 5.12 | nominal / nominal | 79 / 79 | 0.0702 |
| 919 | 18:57:02–18:57:30 | 5.12 / 4.84 | nominal / nominal | 79 / 79 | 0.1423 |

Every case discards one pass per arm, then runs five rounds. Two arms use
AB, BA, AB, BA, AB. Three use ABC, BCA, CAB, ACB, BAC. Four use ABCD, BCDA,
CDAB, DABC, DCBA. Letters follow table order. Each invocation starts a fresh
process. Timings include shader and pipeline setup inside the measured calls. The
drivers run under a sandbox denying network access. The external controller
checks processes and power outside that sandbox so that `ps` can see the host.

All times are milliseconds. Spread is 100 × (max − min) / median. A faster
arm must finish its slowest run below the other arm's fastest run. Intersecting
ranges are **not resolved**. The tables compare each arm with the first for
that workload. No run crossed the five-second calibration threshold.
RSS is the maximum child process high-water mark from `wait4` in MiB over
five runs, including validation and output. Phase rows share that process peak.
Metal shared allocations can overlap host accounting. Do not add the peaks.

## 546. Binary64 field updates

NEON cleared the scalar timing threshold on all three grids and on the
driven line. Metal cleared it only on the largest grid. NEON also beat Metal
there. Prefer NEON for these exact workloads. No automatic crossover follows
from three synthetic sizes. Metal implements binary64 in integer arithmetic.

We timed the whole solver call, including setup, transfers, updates and
readback. The inputs were the graded 9 × 5 × 9 coupon, the 25 × 13 × 9
dense copper region and an extended 129 × 129 × 65 mesh. Each used 16
steps, the same seeds and probes across arms, one worker, compact coefficients
and combined absorber passes. All six fields and traces matched scalar bytes
on every grid. Maximum absolute field error was zero. After each clean run
we changed the excitation, confirmed different fields, then restored it.
No field bytes or trace values changed on repeat. These checks ran outside
the timer. The repeat checks observable state across calls.

The three grids have no driven port. The separate 25 × 2 × 2 parallel plate
test used 800 steps and 64, 80 and 96 GHz. After a 75 Ω load we repeated
the 100 Ω run. All three complex bins repeated bit for bit. NEON and Metal
agreed. Against scalar their largest complex S11 error was
8.290355155370796e−16 and their largest magnitude difference was
7.216449660063518e−16. Both clear the 0.001 complex error limit.
Compensated transforms account for the different scalar hash.

| Case | Scalar host B | NEON host B | Metal host B | Metal shared B |
|---|---:|---:|---:|---:|
| Coupon | 40,392 | 106,424 | 127,744 | 51,512 |
| Dense | 260,232 | 549,352 | 608,208 | 271,176 |
| Large | 80,550,696 | 143,980,888 | 148,689,952 | 61,757,688 |
| Port | 8,608 | 19,552 | 22,880 | 9,408 |

These are solver profile peaks for field, material, history, span and
transform storage. Mesh, axes, output histories, port circuit and driver
overhead are outside this count. The JSON includes logical transfer bytes.
Grid hashes cover native binary64 node fields followed by traces. Port
hashes cover three real and imaginary pairs.

[Full samples, SHA-256 and environment](item546_fdtd.json)

| Workload | Arm | Min ms | Median ms | Max ms | Range ms | Spread | Peak RSS MiB | vs first arm |
|---|---|---:|---:|---:|---|---:|---:|---|
| coupon | scalar | 0.115875 | 0.116459 | 0.121 | [0.115875..0.121] | 4.40% | 6.00 | reference |
| coupon | neon | 0.098417 | 0.099291 | 0.10575 | [0.098417..0.10575] | 7.39% | 6.20 | faster |
| coupon | metal | 36.5215 | 37.209958 | 39.874458 | [36.5215..39.874458] | 9.01% | 14.41 | slower |
| dense | scalar | 0.793084 | 0.80925 | 0.824583 | [0.793084..0.824583] | 3.89% | 6.44 | reference |
| dense | neon | 0.664791 | 0.677084 | 0.691167 | [0.664791..0.691167] | 3.90% | 6.84 | faster |
| dense | metal | 34.907 | 37.774042 | 38.282875 | [34.907..38.282875] | 8.94% | 15.25 | slower |
| large | scalar | 337.4715 | 338.058041 | 340.958916 | [337.4715..340.958916] | 1.03% | 132.56 | reference |
| large | neon | 274.419541 | 274.830959 | 282.606209 | [274.419541..282.606209] | 2.98% | 202.12 | faster |
| large | metal | 306.723209 | 308.710917 | 322.890083 | [306.723209..322.890083] | 5.24% | 268.33 | faster |
| port | scalar | 0.810792 | 0.830417 | 0.90225 | [0.810792..0.90225] | 11.01% | 6.05 | reference |
| port | neon | 0.567708 | 0.570667 | 0.598667 | [0.567708..0.598667] | 5.43% | 6.11 | faster |
| port | metal | 275.531292 | 280.330792 | 283.586333 | [275.531292..283.586333] | 2.87% | 14.22 | slower |

| Workload | Arms | Repeats per arm | SHA-256 |
|---|---|---:|---|
| coupon | all | 5/5 | `e064ce4fbb76de21664d496d87dd19a1b388b6f214876d9b48ea01167bcab8e2` |
| dense | all | 5/5 | `f04a5dc9aa1e7b4aa5cdd7a64bb1a4ec86ca61607b6b5f05dd5c565b5287cd12` |
| large | all | 5/5 | `0658663b6ac9a60a8d9654b3771829e332467412e966be70805deb96ea7350f1` |
| port | scalar | 5/5 | `5f2b56d91882680d03e19f5abb3fbfca985dfe151015472d4fcca96c656b8ffb` |
| port | neon | 5/5 | `87474b4a324f76e467a18224b65bcce01d626fa29bf8d884766be1b0f3bd9ed3` |
| port | metal | 5/5 | `87474b4a324f76e467a18224b65bcce01d626fa29bf8d884766be1b0f3bd9ed3` |

## 212. Exact raster and squared distances

All three grids were synthetic. No imported production board supplied
these masks. Each layer uses a strict capsule clearance stamp, polygon
zone, surviving cells for four-connected canonical labels, and squared
Euclidean distance to seeds spaced 19 cells apart. The total sums those
four calls including the surviving-mask construction, device setup and
readback. The first stamp pays the pipeline setup cost. Input generation,
serialization and hashing are outside the timer.

| Grid | Layers | Output cells per arm per pass | Mismatches | Peak borrowed bytes |
|---|---:|---:|---:|---:|
| 48 × 32 | 1 | 6,144 | 0 | 32,768 |
| 192 × 128 | 4 | 393,216 | 0 | 393,216 |
| 384 × 256 | 12 | 4,718,592 | 0 | 1,572,864 |

Each hash covers both masks, IDs, sizes, surviving count, largest island
and every squared distance in layer order. Metal handled every requested
cell. The largest simultaneous borrowed tables are the two 16 KiB-rounded
64-bit distance arrays. The CPU distance reference scans every seed for
every cell. It dominates the large result. Metal won the large total, while
the large stamp alone did not halve the CPU time. Island labeling was
slower on all sizes. The real 12-layer cell-board static-build gate remains open.

[Full samples, SHA-256 and environment](item212_exact_raster.json)

| Workload | Arm | Min ms | Median ms | Max ms | Range ms | Spread | Peak RSS MiB | vs first arm |
|---|---|---:|---:|---:|---|---:|---:|---|
| small | cpu | 0.135041 | 0.14025 | 0.142375 | [0.135041..0.142375] | 5.23% | 6.05 | reference |
| small | metal | 30.776293 | 31.689167 | 32.758124 | [30.776293..32.758124] | 6.25% | 13.91 | slower |
| small stamp | cpu | 0.082375 | 0.086 | 0.087917 | [0.082375..0.087917] | 6.44% | 6.05 | reference |
| small stamp | metal | 29.2855 | 29.798333 | 29.9645 | [29.2855..29.9645] | 2.28% | 13.91 | slower |
| small zone | cpu | 0.033541 | 0.034458 | 0.035958 | [0.033541..0.035958] | 7.01% | 6.05 | reference |
| small zone | metal | 0.230875 | 0.633125 | 0.820625 | [0.230875..0.820625] | 93.15% | 13.91 | slower |
| small islands | cpu | 0.011541 | 0.011542 | 0.012417 | [0.011541..0.012417] | 7.59% | 6.05 | reference |
| small islands | metal | 0.240209 | 0.704583 | 0.771125 | [0.240209..0.771125] | 75.35% | 13.91 | slower |
| small edt | cpu | 0.007334 | 0.0075 | 0.007708 | [0.007334..0.007708] | 4.99% | 6.05 | reference |
| small edt | metal | 0.391875 | 0.826667 | 1.412416 | [0.391875..1.412416] | 123.45% | 13.91 | slower |
| medium | cpu | 11.27621 | 11.299209 | 11.35946 | [11.27621..11.35946] | 0.74% | 6.47 | reference |
| medium | metal | 39.003627 | 40.304541 | 41.588793 | [39.003627..41.588793] | 6.41% | 14.48 | slower |
| medium stamp | cpu | 4.955751 | 4.968875 | 5.037501 | [4.955751..5.037501] | 1.65% | 6.47 | reference |
| medium stamp | metal | 31.191208 | 31.643543 | 31.930875 | [31.191208..31.930875] | 2.34% | 14.48 | slower |
| medium zone | cpu | 1.995791 | 2.029459 | 2.047458 | [1.995791..2.047458] | 2.55% | 6.47 | reference |
| medium zone | metal | 0.868709 | 1.404042 | 2.351333 | [0.868709..2.351333] | 105.60% | 14.48 | not resolved |
| medium islands | cpu | 0.318209 | 0.322208 | 0.328416 | [0.318209..0.328416] | 3.17% | 6.47 | reference |
| medium islands | metal | 2.909416 | 3.388125 | 3.740833 | [2.909416..3.740833] | 24.54% | 14.48 | slower |
| medium edt | cpu | 3.964084 | 3.98975 | 3.998042 | [3.964084..3.998042] | 0.85% | 6.47 | reference |
| medium edt | metal | 2.806333 | 3.958541 | 4.662251 | [2.806333..4.662251] | 46.88% | 14.48 | not resolved |
| large | cpu | 273.864335 | 275.029123 | 278.202459 | [273.864335..278.202459] | 1.58% | 7.70 | reference |
| large | metal | 62.186252 | 63.752207 | 66.889751 | [62.186252..66.889751] | 7.38% | 16.38 | faster |
| large stamp | cpu | 59.655792 | 59.692291 | 60.246207 | [59.655792..60.246207] | 0.99% | 7.70 | reference |
| large stamp | metal | 32.443208 | 33.702874 | 35.226004 | [32.443208..35.226004] | 8.26% | 16.38 | faster |
| large zone | cpu | 23.41 | 23.570583 | 24.098791 | [23.41..24.098791] | 2.92% | 7.70 | reference |
| large zone | metal | 2.593626 | 3.25571 | 4.627457 | [2.593626..4.627457] | 62.47% | 16.38 | faster |
| large islands | cpu | 3.61746 | 3.660543 | 3.679249 | [3.61746..3.679249] | 1.69% | 7.70 | reference |
| large islands | metal | 13.82796 | 15.26454 | 17.829335 | [13.82796..17.829335] | 26.21% | 16.38 | slower |
| large edt | cpu | 187.0205 | 187.950625 | 190.509625 | [187.0205..190.509625] | 1.86% | 7.70 | reference |
| large edt | metal | 10.272042 | 11.200956 | 13.289917 | [10.272042..13.289917] | 26.94% | 16.38 | faster |

| Workload | Arms | Repeats per arm | SHA-256 |
|---|---|---:|---|
| small | all | 5/5 | `b1bbf9eddc20c5cc7ccd49d7aeb32ac08f0c2943164384eea03c141cdbb321e3` |
| medium | all | 5/5 | `ad205b92596a604d7a1f17a4e6244c1f74a08c20dce0d276803b441a752cd41f` |
| large | all | 5/5 | `656ed2543cb82c98a14d7deff70f9a800d1cdca45cdbba90fdd6ed9f1e6988fa` |
## 217. Multi-start placement and routing

The corpus here is both inputs named in the [previous Item 217 sweep](../2026-12-29_item217-m5max-metal-placer/README.md).
The synthetic board used its native PCB. KiCad stripped the demo's tracks,
vias and pour and retained its project rules. Its exporter printed a wxApp
assertion but returned success and the expected DSN host version. Both
placers read the same prepared native board. The full native command time
includes sandbox and process launch, placement, routing and output.
KiCad refill and DRC ran separately on every result.

| Board | Arm | Routed | Vias | Length mm | Expansions | Placement / verifier violations | KiCad errors / opens |
|---|---|---:|---:|---:|---:|---:|---:|
| reuse-target | CPU | 3/3 | 0 | 31.5760 | 21,123 | 0 / 0 | 0 / 0 |
| reuse-target | Metal | 3/3 | 0 | 40.5012 | 1,878 | 0 / 0 | 0 / 0 |
| ecc83-pp | CPU | 20/20 | 1 | 276.0231 | 224,752 | 0 / 0 | 0 / 0 |
| ecc83-pp | Metal | 20/20 | 0 | 285.5700 | 100,801 | 0 / 0 | 0 / 0 |

Both arms used `--place all --place-rounds 1 --threads 18`. CPU placed
once. `--placer-gpu` scored eight starts with `metal-grid-lse`, selecting
7 and 4 respectively, with no fallback. The CPU legalizer and KiCad checks
found no illegal courtyards. All 20 retained boards had zero DRC errors
after refill, hence zero new errors. The check used error severity only.
PCB and placement-report hashes repeated five times within each arm. The
table below hashes the PCBs. The JSON also holds the input and report hashes.

Metal took longer on both inputs. Under the routing score the CPU won
on length for reuse-target and Metal saved one via on ecc83-pp. Expansions
refer to the chosen route only. These unequal start counts leave the
equal-time StudyPC test open. The placer caps its shared buffer below
2²⁴ records of 16 bytes each. Only process RSS was measured here.

[Full samples, SHA-256 and environment](item217_gpu_placer.json)

| Workload | Arm | Min ms | Median ms | Max ms | Range ms | Spread | Peak RSS MiB | vs first arm |
|---|---|---:|---:|---:|---|---:|---:|---|
| reuse-target | cpu | 22.059541 | 22.239875 | 23.777291 | [22.059541..23.777291] | 7.72% | 51.36 | reference |
| reuse-target | metal | 193.432916 | 195.313208 | 200.821625 | [193.432916..200.821625] | 3.78% | 63.41 | slower |
| ecc83-pp | cpu | 86.181375 | 87.485584 | 100.432625 | [86.181375..100.432625] | 16.29% | 77.19 | reference |
| ecc83-pp | metal | 501.788625 | 503.581709 | 509.299833 | [501.788625..509.299833] | 1.49% | 92.53 | slower |

| Workload | Arms | Repeats per arm | SHA-256 |
|---|---|---:|---|
| reuse-target | cpu | 5/5 | `82970162f7f95094675efb1db7d09ecfc6958451bc1c9c57488b29d577b68569` |
| reuse-target | metal | 5/5 | `4ee4899df60348c6ae9a4d8cca4ce83518be13b8a441e7cf0c505a8880fc6c10` |
| ecc83-pp | cpu | 5/5 | `38ed5b7b8e005533fae0bd3e8020933722f5dbb321a87dbe1e0472c86f54207d` |
| ecc83-pp | metal | 5/5 | `dc74816063298a2b3950fedf158e44021cdd22d5665ebaf083bf83dc75409232` |

## 202. Checked MIS, BGA escape and layer advice

This is the standalone backend for Items 83 and 84. It has no production
CLI integration at the pinned revision. We timed the synchronous `evaluate`
calls, including CPU certification, device setup, dispatch, score comparison
and readback. The Metal arm used one CPU thread for the reference. Generation
of synthetic inputs, routing, final certificates and hashing were outside the
timers. The escape call ran first on the carrier and paid initial Metal setup.
The layer row sums the next four calls. These two rows share one process.

| Work | Scores | Selected or assigned | Score / selection differences | Peak shared bytes |
|---|---:|---:|---:|---:|
| MIS 2,560 | 2,560 | 612 | 0 / 0 | 360,448 |
| MIS 4,096 | 4,096 | 1,024 | 0 / 0 | 524,288 |
| 16-layer carrier, escape | 38,200 | 10,000 pads | 0 / 0 | 5,767,168 across both stages |
| Same carrier, layers | 320,000 | 5,000 nets | 0 / 0 | same process |

The cap was 64 MiB per call. The CPU verified MIS independence,
maximality and canonical order. The carrier test also checked copper
continuity for every net and found zero clearance violations. The layer
assignments are a separate solver result. They do not select the layers
of the connected tracks. The hash covers scores and ordered selections,
plus escape IDs, assigned layers, route and assignment digests on the carrier.
Metal was slower than each CPU thread count in all four comparisons.
Four threads won both carrier stages. The escape comparison between
one and sixteen threads is **not resolved**.

[Full samples, SHA-256 and environment](item202_metal_mis_escape.json)

| Workload | Arm | Min ms | Median ms | Max ms | Range ms | Spread | Peak RSS MiB | vs first arm |
|---|---|---:|---:|---:|---|---:|---:|---|
| 2560 | 1t | 0.586417 | 0.6 | 0.63625 | [0.586417..0.63625] | 8.31% | 7.41 | reference |
| 2560 | 4t | 0.643292 | 0.655416 | 0.685792 | [0.643292..0.685792] | 6.48% | 7.44 | slower |
| 2560 | 16t | 0.738542 | 0.7495 | 0.770167 | [0.738542..0.770167] | 4.22% | 7.45 | slower |
| 2560 | metal | 34.764875 | 35.635791 | 37.004583 | [34.764875..37.004583] | 6.28% | 15.11 | slower |
| 4096 | 1t | 0.838458 | 0.859125 | 0.886834 | [0.838458..0.886834] | 5.63% | 7.77 | reference |
| 4096 | 4t | 0.889917 | 0.897084 | 0.919041 | [0.889917..0.919041] | 3.25% | 7.75 | slower |
| 4096 | 16t | 0.947375 | 0.982042 | 1.035542 | [0.947375..1.035542] | 8.98% | 7.75 | slower |
| 4096 | metal | 37.062 | 38.755083 | 40.664958 | [37.062..40.664958] | 9.30% | 15.45 | slower |
| carrier escape | 1t | 0.323375 | 0.36175 | 0.370459 | [0.323375..0.370459] | 13.02% | 68.98 | reference |
| carrier escape | 4t | 0.23675 | 0.242083 | 0.257666 | [0.23675..0.257666] | 8.64% | 68.97 | faster |
| carrier escape | 16t | 0.323292 | 0.335041 | 0.350709 | [0.323292..0.350709] | 8.18% | 69.12 | not resolved |
| carrier escape | metal | 31.71575 | 31.928917 | 33.156917 | [31.71575..33.156917] | 4.51% | 79.69 | slower |
| carrier layer | 1t | 0.963293 | 0.975458 | 1.032291 | [0.963293..1.032291] | 7.07% | 68.98 | reference |
| carrier layer | 4t | 0.732709 | 0.752584 | 0.80025 | [0.732709..0.80025] | 8.97% | 68.97 | faster |
| carrier layer | 16t | 1.407751 | 1.456124 | 1.517125 | [1.407751..1.517125] | 7.51% | 69.12 | slower |
| carrier layer | metal | 8.629375 | 9.323834 | 9.401834 | [8.629375..9.401834] | 8.28% | 79.69 | slower |

| Workload | Arms | Repeats per arm | SHA-256 |
|---|---|---:|---|
| 2560 | all | 5/5 | `50dbbcfd419bc04a8dc3a87aba587e18a53255d4ff6edaabe526153cd8481b24` |
| 4096 | all | 5/5 | `61932f014ef3cc72c6bfbbc68c0c4bf111222b86378b3b94a31ea63e4cd323d9` |
| carrier | all | 5/5 | `cbde1c0d811afe5d54688bb26df8f2d48ad6bb4eb815957598ab55f83ca3997d` |

## 919. Causal materials

The [standalone test output](checks.txt) records all 16 passing Catch2
cases and 60,772 assertions. Fourteen cases cover materials and two cover
keymaps. The parity case exercised live M5 Max Metal five times. The other
cases include analytic and CPU checks.

The timed cases isolate rough copper surface impedance with a Huray
snowball fit, a magnetic slab with Debye and Lorentz terms, and a
Djordjevic–Sarkar dielectric, then combine them. Each arm solves a
6 × 4 × 3 node field for 100 steps and a 3 × 2 × 2 port for 2,400 steps.
The timer includes both solves with the loss budget, excluding fixture
construction and material fitting. Each Metal arm executed 2,500 device
steps. All scalar, NEON and Metal field bytes, traces and complex S11
values at 10, 16 and 22 GHz agreed exactly. The hash concatenates those
three outputs. The combined hash matches the standalone test.

NEON versus scalar is **not resolved** in every case. Metal was slower
than both CPU arms on each fixture. The device checks its field, site and
pole buffers individually against the reported buffer limit. The module
does not report a separate device peak. The table gives process RSS.

[Full samples, SHA-256 and environment](item919_fdtd_materials.json)

| Workload | Arm | Min ms | Median ms | Max ms | Range ms | Spread | Peak RSS MiB | vs first arm |
|---|---|---:|---:|---:|---|---:|---:|---|
| copper | scalar | 1.763625 | 1.806333 | 1.849792 | [1.763625..1.849792] | 4.77% | 6.38 | reference |
| copper | neon | 1.797708 | 1.799792 | 1.827375 | [1.797708..1.827375] | 1.65% | 6.39 | not resolved |
| copper | metal | 689.889584 | 695.253875 | 769.958875 | [689.889584..769.958875] | 11.52% | 14.50 | slower |
| magnetic | scalar | 0.553625 | 0.559041 | 0.624208 | [0.553625..0.624208] | 12.63% | 6.22 | reference |
| magnetic | neon | 0.549625 | 0.558875 | 0.568208 | [0.549625..0.568208] | 3.33% | 6.22 | not resolved |
| magnetic | metal | 659.718958 | 677.27975 | 752.948459 | [659.718958..752.948459] | 13.77% | 14.30 | slower |
| dielectric | scalar | 0.778042 | 0.785792 | 0.794375 | [0.778042..0.794375] | 2.08% | 6.28 | reference |
| dielectric | neon | 0.758333 | 0.776375 | 0.7925 | [0.758333..0.7925] | 4.40% | 6.28 | not resolved |
| dielectric | metal | 574.814084 | 687.544458 | 693.528583 | [574.814084..693.528583] | 17.27% | 14.39 | slower |
| combined | scalar | 2.189416 | 2.237125 | 2.3185 | [2.189416..2.3185] | 5.77% | 6.56 | reference |
| combined | neon | 2.246333 | 2.292 | 2.321708 | [2.246333..2.321708] | 3.29% | 6.52 | not resolved |
| combined | metal | 699.211 | 714.836875 | 786.592125 | [699.211..786.592125] | 12.22% | 14.55 | slower |

| Workload | Arms | Repeats per arm | SHA-256 |
|---|---|---:|---|
| copper | all | 5/5 | `4add9155d540a41c0c867b5dfc87e0894c406b7281fe392e460ff509cb6ec340` |
| magnetic | all | 5/5 | `9f73e27bd6dc1e3e0cee2575cd05ccf2a8ef247909ce135e4c03e8c47448c7c6` |
| dielectric | all | 5/5 | `54e13b913b50679d7c1799d3ea68e3d4f0573ea5b97a8ac1222be9767f494e30` |
| combined | all | 5/5 | `e248b83df8a9e3143bd5816ebbdd33075ad11c3e08a03fef61f432a4f42e4d34` |

## Scope and reproduction

This is a workload screen. The 29-board fixed-placement routing benchmark
was excluded. The drivers exercise field solvers, synthetic raster tables,
placement alternatives and standalone advice. Only the two placement
inputs generated native PCBs for DRC. No DSN routing sessions or PC
comparisons were made. This sweep cannot qualify a general router speed
change, an automatic backend, a real-board static build or an equal-time
placement policy. Before changing defaults, test the actual target workloads,
including the full board gates, and measure setup reuse separately.

Run the following in Bash on the M5 Max from the sweep branch with a fresh
external build root. Set `K` to KiCad.app's Contents directory, `DEMO` to the
installed ecc83-pp.kicad_pcb, and `CATCH` to an offline Catch2 v3.7.1 source
tree (`fa43b77429ba76c462b1898d6cd2f2d7a9416b14`). Use CMake 4.5.2 and
Ninja. The five JSON files are written beside the driver, so reproduce in
a disposable checkout. The extra source extracts stay read-only. The
build script instruments the test harness for Item 202 in the external
directory. It leaves the production translation units untouched.

```bash
set -eu
export B="$(mktemp -d)" CATCH
export PATH="$K/MacOS:$PATH" PYTHONDONTWRITEBYTECODE=1
P="$K/Frameworks/Python.framework/Versions/Current/bin/python3"
R=bench/sweeps/2026-12-30_m5max-exclusive-metal-202-546-212-217-919
S='(version 1)(allow default)(deny network*)'
kicad-cli version
"$P" -c 'import pcbnew; print(pcbnew.GetBuildVersion())'
git diff --quiet ea3fdcd7a5bbe9025348bd0de59318fc67143e77 -- . ":(exclude)$R"
mkdir "$B/item202" "$B/item919"
git archive 3427f6ae299ddcf73417a0df10fecf2c20613d5d | tar -xf - -C "$B/item202"
git archive a583c7274264cc8d6c2c84092c681f6951f70797 | tar -xf - -C "$B/item919"
chmod -R a-w "$B/item202" "$B/item919"
flags=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_FDTD_METAL=ON
       -DCMAKE_CXX_FLAGS=-ffp-contract=off -DCMAKE_OBJCXX_FLAGS=-ffp-contract=off)
cmake -S . -B "$B/main" "${flags[@]}" -DKR_ENABLE_METAL=ON -DKR_METAL_PLACER=ON \
  -DFETCHCONTENT_SOURCE_DIR_CATCH2="$CATCH"
cmake --build "$B/main" --target hyperroute Catch2WithMain -j 14
for n in 202 919; do
  cmake -S "$B/item$n" -B "$B/b$n" "${flags[@]}" -DKR_BUILD_TESTS=OFF
  cmake --build "$B/b$n" --target kr_core -j 12
done
bash "$R/build.sh"
sandbox-exec -p "$S" env KR_REQUIRE_METAL_PLACER=1 KR_REQUIRE_METAL_RASTER=1 \
  "$B/tests" '[exact_raster],[fdtd_accel],[fdtd_metal],[gpu_placer]'
sandbox-exec -p "$S" "$B/test202"
sandbox-exec -p "$S" "$B/test919"
sandbox-exec -p "$S" "$P" tools/kicad_roundtrip.py prepare "$DEMO" "$B/prepared"
caffeinate -dims "$P" "$R/measure.py" 546 212
caffeinate -dims "$P" "$R/measure.py" 217 202 919
```

The driver accepts individual item numbers for repeating interrupted blocks.
It checks the slot before and after each invocation. Inspect the host and
repeat the whole affected item if a check fails. Compute each table from
the five samples grouped by case and arm. Use `ms` for totals and the named
phase fields for raster, escape and layer rows. Compare unrounded extrema.
