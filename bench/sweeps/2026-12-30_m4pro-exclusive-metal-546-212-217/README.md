# M4 Pro field, raster and placement qualification

30 December 2026. The source for all arms was `ea3fdcd7a5bbe9025348bd0de59318fc67143e77`.
This is a [protocol 296](../../../docs/BENCHMARKS.md#apple-hardware-timing-protocol) screen.
Each retained run passed the exclusive slot checks. Each comparison uses the CPU in the same block on this Mac. No default changed.

## Host and method

| Check | Observed |
|---|---|
| Hardware | Mac16,11, Apple M4 Pro, 24 GiB, 12 physical and active CPUs |
| Performance levels | 2, Performance 8 and Efficiency 4 |
| Metal | Apple M4 Pro, unified, max buffer 14,302,248,960 bytes, max threadgroup dimensions 1024 × 1024 × 1024 |
| Software | macOS 27.3.1 (26C91), Apple Clang 21.0.0, Release arm64, ordinary pages |
| KiCad | CLI and bundled pcbnew 10.0.9, demo DSN host_version 10.0.9 |
| Power | AC, powermode 0, Low Power Mode off, caffeinate -dims |
| Thermal | NSProcessInfo 0 (nominal), no thermal or performance warning, no CPU power status recorded |
| Scheduling | Interactive QoS verified on each probe and placement driver, eight router threads |

| Item | Start UTC | End UTC | Load before | Load after | Drift µs | Max absolute run drift µs |
|---|---|---|---|---|---|---|
| 546 | 18:51:44 | 18:52:02 | 2.22/3.91/3.00 | 2.18/3.79/2.98 | 52.0 | 7.0 |
| 212 | 19:11:05 | 19:11:30 | 2.15/2.35/2.60 | 1.89/2.27/2.56 | 71.0 | 4.0 |
| 217 | 19:11:32 | 19:11:57 | 1.98/2.29/2.56 | 1.82/2.23/2.53 | 69.0 | 5.0 |

The six `env_*.json` files preserve both checks for each item, including the check-env
lines, process counts, load averages over 1, 5 and 15 minutes, and pmset notes.
macOS reported no numeric CPU limits. No arm used hard affinity or locked clocks.
The controller checks the repository's competing executable list with `ps -eo comm=`
before and after every run. A separate check rejects any other process at 25% CPU
or higher. Background jobs, including media analysis and the T3 renderer, interrupted
early attempts. The controller waits for a quiet slot and discards a whole affected
round. The raster block began after XProtect finished. In the saved blocks a
renderer spike cost esp_prog round 4, dense12 round 1 and ecc83-pp round 1.
All three pairs ran again. The records include excluded sample counts and
peak CPU by process, including the wait before the environment check. A snapshot cannot rule out brief activity between checks.

A fresh process runs each arm. Discard one warm-up per arm and case, then run
ABC / BCA / CAB / ACB / BAC for fields and AB / BA / AB / BA / AB otherwise.
A is the CPU reference, B is NEON for fields and Metal elsewhere, C is Metal.
All times below are milliseconds. Spread is (max − min) / median. Only disjoint
ranges support a verdict. RSS is the maximum Darwin process high-water mark across
the five trials, measured before writing probe output. It includes runtime overhead.
Hash columns abbreviate SHA-256. The JSON has full digests and individual samples.

## 546. Binary64 fields

NEON beat scalar on the two larger grids. The coupon ranges overlap.
Metal beat scalar only at 128 × 128 × 64, where NEON also beat Metal.
The three samples locate no more precise crossover.

Use the item 546 graded coupon, then extend the axes and repeat the dense copper
pattern from the 25-node fixture. All runs use 16 steps, CPML depths 2/1/2,
combined passes and compact coefficients. The reference uses one solver worker
as in the original field sweep. Check vector pair counts and the shared Metal
allocation to rule out fallback. Metal implements binary64 with integer operations.
The clock surrounds `run_fdtd` including setup, upload, updates, synchronization
and readback. Mesh construction and hashing are outside it.

| Case | Arm | Min | Median | Max | Range in ms | Spread | RSS MiB | vs CPU |
|---|---|---|---|---|---|---|---|---|
| 9 | Scalar | 0.1226 | 0.1237 | 0.1288 | [0.1226..0.1288] | 4.98% | 5.69 | reference |
| 9 | NEON | 0.1098 | 0.1130 | 0.1270 | [0.1098..0.1270] | 15.27% | 5.80 | not resolved |
| 9 | Metal | 35.6486 | 35.7328 | 36.1113 | [35.6486..36.1113] | 1.29% | 13.42 | slower |
| 64 | Scalar | 43.0943 | 43.1919 | 43.2393 | [43.0943..43.2393] | 0.34% | 15.53 | reference |
| 64 | NEON | 34.3080 | 34.4035 | 34.8121 | [34.3080..34.8121] | 1.47% | 24.89 | faster |
| 64 | Metal | 73.4532 | 73.9993 | 75.4027 | [73.4532..75.4027] | 2.63% | 33.28 | slower |
| 128 | Scalar | 353.9181 | 354.4312 | 357.9965 | [353.9181..357.9965] | 1.15% | 80.64 | reference |
| 128 | NEON | 287.3913 | 288.7715 | 290.1493 | [287.3913..290.1493] | 0.96% | 143.16 | faster |
| 128 | Metal | 324.8725 | 325.9085 | 327.9137 | [324.8725..327.9137] | 0.93% | 155.08 | faster |

| Case | Nodes | Scalar host | NEON host | Metal host | Metal buffer | Pulse SHA | Zero SHA |
|---|---|---|---|---|---|---|---|
| 9 | 9 × 5 × 9 | 40392 | 106424 | 127744 | 51512 | 1fa0fceceb618a2a | 7bf2a9cfd6dd12ec |
| 64 | 64 × 64 × 32 | 10092544 | 19183968 | 20360616 | 8672680 | d62b3aa16c487a5c | 712034c909f8d1ad |
| 128 | 128 × 128 × 64 | 78118912 | 139815600 | 144657816 | 60202392 | a44511a6e721ca80 | def6984996f5b987 |

All six field components, three probe histories and energy samples matched scalar
byte for byte on all 45 timed calls. Maximum absolute field difference was zero.
[Reset checks](reset.json) repeat five times per arm and size. The all-zero state
before and after a different nonzero seed was byte-identical. The normal pulse
after that seed also matched the clean run each time. Host and device storage
above are bytes from FdtdProfile. Host includes the shared buffer. Do not sum them.

The open field grids have no port. The [separate S11 check](item546_fdtd.json)
uses the earlier 25 × 2 × 2 line, 50 Ω reference, 100 Ω load, 800 steps and
64/80/96 GHz. All three bins were valid. Five runs per arm repeated exactly.
Maximum complex S11 difference was 0 for scalar and 8.29036 × 10⁻¹⁶ for both
NEON and Metal. Compensated accumulation passes the 0.001 criterion but fails
strict scalar bit equality. This is an accuracy check only.

## 212. Exact integer raster

All 21 KRT boards were hydrated. [The record](item212_exact_raster.json) lists
them and hashes the three inputs used here. These are board-derived kernel
fixtures. KiCad supplies the bounding box, copper stack and pad extents per
layer. Round the pad bounding boxes to integer micrometres, stamp each within a
local window at strict 200 µm clearance, and combine the stamps. Use a common
synthetic concave plane with a rectangular void, label surviving cells and take
the squared distance to the nearest snapped pad centre. Dense12 is synthetic.
These fixtures omit track, edge and full zone rules. They do not qualify whole
router static builds or production zone refill.

The total starts before allocating the planes and ends with all four outputs
resident on the host. It includes device and pipeline setup, page allocation,
dispatches, waits and canonical label assignment. The CPU EDT checks every
seed. Metal borrows whole 16 KiB pages. Its two EDT tables alone require
`2 × round_up(nx × ny × 8, 16384)` bytes per active layer. RSS includes all
retained layers. The second timing table gives phase medians.

| Case | Arm | Min | Median | Max | Range in ms | Spread | RSS MiB | vs CPU |
|---|---|---|---|---|---|---|---|---|
| cap_chain | CPU | 0.9107 | 0.9529 | 1.0120 | [0.9107..1.0120] | 10.64% | 6.09 | reference |
| cap_chain | Metal | 37.1484 | 37.5758 | 38.8291 | [37.1484..38.8291] | 4.47% | 13.81 | slower |
| esp_prog | CPU | 6.6515 | 6.7563 | 7.0577 | [6.6515..7.0577] | 6.01% | 6.70 | reference |
| esp_prog | Metal | 52.2838 | 53.5633 | 54.9700 | [52.2838..54.9700] | 5.02% | 14.61 | slower |
| glasgow_revC | CPU | 319.9631 | 320.3643 | 322.1633 | [319.9631..322.1633] | 0.69% | 21.06 | reference |
| glasgow_revC | Metal | 239.3012 | 244.8451 | 245.4888 | [239.3012..245.4888] | 2.53% | 32.41 | faster |
| dense12 | CPU | 565.5737 | 569.7753 | 571.8975 | [565.5737..571.8975] | 1.11% | 32.86 | reference |
| dense12 | Metal | 529.0352 | 535.9142 | 562.0407 | [529.0352..562.0407] | 6.16% | 44.06 | faster |

| Case | Grid | Pitch µm | Pad stamps | Cells | Occupancy | Zone | Labels | EDT |
|---|---|---|---|---|---|---|---|---|
| cap_chain | 105 × 81 × 2 | 250 | 12 | 17010 | cabf34a73ed8 | 262e5ee73ba2 | 52837f5c83b0 | e4773502f0ac |
| esp_prog | 255 × 117 × 2 | 125 | 96 | 59670 | b27af75b86bc | f37134a15082 | 75c9b87340cf | b61a355f3784 |
| glasgow_revC | 641 × 393 × 4 | 125 | 1600 | 1007652 | ddb238873736 | 95b46a091bac | 3058432f33e3 | 0cb9435aec5f |
| dense12 | 512 × 320 × 12 | 100 | 4032 | 1966080 | b7d8881b7c5f | eaeef9b04ed3 | 36f3c345bd89 | a020b33121a8 |

| Case | Arm | Static ms | Zone ms | Labels ms | EDT ms |
|---|---|---|---|---|---|
| cap_chain | CPU | 0.1354 | 0.6693 | 0.0659 | 0.0771 |
| cap_chain | Metal | 35.009 | 0.6828 | 0.6714 | 1.0656 |
| esp_prog | CPU | 2.4703 | 2.4097 | 0.196 | 1.7149 |
| esp_prog | Metal | 49.8433 | 0.771 | 1.4872 | 1.9703 |
| glasgow_revC | CPU | 42.4042 | 41.8213 | 3.0946 | 233.4565 |
| glasgow_revC | Metal | 230.135 | 1.9717 | 3.9083 | 8.811 |
| dense12 | CPU | 91.7364 | 81.2813 | 5.675 | 391.281 |
| dense12 | Metal | 509.562 | 4.8662 | 6.5577 | 14.884 |

Across 3,050,412 cells and four arrays, each Metal pass matched 12,201,648
CPU values. All five passes matched, 61,008,240 comparisons with zero differences
and no fallback. Hashes above cover the concatenated layers of each output.
Metal was slower on cap_chain and esp_prog. It was faster on glasgow_revC and
dense12 because the EDT savings exceeded the cost of separate pad dispatches.
The dense12 ranges cleared each other by only 3.53 ms, with 6.16% Metal spread.
Batching stamps is worth testing before extending this result to the router.

## 217. Placement and routing

Use the [prior item 217 inputs](../2026-12-29_item217-m5max-metal-placer/README.md),
synthetic reuse-target and the installed ecc83-pp demo stripped of tracks, vias
and pours, with its project rules. Both use seed 1, all parts and one round.
The CPU places once. Metal uses eight starts, with all eight scored by the CPU.

The first table times the CPU thermal placement call or the Metal placement
call including legalization and selection, subtracting time in its recursive
route-and-score calls. [The build helper](build.py) adds the clocks in an
external copy of the loop and links the same Release library. Each warm-up
checks the resulting PCB and report against the uninstrumented executable.
The second table includes the full command from sandbox launch through output,
including routing. DRC runs afterward. RSS covers the full command in both.

| Case | Arm | Min | Median | Max | Range in ms | Spread | RSS MiB | vs CPU |
|---|---|---|---|---|---|---|---|---|
| reuse-target | CPU | 0.5062 | 0.5160 | 0.5746 | [0.5062..0.5746] | 13.25% | 55.94 | reference |
| reuse-target | Metal | 43.4720 | 46.6430 | 47.2040 | [43.4720..47.2040] | 8.00% | 68.97 | slower |
| ecc83-pp | CPU | 40.1581 | 40.8862 | 41.4895 | [40.1581..41.4895] | 3.26% | 74.72 | reference |
| ecc83-pp | Metal | 197.2234 | 199.3405 | 202.1527 | [197.2234..202.1527] | 2.47% | 99.28 | slower |

| Case | Arm | Min | Median | Max | Range in ms | Spread | RSS MiB | vs CPU |
|---|---|---|---|---|---|---|---|---|
| reuse-target | CPU | 21.9905 | 22.1535 | 26.0150 | [21.9905..26.0150] | 18.17% | 55.94 | reference |
| reuse-target | Metal | 209.1010 | 211.4441 | 216.4627 | [209.1010..216.4627] | 3.48% | 68.97 | slower |
| ecc83-pp | CPU | 92.6087 | 93.6835 | 94.7430 | [92.6087..94.7430] | 2.28% | 74.72 | reference |
| ecc83-pp | Metal | 545.5622 | 548.5079 | 557.9490 | [545.5622..557.9490] | 2.26% | 99.28 | slower |

| Board | Arm | Routed | Vias | mm | Expansions | DRC | Illegal | PCB SHA | Report SHA |
|---|---|---|---|---|---|---|---|---|---|
| reuse-target | CPU | 3/3 | 0 | 31.576 | 21123 | 0 | 0 | 82970162f7f950 | 167bf1c6c6930f |
| reuse-target | Metal | 3/3 | 0 | 40.5012 | 1878 | 0 | 0 | 4ee4899df60348 | 15650b8e05de22 |
| ecc83-pp | CPU | 20/20 | 1 | 276.0231 | 224752 | 0 | 0 | 38ed5b7b8e0055 | ca8877c50c4155 |
| ecc83-pp | Metal | 20/20 | 0 | 285.57 | 100801 | 0 | 0 | dc74816063298a | 0d4de9b82bef2b |

The [20 measured placements](item217_gpu_placer.json) had zero verifier,
placement or courtyard violations. KiCad 10.0.9 DRC with zone refill and error
severity found zero errors and zero unconnected items in each output.
PCB and report bytes and retained-route expansions repeated 5/5 for each
board and arm. The CPU and Metal inputs matched the earlier sweep. The
Metal winners were starts 7 and 4 respectively, numbered from zero.

Both timing ranges favour CPU on both inputs. Rank by routed count, then
fewer vias, then shorter length. CPU won on reuse-target by 8.9252 mm.
Metal won on ecc83-pp by one via despite adding 9.5469 mm. This compares
one CPU placement with eight Metal starts under the same command options.
It does not measure the best result each placer can produce in equal time.

## Reproduce

Start at the repository root with this sweep present on the stated base. Set
`B` to an empty build directory outside the checkout and `KICAD` to the
Contents directory of KiCad.app. Set `DEMO` to the installed ecc83-pp.kicad_pcb.
Use the same compiler and run one block at a time. Outputs go to `B`.

```sh
S=bench/sweeps/2026-12-30_m4pro-exclusive-metal-546-212-217
K="$KICAD/Frameworks/Python.framework/Versions/Current/bin/python3"
export PATH="$KICAD/MacOS:$PATH" PYTHONDONTWRITEBYTECODE=1
cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF \
  -DKR_FDTD_METAL=ON -DKR_ENABLE_METAL=ON -DKR_METAL_PLACER=ON \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build "$B" -j8 --target hyperroute
python3 "$S/build.py" "$B"
caffeinate -dims "$K" "$S/run.py" "$B" 546
caffeinate -dims "$K" "$S/run.py" "$B" 212
caffeinate -dims "$K" "$S/run.py" "$B" 217 "$DEMO"
caffeinate -dims "$K" "$S/reset.py" "$B"
```

The controller runs probes, HyperRoute, board preparation and DRC with network
access denied by sandbox-exec. Process checks run outside that sandbox because
it blocks ps. KiCad printed a wxApp assertion while reading boards but completed
preparation. Check the DSN header and input hashes before comparing runs.
There is no SES on this native PCB path or on the direct kernels. The PC
routing suite has no matching session baseline for these inputs. No cross-host
time, equal-time StudyPC verdict, or default backend change follows from this screen.
