# Notes on the GPU vendor reports of 2026-12-22

The five `REPORT-0N-*.md` files are Parallel CLI deep-research reports (processor `ultra`), kept as received.
Each `PROMPT-0N-*.txt` file is the prompt that made the report with the same number.
The prompts name no project and no person.
[docs/GPU_VENDOR_FEATURES_RESEARCH.md](../../GPU_VENDOR_FEATURES_RESEARCH.md) uses the reports.

| Report | Subject | Run |
|---|---|---|
| `REPORT-01-apple-metal.md` | Apple Metal and Apple silicon | `trun_a9856c0370424028a1002b6203a5dbc8` |
| `REPORT-02-amd-radeon.md` | AMD Radeon: HIP, ROCm, Vulkan, Direct3D 12 | `trun_a9856c0370424028b3dcb880d72f4fd2` |
| `REPORT-03-nvidia-cuda.md` | NVIDIA: CUDA, OptiX and the CUDA libraries | `trun_a9856c037042402883eff855b64f3399` |
| `REPORT-04-intel-gpu.md` | Intel GPUs: SYCL, Level Zero, Embree | `trun_a9856c0370424028a01fc80a3d2efb85` |
| `REPORT-05-novel-workloads-and-dispatch.md` | New GPU workloads and backend selection | `trun_a9856c0370424028a66e5a11199d77c9` |

## Status of the reports

The reports are generated text. They are not verified. A speedup in a report is the figure of the authors of a paper, on their hardware.
Do not use a figure from a report as a measurement of HyperRoute.

## What was checked in primary sources (2026-12-22)

| Statement | Source | Result |
|---|---|---|
| Metal has no `double`, `long long`, `unsigned long long` or `long double` | Metal Shading Language Specification, section on data types | Confirmed. The text says Metal does not support these types |
| `ulong` is a 64-bit unsigned integer in Metal | The same specification | Confirmed |
| Atomic types and functions in Metal | The same specification | `atomic<T>` lists `int`, `uint`, `bool` and `ulong` from Metal 2.4, and `float` from Metal 3. The section on atomic functions names `atomic_int` and `atomic_uint`. The report's statement about 64-bit atomics on Apple9 was not confirmed |
| Intersection queries in Metal | The same specification | Confirmed. The intersection query type is available from Metal 2.4 |
| Ray tracing in compute kernels, curve geometry and refit | Apple Developer, "Ray tracing with acceleration structures" | Confirmed. The page says intersectors work with compute kernels on all GPUs. It lists curve geometry descriptors and a refit command |
| Metal 4 machine-learning encoder | Apple Developer, `MTL4MachineLearningCommandEncoder` and "Running a machine learning model on the GPU timeline" | Confirmed that the API exists. No speed was checked |
| `VK_AMDX_shader_enqueue` is provisional | Khronos Vulkan reference page | Confirmed. The page says the extension is provisional and should not be used in production applications |
| HIP RT custom primitives and hardware traversal | GPUOpen, HIP RT page | Confirmed for version 3.0: custom primitive intersection; runs on AMD and NVIDIA GPUs; hardware ray tracing on RDNA2 and later. The licence permits distribution of object code under its terms |
| RX 9070 XT support in ROCm on Windows | ROCm Core SDK 10.2.0 release notes (2026-11-18) | Confirmed: `gfx1201`, Windows 11 25H2. hipBLAS, hipCUB and hipFFT are listed for Linux and Windows |
| cuDSS matrix types and memory modes | NVIDIA cuDSS documentation | Confirmed: symmetric positive definite matrices, a hybrid host and device memory mode, multi-GPU modes. The licence has its own page and was not read |

## What was not checked

- The speedups of all papers, and the hardware of each paper.
- The licences of OptiX, cuDSS, AmgX, LibRTS, RayJoin, RTScan, Cypress and the other projects in the reports.
- The Intel statements about native 64-bit floating point on each GPU family. The Intel page did not load in a form that could be read.
- The statement that Embree 4.5.0 has no point query and no collision call in device code. The repository page gave only its file list.
- The Apple statements about the M5 Max hardware, apart from the probe values in `bench/sweeps/2026-12-22_gpu-wave-census/metal_probe.txt`.
- The Direct3D 12 work graph figures from AMD.

## Measurements made for the page

The build check, the Metal probe and the two census runs are in
[bench/sweeps/2026-12-22_gpu-wave-census/](../../../bench/sweeps/2026-12-22_gpu-wave-census/README.md). They are counts, not a speed record.
