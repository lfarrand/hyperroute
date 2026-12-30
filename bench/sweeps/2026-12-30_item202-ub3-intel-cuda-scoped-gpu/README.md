# Item 202 scoped GPU verification on ub-3

30 December 2026, Linux x86-64. Base `2829a362f608ff4308aba81e9cd347aa33ee9af8`.
These are functional results only. No StudyPC speed claim or default backend change.

## Results

Intel(R) Graphics (ADL-N), Vulkan driverVersion 109060100 (26.2.4).
The driver advertises subgroupSize 32 by default. The pipeline required 16 and
the shader returned 16 through its coherent mapped storage buffer. The harness
rejects software devices, other vendors, unexpected widths and CPU fallback on
every live workload.

| Workload per run | Checked | CPU comparison |
| --- | ---: | --- |
| Item 83, 2,560 vertices with 7,680 explicit edges | 2,560 scores | 512 selected in identical order |
| Item 83, 4,096 vertices with 524,288 explicit edges | 4,096 scores | 22 selected in identical order |
| Item 84, four arrays on 16 layers, 300 nets | 180,312 escape scores | All 600 balls escaped, zero verification or continuity failures |
| Item 84, 5,000 nets on 16 layers | 320,000 layer scores | Four passes of 80,000, identical final assignment |

Zero score mismatches. CPU runs at 1, 4 and 16 threads and **5/5 live Intel runs**
at 1, 4, 16, 1 and 16 threads matched byte for byte. The combined SHA-256 was
`7b14f84d8293e68aebb9d8e4fc45a56d92a7d67aac72e7e2c77a673513df1913`.
The digest includes every certified score, ordered MIS indices, chosen escape
identities and layers, the route digest, final layer vector and assignment digest.
The harness compares the actual bytes before accepting a repeat.

Both workloads are class C advice. Item 83 orders equal scores by canonical
candidate index (net, candidate, original index), handles implicit same-net
conflicts and verifies maximality on the CPU. Device rounds mark all chunks
before retiring neighbors. Chunk limits are 4,096 candidates and 65,536 incident
edges for MIS and 65,536 rows for either Item 84 scorer. The tests also exercise
saturation, distance rounding, invalid edges, corrupt advice, partial groups,
memory limits, missing adapters and a missing Vulkan driver.

| Gate | Result |
| --- | --- |
| CUDA 12.4.131, GCC 13 host | One object with SM80, SM89 and SM90, empty diagnostic log. No NVIDIA hardware execution on this host. |
| glslangValidator 16.2.0 and spirv-val | Vulkan 1.3 compute stage passed |
| GCC 13.4, 14.3 and 15.2 | Portable C++20 release checks passed |
| Clang 21.1.8 | CPU ASan + UBSan and separate TSan passed |
| LLVM line coverage, live and missing-driver runs | Intel source 99.08%, CUDA host 100% |
| strace, live process and threads | Zero network syscalls |

## Standalone reproduction

Use Bash at the repository root with a writable external build directory in
`B`, a CUDA toolkit in `CUDA`, Vulkan 1.3 development headers and render-node
access. Set `VK_DRIVER_FILES` to the Intel ICD manifest. The pinned sources below
are the link dependencies for the standalone harness with unused sections removed.

```bash
set -eu
mkdir -p "$B/core"
export TMPDIR="$B" TMP="$B" TEMP="$B" XDG_CACHE_HOME="$B/cache"
export MESA_SHADER_CACHE_DISABLE=true
common=(-std=c++20 -pthread -ffp-contract=off -Iinclude -O3 -Wall -Wextra -Werror)
core=(gpu_mis gpu_bga_escape geometry exact_geometry obstacles board verify via_spans
      input_sha256 dru_rules hole_spacing_scope clearance_metrics sexpr existing
      sense_tap kicad_pcb placement_io length_match)
for src in "${core[@]}"; do
    "${CXX:-g++-13}" "${common[@]}" -ffunction-sections -fdata-sections \
        -c "src/$src.cpp" -o "$B/core/$src.o"
done
host=(src/gpu_scoped_intel_vulkan.cpp src/gpu_scoped_cuda_host.cpp
      tests/test_item202_intel_cuda_scoped_gpu.cpp "$B"/core/*.o -Wl,--gc-sections)
"${CXX:-g++-13}" "${common[@]}" "${host[@]}" -o "$B/cpu"
"$B/cpu" --cpu
```

Repeat with each compiler and a fresh object directory. For CPU sanitizers use
Clang with `-O1 -fsanitize=address,undefined` or `-O1 -fsanitize=thread` on all
objects and the link. On ub-3, CUDA 12.4 needs compatible libc headers because
the system math declarations conflict with that toolkit. We extracted the local
glibc 2.36 development package into `$B/sys`. Omit the two `-isystem` arguments
on a compatible host.

```bash
sed -n '/^\/\/ BEGIN scoped.comp$/,/^\/\/ END scoped.comp$/p' \
    src/gpu_scoped_intel_vulkan.cpp > "$B/scoped.comp"
glslangValidator --target-env vulkan1.3 "$B/scoped.comp" -o "$B/scoped.spv"
spirv-val --target-env vulkan1.3 "$B/scoped.spv"
glslangValidator --target-env vulkan1.3 "$B/scoped.comp" --vn scoped_spv -o "$B/scoped_spv.hpp"
"$CUDA/bin/nvcc" -ccbin g++-13 -std=c++17 -Iinclude -O3 \
    -isystem "$B/sys/usr/include/x86_64-linux-gnu" -isystem "$B/sys/usr/include" \
    -gencode arch=compute_80,code=sm_80 -gencode arch=compute_89,code=sm_89 \
    -gencode arch=compute_90,code=sm_90 -Xcompiler -Wall,-Wextra,-Werror \
    -c src/gpu_scoped_cuda_kernels.cu -o "$B/device.o" > "$B/nv.log" 2>&1
test ! -s "$B/nv.log"
clang++ "${common[@]}" -iquote "$B" -DKR_SCOPED_VULKAN -DKR_SCOPED_CUDA \
    "${host[@]}" "$B/device.o" -lvulkan -L"$CUDA/lib" -Wl,-rpath,"$CUDA/lib" -lcudart -o "$B/live"
strace -f -qq -e trace=network -o "$B/live.net" "$B/live" --intel
test ! -s "$B/live.net"
```

For coverage add `-O1 -fprofile-instr-generate -fcoverage-mapping` to the Clang
command, then run the following with that binary.

```bash
LLVM_PROFILE_FILE="$B/live.profraw" "$B/live" --intel
VK_DRIVER_FILES="$B/absent.json" LLVM_PROFILE_FILE="$B/failure.profraw" "$B/live" --no-vulkan
llvm-profdata merge -sparse "$B/live.profraw" "$B/failure.profraw" -o "$B/run.profdata"
llvm-cov report "$B/live" -instr-profile="$B/run.profdata" src/gpu_scoped_{intel_vulkan,cuda_host}.cpp
```

## Steward integration

Keep the CPU default. Compile the two host units together. Generate the shader
header only for `KR_SCOPED_VULKAN`. Enable `KR_SCOPED_CUDA` only with the CUDA
object and runtime. Run `--cuda` on matching hardware before qualifying that
variant. No build or CLI registration is included here.

For `--gpu-mis`, pass `kr::scoped_gpu::select` the graph and parallel metrics,
retain the returned report and use the existing CPU clearance commit gate.
For `--gpu-escape-macros`, forward both `advisory_scorer` callbacks to the
corresponding `kr::scoped_gpu::score` overload with the solver weights. Preserve
the existing CPU geometric, connectivity and live capacity checks. Record
`Report::used`, `refusal`, device properties and verification counters. A refusal
returns the complete CPU result. The default memory limit is 256 MiB per job.
