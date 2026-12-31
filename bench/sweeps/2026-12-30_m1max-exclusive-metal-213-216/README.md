# M1 Max Metal qualification, 30 December 2026

Metal won one of twelve synthetic comparisons. At 1,048,576 cells, occupancy took
50.59 ms on Metal and 66.28 ms on CPU at the median. The ranges separated in
the other direction at 262,144 cells. These samples bracket a crossover for this
footprint. They do not locate the threshold or predict complete routing times.

The CPU won all three distance, clearance and conductance comparisons.
The M1 Max ran Metal acceleration structures and ray queries. It lacks the
dedicated ray-tracing hardware introduced with Apple GPU family 9. That hardware
remains unqualified. All results below are local to this Mac.

## Scope and timing

The record is based on `2829a362f608ff4308aba81e9cd347aa33ee9af8`.
Both arms use the standalone modules from `8739be2950bfc83f358ee353005a48df4da22683`.
Apple Clang 17.0.0 (clang-1700.6.3.2) built arm64 C++20 Release with
`-O3 -DNDEBUG -ffp-contract=off -fobjc-arc -DKR_METAL_TABLES`.
The CPU clearance index is a fixture-specific reference described below.
The default CPU mode of the module materializes the Cartesian product.

Each input had one discarded pass per arm, then five rounds in CPU/Metal,
Metal/CPU, CPU/Metal, Metal/CPU, CPU/Metal order. Each call used a fresh process.
The steady clock starts after input generation and stops when the synchronous
API returns. This includes validation, output allocation, index or graph setup,
device and queue creation, pipeline setup, dispatch, waits and CPU completion
where applicable. Process launch, fixture generation, independent checks, hashing
and file output are outside the interval. A persistent device or cached pipeline
would be a different experiment.

The table gives **median [min..max] in milliseconds**. Spread is range divided
by median. A Metal win needs its maximum below the CPU minimum. A Metal loss
needs its minimum above the CPU maximum. Any overlap is **not resolved**.
The two fallback cases measure recovery only. All decisions use integer nanoseconds.

| Class and size | CPU ms | Spread | Metal request ms | Spread | Metal verdict |
|---|---|---|---|---|---|
| A 16,384 | 1.057541 [1.055375..1.110833] | 5.24% | 48.807375 [39.250417..49.054250] | 20.09% | slower |
| A 262,144 | 16.603459 [16.587458..16.692416] | 0.63% | 49.273209 [49.248458..49.700167] | 0.92% | slower |
| A 1,048,576 | 66.283833 [66.206792..66.326750] | 0.18% | 50.589375 [50.063250..51.204334] | 2.26% | faster |
| C 16,384 | 2.236166 [2.227708..2.254833] | 1.21% | 81.790875 [80.311583..85.452000] | 6.28% | slower |
| C 262,144 | 38.095875 [37.966542..38.129083] | 0.43% | 209.671208 [205.215417..210.698250] | 2.61% | slower |
| C 1,048,576 | 181.034250 [180.569833..192.382000] | 6.52% | 503.898000 [501.662834..509.579084] | 1.57% | slower |
| B 2,305 | 2.168875 [2.144584..2.194667] | 2.31% | 83.245958 [73.202500..85.994333] | 15.37% | slower |
| B 10,001 | 17.658459 [17.634000..18.165458] | 3.01% | 99.059333 [88.413458..102.465625] | 14.19% | slower |
| B 65,537 | 144.860917 [144.608291..147.800750] | 2.20% | 231.203541 [222.196666..233.593084] | 4.93% | slower |
| D 4,096 | 7.611250 [7.584750..7.872583] | 3.78% | 61.769666 [61.307666..62.605917] | 2.10% | slower |
| D 16,384 | 32.613375 [32.589041..32.726709] | 0.42% | 98.750916 [97.524625..101.286042] | 3.81% | slower |
| D 65,536 | 133.664833 [133.483792..137.388167] | 2.92% | 309.278709 [305.630084..312.041375] | 2.07% | slower |
| D preflight | 0.001334 [0.001292..0.001375] | 6.22% | 0.001584 [0.001375..0.001667] | 18.43% | fallback, not resolved |
| D stall | 0.001250 [0.001250..0.001292] | 3.36% | 47.714750 [47.077917..48.501708] | 2.98% | fallback, slower |

## Item 213

A uses square single-layer grids of side 128, 512 and 1,024 with a 29-cell
integer disk of radius three. Seed 213 drives a 32-bit LCG with multiplier
1,664,525 and increment 1,013,904,223. Each cell holds a static word, occupancy
count and rim flag. Both blocker and maximum count must match.

C uses the same sizes with directed four-neighbour CSR, vertex zero isolated,
a central goal and edge cost `10 + (17u + 13v) mod 7`. Reverse CPU Dijkstra
sets the exact upper limit on each Metal label. One label per scale is infinite.
The GPU performs synchronous relaxation until convergence.

The module checks `MTLBuffer.contents` against each original page pointer on
every successful shared binding. A shares four inputs and two outputs. C shares
row offsets, edges and both label arrays. Small dispatch constants and the
change flag are separate. No staging copy of these arrays is needed.

| Case | Shared identities per call | Mismatched cells | Inadmissible cells | Unreachable |
|---|---|---|---|---|
| A 16,384 | 6 | 0 | — | — |
| A 262,144 | 6 | 0 | — | — |
| A 1,048,576 | 6 | 0 | — | — |
| C 16,384 | 4 | 0 | 0 | 1 |
| C 262,144 | 4 | 0 | 0 | 1 |
| C 1,048,576 | 4 | 0 | 0 | 1 |

## Item 216

B uses horizontal 100,000 nm obstacles at 100,000 nm pitch, 25,000 nm radii,
50,000 nm clearance and diagonal queries spanning 2.8 mm per axis. The CPU
indexes starts by x then y, searches the expanded query box and calls the
module's integer predicate. The untimed CPU pass also checks the complete
Cartesian product independently of the index. Metal builds an acceleration
structure, casts midpoint rays, reads a bit mask and runs the same CPU predicate.
One extra candidate survives the conservative filter at each scale.

Three parallel probes at x = 900 mm have edge gaps of 49,999, 50,000 and
50,001 nm. Only the first violates. Every pass checked all three decisions and
the full ordered list of violating pairs.

| Obstacles | Queries | All pairs | CPU candidates | Metal candidates | Violations | Missed | Extra |
|---|---|---|---|---|---|---|---|
| 2305 | 128 | 295040 | 116252 | 116253 | 14626 | 0 | 0 |
| 10001 | 1024 | 10241024 | 949532 | 949533 | 119458 | 0 | 0 |
| 65537 | 8192 | 536879104 | 7615772 | 7615773 | 958114 | 0 | 0 |

D compares FP64 Jacobi-preconditioned conjugate gradients against FP32 Metal
corrections with FP64 host updates and residual checks. A grounded square
conductance grid has diagonal 4.125, off-diagonal −1 at each direct neighbour
and right-hand side `((103i mod 101) + 1) / 101`. The solver target is 5e−13.
The harness also subtracts every CSR product directly from the right-hand side
and checks the relative 2-norm against 1e−12. Each residual column reports the
worst of the five runs, taking the larger of both residual calculations.

Preflight rejects diagonal (1e−16, 1) before dispatch. The stall case has unit
diagonal and off-diagonal −1 + 2⁻³⁰. Narrowing loses the perturbation, so the
first GPU correction stalls. Both use the CPU from zero and reproduce
the FP64 vector exactly. These are fallback checks, excluded from the win count.

| Case | Nonzeros | CPU residual | Requested Metal residual | Max absolute Δx | Outer passes | Returned by |
|---|---|---|---|---|---|---|
| D 4,096 | 20224 | 3.7314e-13 | 4.1829e-13 | 2.4043e-12 | 4 | metal |
| D 16,384 | 81408 | 3.8552e-13 | 4.797e-13 | 2.9203e-12 | 4 | metal |
| D 65,536 | 326656 | 4.3503e-13 | 2.8706e-15 | 3.0784e-12 | 5 | metal |
| D preflight | 2 | 0 | 0 | 0 | 0 | cpu |
| D stall | 4 | 0 | 0 | 0 | 1 | cpu |

## Repeatability and memory

SHA-256 covers little-endian result bytes in index order. A concatenates
uint32 blockers and uint16 maxima. C uses uint64 labels. B uses uint32 query
and obstacle pairs after exact filtering. D uses FP64 solution vectors.
Both arms repeated their own digest five times at every size. “Same” means
the CPU bytes equal the requested Metal arm. Fallback hashes cover CPU results.

| Case | CPU SHA-256 | Metal request SHA-256 | Repeats |
|---|---|---|---|
| A 16,384 | same | `77c8212b98603e314c82141e355517f4e1786a22ab67e14f7b53e879c579bf7a` | 5/5 |
| A 262,144 | same | `007f7e6f6e0a16a5d70404c94e7a0c1868dd73e881c162a0190f5268fc7a5f88` | 5/5 |
| A 1,048,576 | same | `63bda8600cf334ff0d0137d6bfcd7306f54a107abef248b8713f0601183c6d92` | 5/5 |
| C 16,384 | same | `8d0cd015778cf260d78cfa5544cb218856a785456af3d0e16a1ff56ad9193119` | 5/5 |
| C 262,144 | same | `3faddfcf3ac8c74d1be65159204170bcf1f3c0ad8abd8e727f7466adeb60734c` | 5/5 |
| C 1,048,576 | same | `e88d88193448c0942cbaa30543e56d2a2a7e3e00287f1bd2dfb3cd67474a1895` | 5/5 |
| B 2,305 | same | `dceb1ae1e48aed96265f236a699a549f702ef4bfd863d5904de99608df167056` | 5/5 |
| B 10,001 | same | `31f563a16fa5f8f4b9f5a681354cfecc1fcf5fbc45477d6eaf7431dfaa3d3aaf` | 5/5 |
| B 65,537 | same | `55f039408d48c0d83cb3783d9121420b17abc9e7cd883383a090f24ae67d997f` | 5/5 |
| D 4,096 | `31e53849f9167001d381237b634f60694df7d7bbeaf61fb2ef2f603bb439f0e6` | `619c106941eeacf04556919fac472c02b4150822afd188ab2b47cbde509369cf` | 5/5 |
| D 16,384 | `d6e9820215e35159d925e51b75dc063fffff69b53b0b6c06a795b45ee27185e2` | `00e546bb63cda9943718c6da7375404f27c1fcd1538efa6aa51e82b0c6df7983` | 5/5 |
| D 65,536 | `d090a412095cc6ae3d92c84187abaa3238841653afa626251a05f6dce4d9de9f` | `05ac4f6922776d2c4c7e541349d49547181eb504991cc7c4c09d423d18da8dcd` | 5/5 |
| D preflight | same | `5f07eef034c5a21fedede8ef2f970fefbcc8ea44c02fd970117dacbee5483005` | 5/5 |
| D stall | same | `eb9cda50a923a7728ad91444e45c9485a58fa7aa16953699e7140ef2d9a006eb` | 5/5 |

Peak host RSS is the maximum Darwin `ru_maxrss` through API return in the
five fresh processes per arm. It includes the fixture. A separate untimed pass
samples `MTLDevice.currentAllocatedSize` continuously, with its own device
baseline and an identical result hash. These are observed peaks, lower bounds
on transient allocations. The preflight probe opens a device for measurement
even though the solver skips it. CPU mode allocates no Metal resources.
Unified memory can overlap RSS and Metal accounting. Do not add the columns.

| Case | CPU RSS B | Metal request RSS B | Probe baseline B | Sampled Metal peak B |
|---|---|---|---|---|
| A 16,384 | 4554752 | 10715136 | 65536 | 622592 |
| A 262,144 | 8011776 | 14024704 | 65536 | 3817472 |
| A 1,048,576 | 19070976 | 25149440 | 65536 | 14041088 |
| C 16,384 | 6340608 | 11665408 | 65536 | 1261568 |
| C 262,144 | 38060032 | 31539200 | 65536 | 14024704 |
| C 1,048,576 | 138887168 | 94388224 | 65536 | 54902784 |
| B 2,305 | 6602752 | 14712832 | 65536 | 1327104 |
| B 10,001 | 21020672 | 30425088 | 65536 | 4243456 |
| B 65,537 | 137117696 | 213319680 | 65536 | 84213760 |
| D 4,096 | 5210112 | 11419648 | 65536 | 671744 |
| D 16,384 | 6979584 | 13959168 | 65536 | 1458176 |
| D 65,536 | 15171584 | 24969216 | 65536 | 4603904 |
| D preflight | 4259840 | 4259840 | 65536 | 65536 |
| D stall | 4259840 | 10518528 | 65536 | 393216 |

## Environment audit

MacBookPro18,2, Apple M1 Max, macOS 27.3.1 (26C91), 64 GiB unified memory.
All 10 physical CPUs were active. The two performance levels contain eight
Performance and two Efficiency cores. The GPU has 32 cores, a 1,024-thread
x limit, a 1,024-thread PCG pipeline limit and SIMD width 32. The module
launches one 128-lane group per PCG correction. These standalone APIs expose
one host caller without a thread-count option. The harness sets and checks
`QOS_CLASS_USER_INTERACTIVE` on that caller. macOS does not guarantee affinity.

Both blocks ran offline under `caffeinate -dims` with ordinary pages.
KiCad CLI and bundled pcbnew both reported 10.0.9. No boards, DSNs, sessions,
expansions or DRC were involved. Four environment JSON files include the
bundled Python `tools/bench.py --check-env` output. Each reported AC,
automatic mode 0, Low Power Mode off, no thermal warnings and no reported CPU
limits. Load averages below cover 1, 5 and 15 minutes.

| Item | Check | UTC | Load | Battery % | Thermal | Competitors |
|---|---|---|---|---|---|---|
| 213 | before | 19:13:37.910 | 3.71/5.99/5.98 | 80 | nominal | 0 |
| 213 | after | 19:14:10.784 | 2.68/5.49/5.8 | 80 | nominal | 0 |
| 216 | before | 19:15:57.531 | 2.14/4.4/5.33 | 80 | nominal | 0 |
| 216 | after | 19:16:43.081 | 2.14/4.08/5.16 | 80 | nominal | 0 |

Wall versus monotonic drift was 0.0241 ms for 213
and 0.4921 ms for 216. Before and after each arm
the harness checked AC, power mode and the process list (`ps -eo comm=`).
A process at 50% CPU or more triggered a second check after 350 ms. Sustained
load invalidated the block. An earlier 213 attempt stopped on a launchd spike
before the recheck was added. Two earlier 216 attempts stopped on Spotlight
activity. All three attempts were discarded. Every retained sample took
under five seconds. The 3% long-board calibration criterion does not apply.

## Reproduction

The companion archive `m1max_213_216_harness.tar.gz` ships separately from
the Git sweep. Its SHA-256 is
`45a1d073f72254940db1d0dda74df127e4bb5e4d2ebb22d420d02f12ed9a1528`.
It contains only the external driver, build script and sweep runner.
Start at the record base with both commits available locally. Set `HARNESS`
to that archive and `KICAD` to the installed KiCad application bundle.
Use a new temporary directory and an exclusive slot.

```sh
set -eu
build=$(mktemp -d)
mod=8739be2950bfc83f358ee353005a48df4da22683
mkdir "$build/srcmod"
git archive "$mod" include/kr src/gpu_bvh_solver_metal.mm \
  src/gpu_wave_tables_metal.cpp src/gpu_wave_tables_metal_impl.mm \
  tests/test_items_213_216_metal_gpu.cpp | tar -x -C "$build/srcmod"
tar -xzf "$HARNESS" -C "$build"
(cd "$build" && sh build.sh && caffeinate -dims ./tests)
export PATH="$KICAD/Contents/MacOS:$PATH" PYTHONDONTWRITEBYTECODE=1
py="$KICAD/Contents/Frameworks/Python.framework/Versions/Current/bin/python3"
for item in 213 216
do
  caffeinate -dims "$py" "$build/sweep.py" "$build/records.noindex" "$item"
done
```

The pinned standalone tests also passed with five identical GPU hashes
(`5b2c4adfc9bdc6ee806246b17f74dbfc52f4fc0554fcd4640183181c9882aace`).
The two item JSON files hold samples in round order per arm. C denotes CPU
and G requests Metal. The separate memory pass has timing disabled.
Before deployment, repeat B on a device with dedicated ray traversal and
measure complete routing on real boards before choosing a dispatch policy.
