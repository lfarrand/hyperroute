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

In WSL, use a ROCm build that contains `librocdxg.so`. The nightly 10.4.0a20261222 passed on the RX 9070 XT. Set `ROCM` to its folder:

```sh
export LD_LIBRARY_PATH="$ROCM/lib:/usr/lib/wsl/lib"
cmake -S . -B ../hr-native -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=hip -DKR_ROCM_ROOT="$ROCM" -DKR_HIP_ARCHITECTURES=gfx1201
cmake --build ../hr-native --parallel 6
../hr-native/hr_gpu_check hip
```

`KR_GPU_ENGINES` defaults to `auto` and builds available SDKs. To require particular modules, quote a semicolon-separated list such as `"-DKR_GPU_ENGINES=hip;cuda;level-zero"`. Set `KR_HIP_ARCHITECTURES` to the target AMD architectures when packaging away from the target machine. Its default is `native`. CUDA uses CMake's `CMAKE_CUDA_ARCHITECTURES`. Level Zero needs its loader and headers plus the Khronos `spirv-as` assembler at build time. GPU drivers and vendor runtimes are required on the machine that runs the module. The HIP binary uses the AMD runtime supplied with the matching ROCm or TheRock installation. [TheRock](https://github.com/ROCm/TheRock)

The default runtime selection probes the installed modules and prefers a discrete GPU. Between equally preferred devices from different vendors the probe order is Metal, HIP, CUDA, Level Zero. Set `HR_GPU_ENGINE` to `hip`, `metal`, `cuda`, `level-zero` or `cpu` to force one path. Explicit selection reports a missing driver or device. Automatic selection uses the CPU when no module can open a GPU and reverts to the CPU after a device submission or polling failure. The router prints the selected device, the variant, submitted batches and GPU prices consumed. Set `HR_GPU_VERIFY=1` to compare every consumed price against the live CPU calculation.

## Capability probe and variant selection

Plan item 210 adds this step. Each module reads the flags of its device before it allocates memory on it.
`include/kr/gpu_device.hpp` defines the flags. A flag is yes, no or unknown.
Unknown never permits a variant, and the report writes it as `null`.

| Flag | Metal | HIP | CUDA | Level Zero |
|---|---|---|---|---|
| `unified_memory` | `hasUnifiedMemory` | `integrated` | `integrated` | integrated device |
| `max_buffer_bytes` | `maxBufferLength` | device memory | device memory | `maxMemAllocSize` |
| `ray_traversal` | family Apple9 or later | name of the architecture | unknown | ray query extension, or unknown |
| `int64` | yes | yes | yes | yes |
| `atomics64` | no | `hasGlobalInt64Atomics` | yes | module flag |
| `float64` | no | `hasDoubles` | yes | module flag |
| `conservative_raster` | unknown | unknown | unknown | unknown |
| `watchdog` | unknown | `kernelExecTimeoutEnabled` | `cudaDevAttrKernelExecTimeout` | unknown |

`atomics64` needs a 64-bit atomic add and compare-exchange. The Metal compiler of macOS 27.3 accepts only a 64-bit atomic minimum and maximum, so the Metal flag is no.
HIP and CUDA give no limit for one buffer, so the flag holds the size of the device memory.
On Windows, `watchdog_limit_ms` is 2,000. This is the Windows default. The module does not read the registry.
In WSL, HIP reports no watchdog, but Windows has one. The flag is then unknown.

`src/gpu_capability.cpp` has the table of workloads. Each workload has a result class:

- **A:** exact. The router uses the result directly.
- **B:** a filter. It must hold each true answer, and the CPU does the exact test.
- **C:** advice. The CPU decides.
- **D:** numbers for a report only.

Only `cell_prices` (class A) has variants: `metal-shared`, `hip-staged`, `hip-mapped`, `cuda-staged` and `level-zero-staged`.
The other three workloads have a class but no variant yet.

The host tries each variant that the flags permit:

1. The class test compares six batches with the CPU. Each bit must be the same.
2. The calibration measures three full batches and keeps the shortest time.
3. The host selects the fastest variant that passed. Equal times keep the order of the table.

A process does this one time for each device. All its routers then use the same variant.
The calibration does not compare the GPU with the CPU, because it cannot measure the work that the CPU does during a batch.
Set `HR_GPU_ENGINE=cpu` to select the CPU.

Set `HR_GPU_VARIANT` to the name of a variant to force it. The router stops with an error if it cannot open that variant.
If a variant fails during a route, automatic engine selection continues on the CPU with the same result.
With a named `HR_GPU_ENGINE`, the router stops with an error.

The `gpu` object of `--report` gives the device, the driver, the flags, and the class, variant and trials of `cell_prices`.
`hr_gpu_check [engine [variant]]` prints the same object without a board.

### Tests without a GPU

`-DKR_GPU_ENGINES=emulated` builds the price kernel as CPU code under the file names of the Metal and HIP modules.
Use a separate build directory. No other option builds these modules, and no target installs them.
CTest `native_gpu_variants` uses them to force each variant, clear flags and cause failures, and compares the `.ses` files.
These modules show that the selection is correct. They do not show that a vendor driver is correct.

## What executes on the device

Each lane prices a single destination from its frozen history and congestion count. A batch contains 256–65,536 cells in a complete bounded search window. The first routing worker submits whole rows, then continues A*. It checks completion every 64 eligible expansions, applies ready prices by direct indexing, and uses CPU prices while a batch is pending. A new window can only consume its own completed work. The device never changes the heap, route budgets or copper legality. GPU arithmetic keeps the scalar binary32 operation order.

The Metal engine keeps two shared buffers and its compute pipeline. HIP and CUDA retain pinned host memory, device memory, a nonblocking stream and a completion event. Level Zero retains its allocations, module, kernel, command queue, command list and fence. The 65,536-cell payload uses 512 KiB input and 256 KiB output. A discrete GPU has a host staging copy as well. The common interface makes one call per submission or poll, outside the per-edge price lookup.

`hr_gpu_check <engine>` runs the class test on actual hardware. Its six dispatches include partial workgroups and reuse after a full-capacity batch. `bench.py` is an external measurement harness. It runs three interleaved CPU/device pairs on selected archived DSNs, verifies the complete sessions and expansion counts, and includes process launch and device initialization in its times. Use the normal HyperRoute CLI in applications.

From the repository root, run the three-board screen on an exported input directory containing `input-manifest.json` and `ab/dsns`. Each invocation uses one router process at a time. Add `--resume` after an interruption to recheck completed reports and sessions and continue the same run.

```powershell
python experiments/native_gpu/bench.py ..\hr-native\hyperroute.exe .\inputs .\hip-results hip ecc83-pp StickHub video
```

The 3× identical-video release decision remains open. The native build is an experiment on this branch.

The `hip-mapped` variant uses mapped host memory. Set `HR_GPU_VARIANT=hip-mapped` to force it. This replaces `HR_GPU_HIP_MAPPED=1`. The kernel accesses coherent pinned host buffers through their device addresses. A system-scope completion event makes the output available to the CPU. On a discrete card each GPU memory access still crosses the host interconnect. Use `--compare-hip-memory` with the HIP benchmark command to rotate scalar CPU, staged HIP and mapped HIP within each round.

For phase profiling, configure a separate build directory with `-DKR_NATIVE_GPU_PROFILE=ON` alongside `-DKR_NATIVE_GPU=ON`. The router writes per-phase host times for device initialization, window packing, submission and completion checks, plus cells offered, polls and consumed prices. The HIP module records stream-event intervals around the upload, kernel and download on every 32nd submission starting with the first. The Metal module samples completed command-buffer GPU duration at the same interval. Host and device intervals can overlap. Use the ordinary Release build for wall-time comparisons.

`-DKR_NATIVE_GPU_FAST_REFILL=ON` tests two-key radix buckets and grouped bucket-membership writes on the CPU that drives A*. Both the original and experimental priority queues use the same ordering. [Native whole-route results and profiles](../../bench/profiles/2026-11-25_item19-gpu/native-engines/README.md)

Set `HR_GPU_DEFER_INIT=1` to test delaying the native runtime until worker zero has completed ten million fine A* expansions and reaches a window eligible for pricing. A shorter route can finish entirely on the CPU without opening a device. The threshold uses completed work and is experimental. With an explicit vendor selection, initialization errors surface when the first qualifying window needs the engine. Use `--compare-deferred` with the benchmark command to rotate CPU, eager GPU and deferred GPU. Its journal records whether the device opened in each trial.

To compare a change to the host search loop, add `--compare-router <second-executable>` to the benchmark command. Both executables must have the same native module beside them. Each board runs on the CPU and the selected GPU with both executables, in rotated order. The journal identifies the second executable's rows with the `candidate-` prefix. Resume checks both executables and the shared module against the original hashes.

## Experimental PEX transients (item 405)

The library entry point is `simulate_pex_transient` in `kr/spice_gpu.hpp`.
Supply an Item 403 `PexResult`, terminal current samples in amperes at
`dt, 2dt, ...`, and the names of the voltage probes. Add source and load
resistances to the extracted network. The initial state is zero. The solver
uses fixed-step backward Euler and returns Class D analysis only. It has no
connection to the router or its command line.

- The default is CPU. Configure with `-DKR_SPICE_VULKAN=ON` and select
  `SpiceBackend::Vulkan` for FP64 compute. This needs Vulkan headers, the
  loader and `glslc`. The device must support `shaderFloat64` and a coherent,
  host-visible device-local allocation for the workspace.
- For NVIDIA, install CUDA and cuDSS 0.8 or later separately. Set
  `CUDSS_ROOT` to the local installation, configure with `-DKR_SPICE_CUDSS=ON`
  and select `SpiceBackend::Cudss`. The CPU assembles the CSR matrix for
  cuDSS. Do not distribute the proprietary runtime with HyperRoute.
- Below 5,000 unknowns the CPU is mandatory. A larger `min_nodes` raises this
  threshold. Check `used`, `refusal` and `diagnostic` for the actual path.
  Each GPU request runs the CPU reference first. The CPU trace replaces a
  failed solve or a result above 1 mV RMS or 5 mV peak on any probe.
- The symmetric direct solver uses minimum-degree batches and level-scheduled
  scalar LDLᵀ. Set `pcg_iterations` to zero for direct solves. Otherwise a
  passive block first tries Jacobi PCG. A failed residual check selects the
  direct solve. Pure CPU shunt callbacks supply nonlinear current and slope.
  Chord mode reuses a slope until its linearized current error requires a
  fresh Jacobian. The charge error is an estimate only. The solver does not
  change the time step.
- This experiment supports positive R, L and C, including coupling capacitors.
  Mutual inductors, arbitrary SPICE decks and general compact-model interfaces
  are outside this API. Use the Item 404 runner for those decks.

Run the `[spice_gpu]` tests in `kr_tests`. Set `KR_REQUIRE_SPICE_VULKAN=1`
to reject CPU fallback on the large cases. Set `KR_TEST_NGSPICE=1` for KLU
comparisons. Software Vulkan can check the algorithm. Vendor qualification
and exclusive-slot timing remain open.
