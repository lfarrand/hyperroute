# Item 546. Arm64 NEON and Metal field updates on the M5 Max

29 December 2026. The base was `2aabd609fec1310cdcc5c96ef9829025c93110ea`.
The implementation was `616a28da27ba2b45e08935b4bfa4664237357d95`.
The Mac was **in use**. These runs check accuracy, memory and repeatability.
The scalar solver stays the default. No workload qualifies for automatic selection.

## Results

The [record](results.json) gives 48 profiles. Each profile ran twice. All
columns except the diagnostic times matched across the two runs. Each row
uses the scalar result on the same Mac, grid and step count as its reference.
The table gives the largest errors and storage counts for each backend.

| Backend | Field error | Energy error (J) | Power error (W) | Complex S11 error | Host bytes | Device bytes |
|---|---:|---:|---:|---:|---:|---:|
| Scalar | 0 | 0 | 0 | 0 | 6,331,752 | 0 |
| Arm64 NEON | 0 | 0 | 3.38813e-21 | 8.29036e-16 | 13,557,016 | 0 |
| Metal | 0 | 0 | 3.38813e-21 | 8.29036e-16 | 14,585,536 | 6,320,472 |

- Compare all six field components at each node, the probe traces, energy,
  step count and stop conditions. The synthetic coupon, dense copper region
  and large grid have 9 x 5 x 9, 25 x 13 x 9 and 129 x 65 x 9 nodes.
  Use 16 steps, graded cells and absorber depths of 2, 1 and 2 cells.
  Run separate and combined absorber passes with compact and expanded tables.
  The large grid used 2,070,384 NEON pairs across the 16 steps.
- Use a 25 x 2 x 2 parallel plate line with a 50 ohm reference and a 100 ohm
  load for 800 steps. All three bins at 64, 80 and 96 GHz were valid.
  The maximum magnitude of the complex S11 difference was below 0.001.
  Power error includes both incident and accepted power. The vector and GPU
  paths compensate the voltage and current sums. The scalar path adds the
  phase products directly. No physical verdict changed.
- Repeat a seeded run after a zero input on widths 9, 25 and 65. Check zero
  fields, then exact field bytes and traces on the repeat. Repeat the gap
  with a 100 ohm load after a 75 ohm load. Check 23 truncated steps, 800 steps
  at the wider band and 32,000 steps at the original band. The CPU and Metal
  compensated transforms also agreed exactly for 17 bins across two strips.
- Metal uses 64-bit integer operations to round binary64 results. The device
  reports no native double arithmetic. The GPU arithmetic test compared
  1,048,576 input pairs for addition, multiplication and division by a
  positive spacing. It includes subnormal inputs and cancellation. All
  results matched bit for bit except that the test compares NaNs by class.
- All three normalized golden session hashes matched. A local check also
  routed the three golden boards before the field tests and after each
  backend ran a dense region and a gap. It compared the full session strings
  from `write_ses`, including the version. All nine comparisons matched.
  The JSON includes the byte counts and hashes from that extra check.

## Limits and refusals

The M5 Max reported a maximum buffer length of 86,586,540,032 bytes.
The kernel requires shared memory, 64-bit integers and 64 lanes per group.
It limits the number of spans and the number of field, history and transform
words to 4,294,967,295 each. The byte caps and available memory can impose
lower limits. The largest measured buffer held 6,320,472 bytes. The compact
table reduced this to 5,572,472 bytes with 71 entries for 8,571 spans.

The host peak includes the shared allocation. Do not add the two peaks.
The profile counts the fields, permittivity, absorber history, spans,
coefficients and transform storage. It excludes the mesh, axes, output
histories, port circuit and driver allocations. Upload and download counts
measure logical host accesses to the shared buffer.

The tests accepted the measured host and device limits and refused each cap
one byte lower. They checked the requested device name and the build with
Metal off. Each refusal returned no result and gave a reason. The tests did
not force a physical GPU failure or exhaust system memory.

## Reproduce the checks

Use an Arm64 Mac with an Apple GPU. This run used an 18-core M5 Max with
128 GiB of memory, macOS 27.3 (26C62), Apple Clang 21 and CMake 4.5.2.
The scalar reference used one worker.

```sh
cmake -S . -B build/metal -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON \
  -DCMAKE_CXX_FLAGS="-Wall -Wextra -Werror" -DKR_FDTD_METAL=ON
cmake --build build/metal --target kr_tests
build/metal/tests/kr_tests '[fdtd_accel],[fdtd_cpu],[fdtd_port],[golden]'
build/metal/tests/kr_tests '[fdtd_metal],[fdtd_metal_long]'
build/metal/tests/kr_tests '[fdtd_record_cpu],[fdtd_record_metal]'
```

Repeat the last command for the second profile. The final column of each
tab-separated FDTD row gives the vector pair count. In the JSON, null means
the metric does not apply. For the default build, omit `-DKR_FDTD_METAL=ON`,
use a separate build directory and run the first test command.

Both Release builds passed the 23 requested cases and 54 related field
cases with warnings as errors. The Metal build also passed five device
cases and both record cases. LLVM 21 covered 129 of 131 changed executable
production lines on the host and 137 of 140 changed test lines. The two
uncovered production lines handle an absent Apple GPU and command failure.
The count uses the changed lines in the LLVM coverage export at -O1.
LLVM does not instrument the runtime Metal shader. Its tests ran on the GPU.

The JSON lists all 29 excluded routing boards. No exclusive timing block,
board-level DRC sweep or item 515 speed test ran. The diagnostic seconds
do not support a speed claim. CUDA, Level Zero and other Apple GPUs still
need separate tests. See the [earlier record](../2026-12-28_item546-fdtd-kernels/README.md)
for the x86, Vulkan and HIP checks.
