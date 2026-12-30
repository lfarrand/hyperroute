# Decision 45 · Intel Vulkan and CUDA · Items 212, 213 and 216

**Linux ub-3 Intel ADL-N — no StudyPC speed claim**

This standalone experiment used an Intel N100 with Intel(R) Graphics (ADL-N),
Mesa 26.2.4 and Ubuntu 26.04.1. The runner requires an Intel integrated device
and checks its name and features. The live device reported `shaderInt64=true`
and `shaderFloat64=false`. The SPIR-V module declares only Shader and Int64.
The CUDA evidence covers compilation only. Physical NVIDIA execution remains
untested on ub-3.

The base is `2829a362f608ff4308aba81e9cd347aa33ee9af8`. The six additions
leave router selection and builds unchanged. These synthetic fixtures exercise
the packed kernel interfaces. Board-corpus timing, router session parity and
StudyPC gates remain outside this measurement.

## Results per round

| Item | Input | Result |
| --- | --- | --- |
| 212 | 1,062,018 grid positions, including 12 layers of 304 × 288 | Zero differences for each of static occupancy, zone membership, canonical islands and squared EDT |
| 213 A and C | 65 × 49 × 4, two goals, directed track and via costs | All 12,740 occupancies, blockers and distances equal the CPU tables. Zero inadmissible distances. Three selective reads returned exactly 1,168 cells together |
| 216 B | 1,024 segments × 1,024 obstacles | 13,761 candidates contained all 8,438 exact violations. At 10,000 nm clearance, 9,999 nm violated, 10,000 and 10,001 nm passed |
| 216 D | 1,024-row grounded strip | Structured `shaderFloat64_unsupported`, zero solver dispatches. CPU FP64 Jacobi gave independently recomputed relative L2 residual 6.994011253516655e-15, below 1e-12 |

All five measured rounds matched the warm-up SHA-256 for each of the five
outputs. [results.json](results.json) gives the digests and unrounded times.
The test uses little-endian vector bytes on this host. For 212 it hashes
the concatenated per-layer hex digests of occupancy, zone, IDs, sizes, count,
main island and EDT. The other hashes cover occupancy with blocker, distance,
the full candidate mask and the CPU double solution. Each round starts with a
different poison word across the entire reused 32 MiB coherent allocation.

### Method and limitations

- **212.** The caller supplies exact units relative to the first cell centre,
  as in the packed path of `exact_raster.cpp`. At pitch 125 µm the test boxes
  give first centre (0, 0) under `make_raster_grid`. Each dense layer has over
  35,000 occupied cells. Tests include edge pads, thin slivers, holes, a
  closed rectangle, half-open rings, zero clearance, diagonal ties, wide
  products and no seeds. The shader compares squared determinants using
  two 64-bit limbs, links four-neighbour roots downward, ranks roots in row
  order and computes a separable squared EDT. Host code counts the compact
  IDs and chooses the first largest island. The 8,192-cell axis bound keeps
  finite EDT values within 32 bits. Empty results widen to UINT64_MAX.
  The CPU oracle calls `raster::mask`, `raster::islands` (the plane planner's
  flood fill) and `raster::edt` with Metal disabled.
- **213.** The caller freezes counts, static ownership, disk spans and the
  exact rim-conflict union from the representative nets. The GPU computes
  clipped disk maxima, applies the centre/rim rule and merges blockers.
  The test supplies synthetic rim bits and legal forward CSR edges with
  integer costs, including asymmetric layer transitions. Reverse relaxation
  runs to a fixed point in batches of eight with a host-visible change flag.
  The cost bound reserves UINT32_MAX for disconnected cells. Independent
  reverse Dijkstra checks every entry, including a disconnected vertex.
  A second invocation copies only the requested ranges from mapped tables.
  Geometry policy, own-net corrections and edge construction remain upstream.
- **216.** A two-level compute filter tests the squared lower bound between
  axis-aligned boxes, first for groups of 16 obstacles, then individual leaves.
  It uses no ray-query extension. The exact CPU test uses `exact::contact` and
  `exact::crossing` on retained pairs and compares against exhaustive testing.
  The CPU solver checks its residual every iteration, targets 1e-14 and
  rejects nonconvergence. The test also checks the known linear solution.

## Interleaved wall times in milliseconds

GCC 13, one warm-up, then five CPU/GPU rounds in column order. Timings include
packing, dispatch, synchronization, requested full readback and output assembly.
They exclude pipeline setup, fixture generation, poisoning, hashes and the
separate dirty-read test. Class B includes exact CPU confirmation on the Vulkan
path. Class D has only a CPU fallback time. Wave construction was slower on
Vulkan here. No end-to-end routing speed follows from these measurements.

| Round | 212 CPU | 212 Vulkan | 213 CPU | 213 Vulkan | B CPU | B Vulkan + CPU | D CPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1029.371 | 400.203 | 4.290 | 22.381 | 230.714 | 12.755 | 0.263 |
| 2 | 1032.323 | 369.691 | 4.477 | 22.762 | 230.754 | 10.348 | 0.309 |
| 3 | 1029.912 | 245.661 | 4.291 | 10.333 | 223.042 | 8.981 | 0.287 |
| 4 | 1031.962 | 283.803 | 4.121 | 17.097 | 226.944 | 10.232 | 0.326 |
| 5 | 1034.731 | 374.023 | 4.140 | 22.580 | 228.867 | 9.541 | 0.287 |
| Median | 1031.962 | 369.691 | 4.290 | 22.381 | 228.867 | 10.232 | 0.287 |

## Reproduction from repository root

Use Bash, a Vulkan SDK with Vulkan-Hpp and Khronos validation, an Intel render
node accessible to the invoking process, glslang and SPIRV-Tools. On ub-3 the
runner used the render group for the test process and selected the Intel ICD.
The shared source is GLSL after prepending its version directive. CUDA selects
the device entry points with `__CUDACC__`.

```bash
set -eu
mkdir -p out
src=experiments/native_gpu/raster_waves_bvh_cuda.cu
(echo '#version 450'; cat "$src") > out/kernel.comp
glslangValidator -V out/kernel.comp -o out/kernel.spv
spirv-val out/kernel.spv
spirv-dis out/kernel.spv | grep OpCapability

base=(src/{input_sha256,geometry,exact_geometry,exact_raster,power_planes}.cpp
      tests/test_items_212_213_216_intel_cuda.cpp)
impl=src/gpu_intel_cuda_212_213_216.cpp
flags=(-std=c++20 -Iinclude -Isrc -Wall -Wextra -Werror -ffp-contract=off
       -ffunction-sections -fdata-sections)
for cc in g++-13 g++-14 g++-15; do
  "$cc" "${flags[@]}" -O3 "${base[@]}" "$impl" -Wl,--gc-sections -lvulkan -o "out/$cc-check"
  "out/$cc-check" out/kernel.spv
done
runner=out/g++-13-check
"$runner" out/kernel.spv --timings
VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=1 "$runner" out/kernel.spv
strace -f -qq -e trace=network -o out/network.log "$runner" out/kernel.spv
test ! -s out/network.log

clang++ "${flags[@]}" -O1 -gline-tables-only -fsanitize=address,undefined -fno-sanitize-recover=all \
  "${base[@]}" "$impl" -Wl,--gc-sections -lvulkan -o out/sanitized
out/sanitized out/kernel.spv
clang++ "${flags[@]}" -O0 -fprofile-instr-generate -fcoverage-mapping -c "$impl" -o out/cov.o
clang++ "${flags[@]}" -O3 -fprofile-instr-generate "${base[@]}" out/cov.o -Wl,--gc-sections -lvulkan -o out/covered
LLVM_PROFILE_FILE=out/report.raw out/covered out/kernel.spv
llvm-profdata merge -sparse out/report.raw -o out/report.prof
llvm-cov report out/covered -instr-profile=out/report.prof "$impl"
```

GCC 13.4, 14.3 and 15.2 passed with warnings as errors. Clang 21.1.8
ASan/UBSan passed. LLVM line coverage on the implementation was 286/287
(99.65%). glslang 16.2.0, spirv-val and Vulkan synchronization validation
passed. The full traced run made zero network syscalls.

CUDA 12.4.131 used GCC 13 with a compatible glibc 2.36 development header
tree to avoid newer host math declarations. Set `SYS_INCLUDE` to that tree's
include directory, with nvcc on PATH. All three cubins and host objects built
with zero diagnostics. The cubins contain both `raster_waves_bvh` and
`jacobi_fp64`.

```bash
for sm in 80 89 90; do
  args=(-ccbin g++-13 -std=c++17 -O3 --fmad=false -arch=sm_$sm
        -isystem "$SYS_INCLUDE/x86_64-linux-gnu" -isystem "$SYS_INCLUDE")
  nvcc "${args[@]}" -cubin "$src" -o "out/$sm.cubin"
  nvcc "${args[@]}" -Xcompiler -Wall,-Wextra,-Werror -c "$src" -o "out/$sm.o"
done
```
