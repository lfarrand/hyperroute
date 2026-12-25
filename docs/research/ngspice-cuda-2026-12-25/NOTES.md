# ngspice-cuda and cross-GPU Vulkan compute SPICE: notes, 2026-12-25

**Question.** How does `kentaroy47/ngspice-cuda` accelerate post-layout SPICE transient runs, what is its verified licence, and what does HyperRoute need for a portable Vulkan compute SPICE solver on AMD, NVIDIA and Intel GPUs?

**Primary source.** `https://github.com/kentaroy47/ngspice-cuda`, branch `main`, commit `d0e903607ae112cbc191b349e438057c23a4500d` (committed `2026-12-25T08:17:45Z`, pushed `2026-12-25T08:17:46Z`).
GitHub lists no Git tags and no releases for the repository. `README.md`, `docs/ROADMAP.md` and the commit message name this release `v0.5.1`.
HyperRoute read the source files as text via the GitHub API. HyperRoute did not build or run `ngspice-cuda`.

**Result.** Item 405 in [docs/PLAN.md](../../PLAN.md) uses these notes for a cross-GPU Vulkan compute SPICE transient solver with an optional NVIDIA CUDA `cuDSS` backend. Items 403, 404 and 407 provide the extracted netlists, CPU reference solver and PDN load cases.

## 1. Licence verification

The GitHub API returns `license.spdx_id = "NOASSERTION"` (`key: "other"`).
The cause is a third-party dependency notice below the standard licence text in `LICENSE`.
Direct inspection of `LICENSE` confirms the exact terms:

- **Repository licence:** **BSD 3-Clause License** (`Copyright (c) 2026 ngspice-cuda contributors. All rights reserved.`). It covers the source patches, build scripts, CUDA helper kernels and synthetic benchmarks in the repository.
- **Upstream `ngspice`:** Not bundled. Build scripts download `ngspice-47` from SourceForge under `ngspice`'s BSD and LGPL licences (including SuiteSparse KLU).
- **NVIDIA CUDA Toolkit and `cuDSS`:** Proprietary libraries owned by NVIDIA Corporation. They are not bundled or redistributed. Users obtain them directly from NVIDIA under NVIDIA's EULA.

**Impact on HyperRoute (`AGPL-3.0-or-later`).**
BSD 3-Clause source code is compatible with HyperRoute.
Proprietary NVIDIA CUDA and `cuDSS` binaries are not portable and must stay optional.
HyperRoute must keep CPU SPICE as the exact baseline and build a portable Vulkan compute backend for AMD, NVIDIA and Intel GPUs.

## 2. Verified repository layout and architecture

| File | Verified role |
|---|---|
| `patches/ngspice-47-cuda-cudss.patch` | Drop-in patchset (276,371 bytes) for mainline `ngspice-47` (`klusmp.c`, `cktload.c`, `restemp.c`, `niiter.c`). |
| `src/cudss_klu_hook.h` | C hook into the `ngspice-47` KLU SMP wrapper (`SMPnewMatrix`, `SMPluFac`, `SMPsolve`) with Tier-1, L0 and L2 controls. |
| `src/cudss_t1_kernels.cu` | CUDA FP64 kernels for linear `R`/`C` matrix assembly, nonlinear scatter, diagonal `gmin`, capacitor RHS and `CAPtrunc`. |
| `src/b4v5_simd8.cpp` | 8-wide AVX-512 FP64 SoA evaluator for `BSIM4v5` with runtime CPUID dispatch (`x86-64-v3` safe). |
| `docs/ROADMAP.md` | Release history from Phase 0 (`v0.1`) to Phase 2C (`v0.5.1`). |

Key architectural properties verified in `README.md`, `docs/ROADMAP.md`, `src/cudss_klu_hook.h` and `src/cudss_t1_kernels.cu`:

1. **Exact compact models stay untouched.** `ngspice`'s analytical compact models (`BSIM4`, `OSDI`, `XSPICE`) run unchanged on the CPU. Only linear passive assembly and sparse linear solves move to the GPU.
2. **Scope and CPU threshold.** GPU offload targets `.op` and `.tran` with `.option klu` on large post-layout `R+C+CC` PEX matrices (`N >= NGSPICE_CUDSS_MIN_N`, default `5000`). Small pre-layout schematics stay on CPU KLU because GPU launch latency makes them slower. `.ac` uses CPU KLU; `.noise` uses CPU SPARSE 1.3 (with a separate GPU prototype).
3. **Mandatory IEEE-754 FP64.** Post-layout RC-PEX matrices reach condition numbers near `10^8`. FP64 sparse direct LU achieves residuals near `10^-16`. FP32 is not safe for stiff RC-PEX transient solves.
4. **Zero-copy sparse direct LU via `cuDSS`.** At setup, the hook maps `ngspice` CSC storage of `A` directly as CSR of `A^T` with `CUDSS_SOLVE_MODE_TRANSPOSE`, Nested Dissection reordering, nonsymmetric MC64 matching and static pivot epsilon `1e-15`.
5. **Pre-stamped linear passives (Tier-1 and L0-A).** Constant linear resistor plus shunt (`d_Ax_Gconst`) and linear capacitor (`d_Ax_Clin`) arrays upload once. Each Newton-Raphson (NR) iteration overlaps `d_Ax = d_Ax_Gconst + ag0 * d_Ax_Clin` on the GPU with CPU nonlinear model evaluation, uploads only compact nonlinear deltas (`1.4%` to `34%` of `nnz`) and computes linear capacitor RHS and `CAPtrunc` on the GPU.
6. **Chord-Newton (`L2-B`, opt-in `NGSPICE_CUDSS_CHORD=1|2`).** Combines conductance drift (`JTOL`) with Newton step current (`VTOL=1e-7 A`, `VTOL1=1e-8 A`, `AG0TOL=0.50`) on both `BSIM4v5` and `OSDI` paths. An exact GPU KCL residual check (`r = (A_fac - A_cur)(V_{k+1} - V_k)`) blocks false convergence and triggers an immediate polish-refactor when needed. A DASSL/IDA timestep deadband (`LTE_BAND=1.50` inside `SMART_LTE=1`) reduces rejected steps.
7. **Zero-copy double-buffered GPU solve (`L2-C`).** Swaps pinned `h_Ax_NL`/`h_Ax_NL_fac` pointers and GPU `d_x`/`d_x_prev` buffers in O(1) time. Fuses async `Factor + Solve` onto one stream with one host sync per NR iteration and runs `NIconvTest` and `isfinite` on the GPU with exact host `CKTtroubleNode` fallback on abort.

## 3. Author-reported benchmarks (unverified)

The repository reports the following figures on NVIDIA RTX 6000 Ada (48 GB) and RTX PRO 6000 Blackwell Max-Q (96 GB) against CPU `ngspice-47` KLU. HyperRoute has not reproduced any of these runs. Treat every time as an unverified hypothesis until measured on Lee's PC under the PC timing protocol.

| Benchmark | Matrix `N` | CPU KLU | GPU `ngspice-cuda` | Author speedup | Author accuracy note |
|---|---:|---:|---:|---:|---|
| Pre-layout schematic (`R=0`) | `839` | `0.75 s` | `1.50 s` (forced) | `0.50x` (stays on CPU) | `0.31 mV` RMS |
| PDK-free RC-PEX `large` | `35.6k` | `729.3 s` / `757.9 s` | `10.52 s` (Ada exact) / `4.29 s` (BW opt-in) | `69.3x` exact / `176.6x` opt-in | `<= 0.55 mV` exact; `6.7 uV` Chord vs Newton |
| ASAP7 7 nm FinFET OSDI `medium` | `14.2k` | `198.30 s` | `3.15 s` (exact) / `1.32 s` (opt-in) | `62.9x` exact / `149.8x` opt-in | `1.02 uV` exact; `2.67 uV` Chord vs Newton |
| Sub-100 nm dense PEX macro | `1.31M` | `> 10 h` est. | `7 min 44 s` (`4.6 GB` VRAM) | scaling test | `0.3` to `2.2 mV` RMS vs commercial tool |

## 4. Requirements for a cross-GPU Vulkan compute SPICE solver

Decision 45 requires HyperRoute to use the hardware on which it runs across AMD Radeon, NVIDIA and Intel GPUs.
`cuDSS` runs only on NVIDIA GPUs. A portable Vulkan compute backend needs five parts:

1. **FP64 capability probe and clean CPU fallback.**
   Use HyperRoute's GPU capability probe (`src/gpu_capability.cpp`, item 210) to check `VkPhysicalDeviceFeatures::shaderFloat64`, subgroup size and buffer device address.
   If the GPU lacks `shaderFloat64`, has too little VRAM, or the matrix size `N` is below the calibrated threshold `N_min`, run exact CPU SPICE automatically and record the fallback reason in the report.
   Never drop to FP32 for stiff post-layout PEX matrices.
2. **Vulkan compute pipelines for passive assembly and checks.**
   Write FP64 SPIR-V shaders for:
   - constant linear `R`, `C` and `L` matrix assembly from pre-stamped storage buffers (`d_Ax = d_Gconst + ag0 * d_Clin` plus inductive branch entries),
   - compact nonlinear Jacobian scatter from host-visible staging buffers and Chord-Newton snapshot,
   - companion-model RHS updates and local truncation error (`CAPtrunc`) reductions,
   - exact KCL residual evaluation (`r = (A_fac - A_cur)(V_{k+1} - V_k)`) and fused `NIconvTest` plus `isfinite` checks,
   - double-buffered solution storage buffers (`d_x`, `d_x_prev`) with one command submission and fence per NR iteration.
3. **Portable FP64 sparse linear solver on Vulkan.**
   Vulkan has no built-in `cuDSS` equivalent. Support two solver paths behind one interface:
   - **Direct sparse LU on Vulkan:** run symbolic ordering (AMD or Nested Dissection) and elimination-tree construction once on CPU, then run level-scheduled supernodal or multifrontal FP64 numeric factorization and triangular solve in Vulkan compute shaders, with static pivot guards, iterative refinement and automatic CPU fallback on singular pivot detection.
   - **Preconditioned FP64 Krylov path:** for large symmetric or nearly symmetric passive RC/PDN meshes, support FP64 PCG or BiCGSTAB/GMRES with block-Jacobi, ILU0 or algebraic multigrid preconditioning, gated by strict KCL residual (`<= 1e-12` relative or SPICE `abstol`/`reltol`) and automatic fallback to direct LU if convergence stalls.
4. **CPU overlap for compact models.**
   Keep exact device evaluations (`BSIM4`, `OSDI`, `XSPICE` and PCB IC behavioral or SPICE subcircuit models) on CPU OpenMP threads overlapped with GPU passive assembly.
5. **Optional NVIDIA CUDA `cuDSS` backend and Class D accuracy gate.**
   Allow an optional opt-in CUDA `cuDSS` backend on NVIDIA hosts that have CUDA and `cuDSS` installed.
   Under [GPU_VENDOR_FEATURES_RESEARCH.md](../../GPU_VENDOR_FEATURES_RESEARCH.md), GPU SPICE outputs are Class D analysis results. They never alter board routing copper directly and must pass waveform RMS and peak-voltage checks against exact CPU SPICE.

## 5. Plan mapping

- **Item 403** extracts post-layout coupled `R`, `L` and `C` networks to SPICE `.subckt` files.
- **Item 404** builds the exact CPU SPICE runner and deterministic waveform comparison gate.
- **Item 405** implements the cross-GPU Vulkan compute transient solver, optional CUDA `cuDSS` backend, automatic CPU fallback and Kill criterion.
- **Item 407** couples extracted PDN planes and circuits to SPICE for step-load voltage droop analysis.
