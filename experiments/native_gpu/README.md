# Native GPU engines for HyperRoute

Configure HyperRoute with `KR_NATIVE_GPU=ON` to build the experimental C++ router. It loads a native GPU module beside its executable. The router, device dispatch, buffer management and kernels run without Python or Vulkan. The AMD engine uses HIP compiled by ROCm's AMD Clang. The Apple engine uses Metal through Objective-C++. The NVIDIA engine compiles the same kernel source with nvcc. The Intel engine submits a SPIR-V compute kernel through the oneAPI Level Zero driver.

## Build and run

On an Apple Silicon Mac with the command line developer tools installed, run:

```sh
cmake -S . -B ../hr-native -DCMAKE_BUILD_TYPE=Release -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=metal
cmake --build ../hr-native --config Release --parallel
../hr-native/hr_gpu_check metal
../hr-native/hyperroute --input board.dsn --output board.ses --threads 1
```

On StudyPC, use an x64 Visual Studio developer shell with Ninja on PATH. The installed TheRock distribution is under `C:\TheRock\build`, and the RX 9070 XT target is `gfx1201`. These commands select the host Clang used in the screen. AMD Clang from TheRock compiles the HIP module.

```powershell
$env:Path = "C:\TheRock\build\bin;" + $env:Path
cmake -S . -B ..\hr-native -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip -DKR_ROCM_ROOT=C:/TheRock/build -DKR_HIP_ARCHITECTURES=gfx1201 "-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe"
cmake --build ..\hr-native --parallel
..\hr-native\hr_gpu_check.exe hip
..\hr-native\hyperroute.exe --input board.dsn --output board.ses --threads 1
```

`KR_GPU_ENGINES` defaults to `auto` and builds available SDKs. To require particular modules, quote a semicolon-separated list such as `"-DKR_GPU_ENGINES=hip;cuda;level-zero"`. Set `KR_HIP_ARCHITECTURES` to the target AMD architectures when packaging away from the target machine. Its default is `native`. CUDA uses CMake's `CMAKE_CUDA_ARCHITECTURES`. Level Zero needs its loader and headers plus the Khronos `spirv-as` assembler at build time. GPU drivers and vendor runtimes are required on the machine that runs the module. The HIP binary uses the AMD runtime supplied with the matching ROCm or TheRock installation. [TheRock](https://github.com/ROCm/TheRock)

The default runtime selection probes the installed modules and prefers a discrete GPU. Between equally preferred devices from different vendors the probe order is Metal, HIP, CUDA, Level Zero. Set `HR_GPU_ENGINE` to `hip`, `metal`, `cuda`, `level-zero` or `cpu` to force one path. Explicit selection reports a missing driver or device. Automatic selection uses the CPU when no module can open a GPU and reverts to the CPU after a device submission or polling failure. The router prints the selected device, submitted batches and GPU prices consumed. Set `HR_GPU_VERIFY=1` to compare every consumed price against the live CPU calculation.

## What executes on the device

Each lane prices a single destination from its frozen history and congestion count. A batch contains 256–65,536 cells in a complete bounded search window. The first routing worker submits whole rows, then continues A*. It checks completion every 64 eligible expansions, applies ready prices by direct indexing, and uses CPU prices while a batch is pending. A new window can only consume its own completed work. The device never changes the heap, route budgets or copper legality. GPU arithmetic keeps the scalar binary32 operation order.

The Metal engine keeps two shared buffers and its compute pipeline. HIP and CUDA retain pinned host memory, device memory, a nonblocking stream and a completion event. Level Zero retains its allocations, module, kernel, command queue, command list and fence. The 65,536-cell payload uses 512 KiB input and 256 KiB output. A discrete GPU has a host staging copy as well. The common interface makes one call per submission or poll, outside the per-edge price lookup.

`hr_gpu_check <engine>` checks six dispatches on actual hardware, including partial workgroups and reuse after a full-capacity batch. `bench.py` is an external measurement harness. It runs three interleaved CPU/device pairs on selected archived DSNs, verifies the complete sessions and expansion counts, and includes process launch and device initialization in its times. Use the normal HyperRoute CLI in applications.

From the repository root, run the three-board screen on an exported input directory containing `input-manifest.json` and `ab/dsns`. Each invocation uses one router process at a time. Add `--resume` after an interruption to recheck completed reports and sessions and continue the same run.

```powershell
python experiments/native_gpu/bench.py ..\hr-native\hyperroute.exe .\inputs .\hip-results hip ecc83-pp StickHub video
```

The 3× identical-video release decision remains open. The native build is an experiment on this branch.

The experimental HIP mapped-memory mode sets `HR_GPU_HIP_MAPPED=1`. The kernel accesses coherent pinned host buffers through their device addresses. A system-scope completion event makes the output available to the CPU. On a discrete card each GPU memory access still crosses the host interconnect. Use `--compare-hip-memory` with the HIP benchmark command to rotate scalar CPU, staged HIP and mapped HIP within each round.

For phase profiling, configure a separate build directory with `-DKR_NATIVE_GPU_PROFILE=ON` alongside `-DKR_NATIVE_GPU=ON`. The router writes per-phase host times for device initialization, window packing, submission and completion checks, plus cells offered, polls and consumed prices. The HIP module records stream-event intervals around the upload, kernel and download on every 32nd submission starting with the first. The Metal module samples completed command-buffer GPU duration at the same interval. Host and device intervals can overlap. Use the ordinary Release build for wall-time comparisons.

`-DKR_NATIVE_GPU_FAST_REFILL=ON` tests two-key radix buckets and grouped bucket-membership writes on the CPU that drives A*. Both the original and experimental priority queues use the same ordering. [Native whole-route results and profiles](../../bench/profiles/2026-11-25_item19-gpu/native-engines/README.md)

Set `HR_GPU_DEFER_INIT=1` to test delaying the native runtime until worker zero has completed ten million fine A* expansions and reaches a window eligible for pricing. A shorter route can finish entirely on the CPU without opening a device. The threshold uses completed work and is experimental. With an explicit vendor selection, initialization errors surface when the first qualifying window needs the engine. Use `--compare-deferred` with the benchmark command to rotate CPU, eager GPU and deferred GPU. Its journal records whether the device opened in each trial.

To compare a change to the host search loop, add `--compare-router <second-executable>` to the benchmark command. Both executables must have the same native module beside them. Each board runs on the CPU and the selected GPU with both executables, in rotated order. The journal identifies the second executable's rows with the `candidate-` prefix. Resume checks both executables and the shared module against the original hashes.
