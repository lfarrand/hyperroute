# Items 405, 546 and 217 on ub-3, 30 December 2026

Base `2829a362f608ff4308aba81e9cd347aa33ee9af8`. Linux, Intel N100,
Intel(R) Graphics (ADL-N) 8086:46d1, Mesa 26.2.4, Vulkan 1.4.354.
The host was in use. These are functional checks. CPU defaults and all
automatic selection rules are unchanged.

[results.json](results.json) records the device query, tool versions,
per-workload errors, SHA-256 values, routed boards and untested paths.
The Intel-only Vulkan instance reported subgroup size 32, shader int64,
8-bit buffer storage, one 11,996,156,928-byte heap and **no shader float64**.
Both binary64 shaders validated with the Float64 capability. Neither ran
on this GPU. Only placement dispatched compute work.

## Item 405

Each ladder had a 1 kΩ and 1 pF shunt at every node, with 800 Ω and
0.25 pF in parallel between neighbours. Current at node 1 was 0.5, 1,
1 and 0 mA over four 1 ps steps. We sampled nodes 1 and 2.

The direct Vulkan request used the exact device name without injected
limits. It returned `NoFloat64` and `Vulkan shaderFloat64 is unavailable`.
The qualification runner recorded `shaderFloat64_unsupported`. It kept
the native CPU LDLᵀ replay and separately stamped the same circuit for
the requested CPU sparse LU fallback. The independent deck used engineering units and the same stamp order.
We also interleaved the elements to measure sensitivity to addition order.

Both 14,000 and 35,000 nodes gave 0 V peak error and byte-identical
samples against their respective CPU references in five processes.
Native LDLᵀ differed from sparse LU by at most 4.337e-19 V. Interleaving
R and C stamps changed the LU result by up to 8.674e-19 V. Both are below
1e-12 V. The disabled path and the below-threshold test stayed on CPU.

## Item 546

The native Vulkan kernel returned no result and logged
`Intel(R) Graphics (ADL-N): needs float64`. The runner required that
named refusal and zero device transfers before calling the scalar
solver. A missing module, unknown support, failed dispatch or binary32
profile fails this check.

The graded 9 × 5 × 9 coupon used 16 steps, initial Ez and Hy and CPML
depths 2, 1, 2. We ran seeded, unseeded and seeded again, comparing all
six components. The 25 × 2 × 2 line had six CPML cells per end, 250 µm
cells, a feed at node 12, 50 Ω reference, 100 Ω load and 800 steps.
Both combined and separate CPML schedules were requested. The refusal
occurred before allocation, so the zero-state check covers CPU replay.

Both schedules returned zero maximum field error and zero maximum
complex S11 error across three valid bins. The unseeded run returned
zero fields. Subsequent seeded fields and traces matched the first run.
All five field and reflection hashes agreed for each schedule.

### CUDA build

CUDA 12.4.131 and GCC 13 compiled the standalone Yee kernel and the
existing cuDSS adapter as CUDA translation units for SM80, SM89 and
SM90. cuDSS 0.8.0.10 supplies the sparse device implementation. Its
adapter contains host API calls only. All three adapter objects linked
against cuDSS and CUDA, with cuBLAS 12.4.5.8. The no-device probes
returned the CUDA driver error before a solve or launch.

The Yee factory implements `detail::FieldKernel` for `detail::solve_kernel`
and `detail::port_kernel`. Use one instance per solve, passing the mesh
node count. It consumes the CPU grid's six staggered component descriptors,
zeros device storage, launches H before E and compensates the four real
transform sums. Optional first-order Mur walls pair inactive tangential E
sites with active inward sites. The combined mode updates them with the
inward E writer. Separate mode saves the old interior and updates walls
after E. CPML uses two private histories per absorbing site.

PTX contains separate `mul.rn.f64`, `add.rn.f64` and `div.rn.f64` with no
FP64 FMA contraction. SASS contains DMUL and DADD, plus DFMA in the
compiler's division refinement. No physical NVIDIA GPU was available.
CUDA field accuracy, Mur execution and cuDSS numerical results remain
untested. This standalone kernel does not register a production backend.

## Item 217

The runner uses the production place-route loop with the live Vulkan
density shader, eight starts, 120 steps, seed 1, one thread and one
routing round. It requires the exact Intel device and driver, the
`vulkan-grid-lse` variant and no fallback. Each scored start has already
passed CPU legality, pad bounds, hard-rule and pairwise courtyard checks.
The retained route must also pass native write-back and route verification.

| Board | Legal starts | Selected (zero-based) | Routed | Vias | Length (mm) | KiCad errors | Unconnected |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| reuse-target | 8/8 | 7 | 3/3 | 0 | 40.5012 | 0 | 0 |
| ecc83-pp | 8/8 | 4 | 20/20 | 0 | 285.5700 | 0 | 0 |
| dense | 8/8 | 2 | 10/10 | 2 | 44.3617 | 0 | 0 |

All five CLI runs produced identical PCB and placement report bytes for
each board. The standalone runner produced the same hashes. Default CPU
outputs matched the pinned base byte for byte. KiCad 10.0.9 checked
the CPU and Vulkan results with zone refill and error severity. The dense
fixture and U1 fence are stored verbatim in the JSON. The demo was
prepared without its original tracks, vias and pour.

## Verification

The seven qualification cases passed 5,021 assertions per build with
GCC 13.4, 14.3 and 15.2 and with Clang 21 ASan and UBSan. A second Clang
run outside ptrace enabled leak detection. LLVM covered 162/162 executable
lines in the new host source. Simulated positive and refusal cases check
the decision logic. They provide no evidence of Intel FP64 execution.

The existing GPU placer, golden session, SPICE GPU, sparse LU and FDTD
acceleration suites passed 27 cases and 1,061 assertions with GCC 15.
The full repository suite was outside this sweep. Vulkan validation
reported no errors. Network traces of the tests and CLI recorded no
external calls. The combined board harness and KiCad traces included
local Unix-domain lookups for nscd.

## Reproduction

Use the repository root, a local Catch2 3 installation, GCC 13/14/15,
Clang 21, Vulkan-Headers 1.4.354, glslc, glslangValidator, spirv-val,
CUDA 12.4, cuDSS and KiCad 10.0.9 with pcbnew. The distribution's
Vulkan-Headers 1.4.341 lacks the five-argument RAII pushConstants overload
used by the pinned placer. Point `VK_HEADERS` at the newer include directory.
Run with render access, a private writable temporary directory and
`VK_DRIVER_FILES` set to the Intel ANV ICD. Supply the installed demo as
`DEMO`. No downloads are needed at runtime.

```bash
set -eu
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
export CPLUS_INCLUDE_PATH="$VK_HEADERS"
cmake -S . -B out/build -G Ninja -DCMAKE_CXX_COMPILER=g++-15 \
  -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF \
  -DCMAKE_CXX_FLAGS="-Wall -Wextra -Werror -ffp-contract=off" \
  -DKR_GPU_PLACER=ON -DKR_SPICE_VULKAN=ON -DKR_FDTD_VULKAN=ON
cmake --build out/build --target hyperroute -j4
for shader in spice fdtd_yee placer_density; do
  glslangValidator -V experiments/native_gpu/$shader.comp -o out/$shader.spv
  spirv-val out/$shader.spv
done
python3 tools/kicad_roundtrip.py prepare "$DEMO" out/boards
python3 - <<'PY'
import json, pathlib
p = pathlib.Path("bench/sweeps/2026-12-30_ub3-intel-cuda-405-546-217")
dense = json.loads((p / "results.json").read_text())["placement"]["dense"]
for suffix, key in [("kicad_pcb", "input_text"), ("floorplan.json", "floorplan_text")]:
    pathlib.Path("out/boards/dense." + suffix).write_bytes(dense[key].encode())
PY
```

Point `CUDA` and `CUDSS` at their respective SDKs. On this newer host
`SYS` supplies CUDA-compatible glibc development headers. Use the CUDA
12.4 cuobjdump and nvdisasm on PATH.

```bash
nv=("$CUDA/bin/nvcc" -ccbin g++-13 -std=c++20 -O3 --fmad=false
    -Werror all-warnings -Xcompiler -Wall,-Wextra,-Werror,-ffp-contract=off
    -Iinclude -Isrc -I"$CUDSS/include"
    -isystem "$SYS/usr/include/x86_64-linux-gnu" -isystem "$SYS/usr/include")
for a in 80 89 90; do
  "${nv[@]}" -arch=sm_$a -x cu -c experiments/native_gpu/spice_cudss.cpp -o out/$a.spice.o
  "${nv[@]}" -arch=sm_$a -c experiments/native_gpu/fdtd_yee_cuda.cu -o out/$a.yee.o
  "${nv[@]}" -arch=compute_$a -ptx experiments/native_gpu/fdtd_yee_cuda.cu -o out/$a.ptx
  cuobjdump --dump-sass out/$a.yee.o >out/$a.sass
done
```

The standalone test links the two new C++ units to the same GCC 15
Release core and the GCC 15 runtime required by the installed Catch2.
Only define `KR_QUAL_NO_CUDA_DEVICE` on a host where the
no-device test is expected. Set `CUDART` to the CUDA static runtime archive.

```bash
for compiler in g++-13 g++-14 g++-15 clang++; do
  flags=(-O3)
  if [[ $compiler = clang++ ]]; then
    flags=(-O1 -gline-tables-only -fno-omit-frame-pointer -fsanitize=address,undefined
           -fno-sanitize-recover=all -fprofile-instr-generate -fcoverage-mapping)
  fi
  "$compiler" -std=c++20 -Wall -Wextra -Werror -ffp-contract=off "${flags[@]}" \
    -Iinclude -Iout/build/generated -DKR_QUAL_NO_CUDA_DEVICE \
    src/fdtd_spice_intel_cuda_qual.cpp tests/test_items_405_546_217_intel_cuda.cpp \
    out/80.yee.o out/build/libkr_core.a out/build/libkr_worker_io.a \
    -lvulkan -lCatch2Main -lCatch2 "$CUDART" -pthread -ldl "$(g++-15 -print-file-name=libstdc++.so)" -o "out/test-$compiler"
  LLVM_PROFILE_FILE=out/test.profraw ASAN_OPTIONS=detect_leaks=0 \
    strace -f -qq -e trace=network -e signal=none -o "out/$compiler.net" \
    "out/test-$compiler" '[intel_cuda],[intel_live]' --rng-seed 405
done
LLVM_PROFILE_FILE=out/leak.profraw out/test-clang++ '[intel_cuda],[intel_live]' --rng-seed 405
llvm-profdata merge -sparse out/test.profraw -o out/test.profdata
llvm-cov report out/test-clang++ -instr-profile=out/test.profdata src/fdtd_spice_intel_cuda_qual.cpp
```

Run the live filter in five fresh GCC 15 processes and compare the
`pex`, `fdtd` and `placement` rows. Voltage hashes cover little-endian
binary64 samples in probe order without time zero. Field hashes use
node order then Ex, Ey, Ez, Hx, Hy, Hz. Port hashes use reflection JSON.
PCB and report hashes cover complete files.

For each input, use `--pcb-in`, `--place all --place-rounds 1 --threads 1`,
`--place-report` and `--pcb-out`. Add `--floorplan out/boards/dense.floorplan.json`
only for dense. Copy the matching project beside the output under the same
stem. Compare defaults with a pinned-base build and repeat with
`--placer-gpu`. Check each distinct route with
`kicad-cli pcb drc --refill-zones --severity-error --format json -o "$DRC" "$PCB"`.
Count error-severity violations and unconnected items separately.
