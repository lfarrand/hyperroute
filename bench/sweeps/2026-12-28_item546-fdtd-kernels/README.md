# Item 546. CPU and AMD field kernels

28 to 29 December 2026. Base `0f631677adbfebdc20fe8ff72b2fc108ed96bef1`.
Both hosts were **in use**. These tests check accuracy, memory limits and repeatability.
They do not qualify a workload for automatic selection. The scalar solver stays the default.

## Results

Each entry is the largest error or byte count across both absorber modes and both
coefficient layouts. [results.json](results.json) gives the 160 individual measurements.
The reference for each run was the scalar binary64 solver on the same host.

| Host | Kernel and device | Maximum complex S11 error | Peak host bytes | Peak device bytes | Device buffer limit in bytes |
|---|---|---:|---:|---:|---:|
| Both | Scalar CPU | 0 | 6,331,752 | 0 | n/a |
| StudyPC | AVX2 | 1.104e-15 | 13,557,016 | 0 | n/a |
| StudyPC | Vulkan RX 9070 XT | 1.104e-15 | 14,516,968 | 6,251,904 | 4,294,967,295 |
| StudyPC | HIP RX 9070 XT | 1.104e-15 | 13,557,016 | 6,320,472 | 17,095,983,104 |
| ub-5 | AVX2 | 1.167e-15 | 13,557,016 | 0 | n/a |
| ub-5 | Vulkan RX 7900 XTX | 1.150e-15 | 14,516,968 | 6,251,904 | 4,294,967,295 |
| ub-5 | HIP RX 7900 XTX | 1.167e-15 | 13,557,016 | 6,320,472 | 25,753,026,560 |
| ub-5 | Vulkan 780M | 1.150e-15 | 14,516,968 | 6,251,904 | 4,294,967,295 |
| ub-5 | HIP 780M | 1.167e-15 | 19,877,488 | 6,320,472 | 14,331,297,792 |

The largest absolute field difference was 1.388e-16 on Linux Vulkan.
The largest energy difference was 1.176e-38 J. The largest incident or accepted
power difference was 1.525e-20 W. No stop, completion, convergence or bin verdict
changed. The limit is the magnitude of the **complex difference**, at most 0.001
on each valid bin. A missing result, no valid bins, a non-finite value, a changed
physical verdict or different session bytes prevents acceptance.

## Experiments

- The 9 x 5 x 9 coupon, 25 x 13 x 9 dense copper pattern and 129 x 65 x 9 grid
  use graded cells, initial electric and magnetic fields, and CPML depths 2, 1, 2.
  The dense region is synthetic. Each run uses 16 steps. Compare all six field
  components at every node and the energy samples with the scalar solution.
- The 25 x 2 x 2 parallel plate line has 250 micrometre cells and six CPML cells
  at each end. The feed is at node 12. Run 800 steps with a 50 ohm reference
  and a 100 ohm load. All three bins at 64, 80 and 96 GHz were valid.
  The port forms phase products on the host. The kernel accumulates the four
  real and imaginary voltage and current sums with compensation on its device.
- Repeat the seeded field after an unseeded solve. Test odd widths 9, 25 and 65.
  Check zero fields in the unseeded solve and compare the seeded field bytes and
  traces with the first run. Repeat a 100 ohm gap after a 75 ohm gap and check
  the complex phasors, S11, bin states and energies exactly. The gap tests include
  a 32,000-step CPU sum, 800-step GPU sums and 23-step truncated runs.
- CPU planes use four AVX2 lanes on eligible interiors, SSE2 pairs and scalar
  tails. A compact table searches the last 32 entries for identical coefficients.
  The large grid used 71 entries for 8,571 spans. HIP device storage fell from
  6,320,472 to 5,572,472 bytes. Vulkan expands the table to 14 words per span
  for its existing shader. Its device allocation stays the same.
- The three golden session hashes matched. An additional Linux test wrote the
  crossing, four-layer SMD and reverse-conflict sessions in memory before the
  field tests and again after each backend. It compared the full strings,
  including the version. All 18 comparisons matched (1,756, 3,016 and 551 bytes).
  Each pass ran CPU planes, HIP and Vulkan. The second pass exchanged the two GPUs.

## Limits and refusals

The profile counts fields, permittivity, CPML, spans, coefficients, staging and
kernel transform storage. It excludes the input mesh, axes, output histories,
port circuit and driver allocations. Host and device counts overlap for shared
memory. Do not add them. HIP reports total global memory as its upper bound.
Vulkan reports the storage buffer range. Addressing, allocation size, heap
capacity and free memory can lower both limits. The tests accept the measured
peak and refuse a limit one byte lower for each accelerated field case.

Each GPU needs binary64 and 64 lanes. Vulkan also needs a compute queue and
coherent host-visible storage. The 780M reports multiple Vulkan heaps on one
integrated device. Charge shared storage to the host budget. The other two
GPUs are discrete. The device names, numeric driver versions, individual
refusals and transfer counts are in the JSON. Mapped Vulkan bytes count logical
host accesses. HIP copies only the changed field components and transform terms.
Setup includes initial buffer preparation. Scalar profiles report only total
time. The diagnostic times include competing work and support no speed claim.

Windows HIP first selected the integrated gfx1036 device. It refused the
gfx1201 binary with `invalid kernel file`. The RX 9070 XT passed after explicit
selection. Catch2 reported a changed SEH exception filter at HIP shutdown and
restored it. The process returned zero. Investigate the filter before deployment.
Tests also forced a missing device, unavailable engines and insufficient memory.
No refusal substituted the CPU.

## Reproduction and scope

Use the tests in `tests/test_fdtd_accel.cpp`. Run `[fdtd_accel]` and the hidden
`[fdtd_record_cpu]`. For each GPU run `[fdtd_vulkan],[fdtd_record_vulkan]` or
`[fdtd_hip],[fdtd_record_hip]`. Each record test prints tab-separated rows.
The JSON gives the column order and uses null for an inapplicable metric.

- StudyPC used MSVC 19.52 with `/W4 /WX /fp:strict /O2 /arch:AVX2` for the field
  object. Build Vulkan with `KR_FDTD_VULKAN=ON`. The Windows shader passed
  SPIR-V validation. Both hosts used this shader. The Vulkan driver was AMD
  26.30.02 (LLPC), version 2.0.422. The HIP driver reported 71726434.
  Select the RX 9070 XT with `HIP_VISIBLE_DEVICES=1` after checking device order.
- On ub-5 use GCC 15.2 with `-O3 -Werror -ffp-contract=off`. Set
  `KR_FDTD_TEST_DEVICE` to the exact device name in the JSON for each run.
  Vulkan used Mesa RADV 26.2.4-1ubuntu1~26.04.1. HIP reported 70152801.
- HIP is an opt-in experiment. Compile only `src/fdtd_accel.cpp` as HIP C++20
  with `-DKR_FDTD_HIP -ffp-contract=off`. Use AMD Clang 24 with
  `--offload-arch=gfx1201` on Windows and HIP Clang 21 with both
  `--offload-arch=gfx1100` and `--offload-arch=gfx1103` on Linux. Link this
  object in place of the ordinary field object with the HIP runtime and the
  compiler builtins. No default CMake target enables HIP.
- GCC passed 301 assertions under `[fdtd_accel],[fdtd],[golden]`. There is no
  standalone `[fdtd]` tag. The additional `[fdtd_cpu],[fdtd_port]` run passed
  862 assertions. Clang-tidy 18 passed the project checks with warnings as errors
  using GCC 14 headers. LLVM 21 covered 183 of 185 changed executable lines in
  the implementation and header. The two uncovered lines refuse insufficient
  HIP lane capacity and a shared-memory budget overflow.

Apple Metal, NVIDIA CUDA and Intel Level Zero remain untested. All 29 routing
boards are listed as exclusions in the JSON. No exclusive timing block, M5 Max
comparison, board-level route or DRC sweep, or item 515 speed test ran. Keep
automatic selection off until the required interleaved workloads qualify.
