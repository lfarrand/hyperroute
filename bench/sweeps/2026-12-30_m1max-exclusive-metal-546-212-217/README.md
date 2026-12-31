# M1 Max qualification for items 546, 212 and 217

30 December 2026 · Source `2829a362f608ff4308aba81e9cd347aa33ee9af8`

Metal saved one via on ecc83-pp. Both placers closed all 41 connections across
three boards. The field solver reproduced scalar fields exactly, and every
raster cell matched. These are fixture results. No router default changed.

## Timing conditions

[Item 296](../../../docs/BENCHMARKS.md#apple-hardware-timing-protocol) on MacBookPro18,2,
Apple M1 Max, 32 GPU cores, 64 GiB unified memory, macOS 27.3.1 (26C91).
Apple Clang 17.0.0, arm64 Release, `-O3 -ffp-contract=off`, ordinary pages.
Set `KR_FDTD_METAL`, `KR_ENABLE_METAL` and `KR_METAL_PLACER` to `ON`.
The probes checked interactive QoS. Routing used eight threads for eight
performance cores. macOS provides no hard affinity.

KiCad's Python ran `tools/bench.py --check-env` [before](env_before.json)
and [after](env_after.json). CLI, pcbnew and the prepared demo's DSN reported
10.0.9. AC, power mode 0, Low Power Mode off, `caffeinate -dims`, nominal
thermal state and no reported CPU limits. Every solver, placement, export and DRC workload
ran under a network-denying sandbox. The controller checked power, clock drift,
`ps -eo comm=` against the repository's competitor list and other processes'
CPU use. Samples cannot exclude activity between checks.

The initial validation pass discarded interrupted rounds. For timing, we
restarted the entire fixture if another process reached 25% of one core at either
boundary of an arm. The records list rejected attempts. Twelve fixtures passed.
The extra 129×129×65 grid remained **in use** after 22 interrupted attempts.
Its five validation rounds are diagnostic only and carry no speed claim.

Each arm starts a fresh process. Discard one warm-up per arm, then run
ABC/BCA/CAB/ACB/BAC for fields and AB/BA/AB/BA/AB otherwise, in table order.
Overlapping ranges would be “not resolved”. Spread is
(max − min) / median. RSS is the largest process high-water mark in the five
runs. Metal bytes cover explicit shared buffers, excluding driver allocations.
Shared buffers can also count toward RSS. The JSON gives seconds, hashes and per-run counters.
No run reached the five-second calibration threshold.

## 546 · Binary64 fields

NEON was fastest on every qualified fixture. On the dense grids, Metal
trailed scalar at 64×64×32 and overtook it at 128×128×64. The two sizes
bound the observed change in order. They give no exact crossover threshold.

| Fixture | Arm | Median ms | [min..max] ms | Spread | RSS MiB | Metal bytes | vs CPU |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 9×5×9 | scalar | 0.2033 | [0.2011..0.2067] | 2.77% | 5.78 | 0 | reference |
| 9×5×9 | NEON | 0.1640 | [0.1606..0.1684] | 4.78% | 5.88 | 0 | faster |
| 9×5×9 | Metal | 53.9402 | [44.6445..55.3701] | 19.88% | 12.62 | 51,512 | slower |
| 25×13×9 | scalar | 1.3885 | [1.3841..1.4039] | 1.43% | 6.08 | 0 | reference |
| 25×13×9 | NEON | 1.0904 | [1.0868..1.1020] | 1.39% | 6.38 | 0 | faster |
| 25×13×9 | Metal | 56.4525 | [56.1707..56.8611] | 1.22% | 13.12 | 271,176 | slower |
| 64×64×32 | scalar | 65.4680 | [65.3157..65.6170] | 0.46% | 15.62 | 0 | reference |
| 64×64×32 | NEON | 50.4484 | [50.3126..50.7161] | 0.80% | 24.97 | 0 | faster |
| 64×64×32 | Metal | 108.9704 | [106.5748..111.8064] | 4.80% | 32.59 | 8,672,680 | slower |
| 128×128×64 | scalar | 535.1745 | [531.0506..536.5690] | 1.03% | 80.73 | 0 | reference |
| 128×128×64 | NEON | 443.2598 | [442.4341..448.9777] | 1.48% | 143.23 | 0 | faster |
| 128×128×64 | Metal | 483.9180 | [482.7240..484.6850] | 0.41% | 154.31 | 60,202,392 | faster |
| 129×129×65 | scalar | 556.4625 | [548.7378..565.6038] | 3.03% | 82.83 | 0 | in use |
| 129×129×65 | NEON | 454.0542 | [453.6920..463.8625] | 2.24% | 146.83 | 0 | in use |
| 129×129×65 | Metal | 502.3995 | [496.3636..506.2372] | 1.97% | 158.30 | 61,757,688 | in use |
| port | scalar | 1.5482 | [1.5377..1.6303] | 5.99% | 5.84 | 0 | reference |
| port | NEON | 0.9749 | [0.9716..0.9822] | 1.08% | 5.80 | 0 | faster |
| port | Metal | 489.1384 | [485.6268..489.3109] | 0.75% | 12.58 | 9,408 | slower |

[Field record](item546_fdtd.json). Time the full solver call including setup,
transfers, 16 steps and readback. Use the graded pulse, three probes, CPML
2/1/2, compact coefficients and combined passes. The 9 and 25 grids follow
`tests/test_fdtd_accel.cpp`. Extend the dense copper pattern on 64 and 128.
The 129 grid extends the axes of the sparse fixture. Metal implements
binary64 in software. Check NEON pair counts and Metal transfers.

All six field components, traces and energies matched scalar bytes, including
the M4 Pro hashes on the three common grids. For each arm and grid, five
independent zero / changed pulse / zero / changed pulse / original sequences
reproduced the clean result. The changed Ez seed was −3. Both zero outputs
were entirely zero. This checks successive calls, without forcing a particular
allocation to be reused.

S11 uses a separate 25×2×2 line at 64, 80 and 96 GHz for 800 steps.
All three bins converged. The maximum complex difference was 8.29 × 10⁻¹⁶
and the largest magnitude change was 7.22 × 10⁻¹⁶ (rounded).
Repeating the 100 Ω load after 75 Ω gave identical complex bytes in all runs.

## 212 · Exact raster

CPU finished first at all three sizes. On the largest grid Metal reduced
zone, island and distance times. Dispatching the individual pad stamps
cost more than those savings. The comparison covered 2,488,320 cells per
output array across all sizes in each round.

| Fixture | Arm | Median ms | [min..max] ms | Spread | RSS MiB | Metal bytes | vs CPU |
| --- | --- | --- | --- | --- | --- | --- | --- |
| small | CPU | 3.7848 | [3.7714..3.7996] | 0.75% | 6.72 | 0 | reference |
| small | Metal | 79.7353 | [79.3143..80.2074] | 1.12% | 13.48 | 65,536 | slower |
| medium | CPU | 95.5518 | [95.4393..95.6818] | 0.25% | 12.88 | 0 | reference |
| medium | Metal | 303.4645 | [300.1774..309.9235] | 3.21% | 20.08 | 655,360 | slower |
| dense12 | CPU | 797.4884 | [796.2570..800.5707] | 0.54% | 33.08 | 0 | reference |
| dense12 | Metal | 1049.3522 | [1033.8575..1061.9719] | 2.68% | 41.53 | 2,621,440 | slower |

[Raster record](item212_exact_raster.json). Each grid has 12 layers at 100 µm
pitch. Use the M4 Pro dense12 generator at 64×40, 256×160 and 512×320 with
48, 960 and 4,032 rectangular pad stamps respectively. Time the full loop
from output allocation through the final squared Euclidean distance table.
The record separates strict 200 µm clearance, concave zone with void, canonical
four-connected islands and distance to pad centres. No Metal call fell back.
Peak shared storage is the two 16 KiB page-rounded distance tables.

Five of five repeats matched across arms for occupancy, zone, IDs, island
sizes, count, main island and distances. The four large cell arrays match
the M4 Pro hashes. These synthetic tables omit the rest of the router.

## 217 · Placement and routing

| Board | Arm | Start | Routed | Vias | mm | Expansions | PCB SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- |
| dense | CPU | – | 18/18 | 0 | 30.4953 | 31,274 | 1dc47228bebd |
| dense | Metal | 2 | 18/18 | 0 | 37.4752 | 120,798 | c5d56f701fcd |
| reuse-target | CPU | – | 3/3 | 0 | 31.5760 | 21,123 | 82970162f7f9 |
| reuse-target | Metal | 7 | 3/3 | 0 | 40.5012 | 1,878 | 4ee4899df603 |
| ecc83-pp | CPU | – | 20/20 | 1 | 276.0231 | 224,752 | 38ed5b7b8e00 |
| ecc83-pp | Metal | 4 | 20/20 | 0 | 285.5700 | 100,801 | dc7481606329 |

CPU finished first end to end on all three boards. Metal reduced placement
time alone on dense. On ecc83-pp, Metal traded 9.55 mm of extra route length
for the one-via saving, just as on M4 Pro and M5 Max.

| Fixture | Arm | Median ms | [min..max] ms | Spread | RSS MiB | Metal bytes | vs CPU |
| --- | --- | --- | --- | --- | --- | --- | --- |
| dense | CPU | 1588.2514 | [1587.0759..1593.1202] | 0.38% | 42.92 | 0 | reference |
| dense | Metal | 1611.6636 | [1599.2385..1619.8869] | 1.28% | 51.44 | 6,400 | slower |
| reuse-target | CPU | 31.4842 | [31.2143..31.8497] | 2.02% | 50.19 | 0 | reference |
| reuse-target | Metal | 289.2773 | [280.1660..291.0086] | 3.75% | 61.31 | 1,600 | slower |
| ecc83-pp | CPU | 157.0509 | [156.3106..157.7210] | 0.90% | 74.34 | 0 | reference |
| ecc83-pp | Metal | 866.8160 | [860.5560..868.8475] | 0.96% | 88.45 | 5,248 | slower |
| six | CPU | 0.7405 | [0.7314..0.8404] | 14.72% | 7.09 | 0 | reference |
| six | Metal | 51.5866 | [50.9030..53.8165] | 5.65% | 13.11 | 1,344 | slower |

[Placement record](item217_gpu_placer.json). Measure the complete sandboxed
command through PCB and report output. The JSON also gives placement time
excluding route scoring. Run `--place all --place-rounds 1 --threads 8`
with seed 1 and add `--placer-gpu` for Metal. The default CPU placer scores
one placement. Metal scored eight starts per board with no fallback. The
retained route supplies the expansion count. This is not an equal-budget test.

Prepare ecc83-pp from the KiCad 10.0.9 demo with `tools/kicad_roundtrip.py`,
retaining project rules. The exporter printed a wxApp assertion and succeeded.
Use the repository reuse-target fixture and the 20-part dense derivative from
`c4332130`. The timed driver logged the Metal buffer length and placement
intervals. Its PCB and report matched the uninstrumented CLI. All five repeats
matched both hashes per arm. KiCad refill with `--severity-error` on every
validation output found zero errors and zero opens. Timing outputs were checked
against those exact bytes. Native verifier violations, illegal placements,
courtyard overlaps and off-board pads were zero. The P1–P4 connector
courtyards extend past the demo edge in both placements.

Both shared PCB fixtures matched M4 Pro and M5 Max output hashes for each
arm. GPU reports identify the device. The separate six-part C++ row times
`tests/test_gpu_placer.cpp` geometry with its hard fence and locked part.
The CPU used one placement and Metal used four starts with five iterations.
All candidates were legal. Pose and report hashes repeated 5/5. Its synthetic
score provides no routed PCB or DRC evidence.

## Reproduction references

The measurement drivers used temporary copies of the M4 Pro sweep at
`4d6845e83` with the fixture, timing and validation changes above. The 25
and 129 field grids and the second PCB comparison follow `7b56987e5`.
Those two records used source `ea3fdcd7a`. Only output hashes and route
quality are compared across machines.
