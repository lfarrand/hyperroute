# Item 405. Vulkan FP64 PEX transient checks, 2026-12-28

CPU remains the default. All three AMD devices passed the Class D voltage limits.
Both hosts were **in use**. There is no timing result or speed claim. The 2x gate
against ngspice KLU remains open. See [results.json](results.json) for the
per-device, per-probe errors in volts and the solve counts.

## What ran

The base was `0f631677a`. It already had a CPU minimum-degree ordering, a
symmetric sparse LDL^T shader, a Jacobi PCG shader and a compile-time cuDSS
adapter. The Vulkan path now stamps the fixed-step passive matrix once and
reuses its numeric factor for level-scheduled forward and reverse substitution.
A new nonlinear slope replaces its diagonal stamp. A Chord iteration can reuse
the factor. A failed linearized KCL test forces a fresh Newton step.

The live probe required `shaderFloat64`. Each run selected the named physical
device, rejected CPU Vulkan implementations and required an actual Vulkan
result. Both ladders produced four solves from one factorization. With a PCG
limit of one, all four solves recovered through direct substitution after the
residual check. With 32 iterations all four used PCG. Repeated runs on each
device gave identical probe vectors. The nonlinear 5,000-node RLC case used
16 direct solves and eight factorizations. Its largest difference from CPU
replay was 2.276e-13 V.

| Host and Vulkan device | ngspice KLU | Sparse LU peak (V) | KLU RMS (mV) | KLU peak (mV) | Cases | Assertions |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| StudyPC, Windows, RX 9070 XT | 47 | 4.337e-19 | 0.304059 | 0.405823 | 16 | 415 |
| ub-5, Linux, RX 7900 XTX | 45.2 | 4.337e-19 | 0.304068 | 0.405843 | 16 | 407 |
| ub-5, Linux, 780M | 45.2 | 4.337e-19 | 0.304068 | 0.405843 | 16 | 407 |

Each row gives the worst probe for direct Vulkan solves on both the 14,000-
and 35,000-node R+C+CC ladders. Each node has a 1 kohm and 1 pF return.
Adjacent nodes share 800 ohm and 0.25 pF branches. Drive node 1 with 0.5, 1,
1 and 0 mA at 1 ps intervals from zero state. Observe nodes 1 and 2.
The independent native deck uses sparse LU. The ngspice run checks the KLU
log and interpolates adaptive samples to the same four times. Its samples
differ from fixed-step backward Euler. The limits are 1 mV RMS and 5 mV peak.
The CPU replay numbers use the internal symmetric solver. Each reference
array in the JSON follows probe order. The solve arrays follow the listed PCG
iteration limits. The nonlinear case uses a 100 ps step and CPU replay only.

## Refusals and limits

- The 64-node schematic and the extracted two-pad KiCad trace ran on CPU
  below the 5,000-node floor. Both passed native and KLU checks. The extracted
  trace used the test board in `tests/test_spice_gpu.cpp`.
- Raising the threshold to 5,001 for 5,000 nodes returned the complete CPU
  trace. So did simulated absent or unknown FP64, insufficient storage and a
  missing device name. Physical VRAM exhaustion was not induced.
- An undriven 1 ohm pair with a 1e15 ohm return triggered the Vulkan pivot
  guard. The CPU trace remained valid and was returned unchanged. A truly
  singular CPU reference raises an error. No partial trace is accepted.
- Both CMake probes reported CUDA cuDSS unavailable. The request returned
  `NotBuilt` with CPU results. No NVIDIA, Intel or live cuDSS run was made.
- These tests cover sparse row-level triangular solves. They do not measure
  a supernodal implementation or establish cross-device bit identity.

## Repeat the checks

Configure Release with `KR_SPICE_VULKAN=ON`, `KR_SPICE_CUDSS=ON` and
`KR_WERROR=ON`. Build `kr_tests`. Put a KLU-enabled ngspice on PATH.
Set `KR_REQUIRE_SPICE_VULKAN=1`, `KR_TEST_NGSPICE=1` and `KR_SPICE_REPORT=1`.
Set `KR_SPICE_DEVICE` to `9070`, `7900` or `780M` for the corresponding run.
Run the test binary with filter `[spice_gpu],[sparse_lu],[golden]`.

The recorded checks linked the three selected Catch2 test objects with
the project core. The full suite was not run. GCC 15.2 used `-O3 -Werror`.
MSVC used `/W4 /WX` for the core. The SPICE GPU test also compiled separately
with both switches. The CPU-only solver passed seven cases on Linux.
`spirv-val` passed and disassembly showed the Float64 capability.
Clang-tidy 18 passed with the repository checks and GCC 15 headers.

For coverage, compile the two changed implementation files and the test
with GCC 15 at `-O0 --coverage`. Run `[spice_gpu]` on the RX 7900 XTX with
the same environment. Intersect gcov's executable lines with added lines
from the zero-context diff against the base. The run covered 5/5 in
`spice_gpu.cpp`, 21/21 in `spice_vulkan.cpp` and 48/49 in
`test_spice_gpu.cpp` (74/75 overall). The unexecuted test line handles a
missing GPU. This count excludes GLSL and CMake.
