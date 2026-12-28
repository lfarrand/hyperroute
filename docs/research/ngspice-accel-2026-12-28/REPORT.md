# Sparse Solver Audit for a Deterministic PCB Simulator

## Executive Summary

- **Scope**: This is an ngspice 47 accelerator, not a complete PCB layout simulator. Its BSD-3-Clause repository includes material derived from an upstream ngspice-CUDA project. That is not a strict clean-room implementation. [21] [1]
- **Actual solver**: The macOS path uses Apple’s CPU Accelerate sparse FP64 LU. KLU remains a separate dependency and fallback in some dispatch cases. It is not a GPU LU implementation. [3] [19] [19]
- **Determinism**: Apple says its sparse solvers use multiple threads by default and can produce different valid results. Use `VECLIB_MAXIMUM_THREADS=1` for Apple’s deterministic mode, then test the whole simulator. This is not a cross-version bitwise guarantee. [7]
- **Unsupported numerical claims**: The repository asserts typical PEX conditioning of at least 10⁸ and eight or more corrections at 1 mΩ, with a loss to FP64. It does not supply the corresponding matrices, logs or experiment. The claims remain unverified. [21]
- **Benchmark evidence**: The author reports **15.4×** on one medium transient and **8.10×** on one medium AC run. These are self-reported end-to-end results, not independently reproduced solver-only measurements. The published runner has a calling defect and does not reproduce all listed comparisons. [21] [18] [20]
- **Recommendation**: Build an independently specified FP64 MNA engine, with a portable pivoted CPU baseline and explicit pattern and residual checks. Add Accelerate as a version-gated optional backend, not as the only portable or deterministic path. [5] [13]

## Repository, license and build

**Audit target.** The inspected history identifies commit `fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e`. Pin that revision and all fetched dependencies before reproducing results. The source pages below are the inspected `main` files and may change. [2]

The project’s license is BSD-3-Clause, but it identifies derived patches and other upstream material. Ngspice and SuiteSparse carry their own terms. KLU is LGPL-2.1-or-later, with alternative licensing offered. Apple Accelerate is an OS framework, not a portable open implementation. BSD licensing does not by itself make an implementation independently written or remove third-party obligations. [1] [13]

The build script rejects non-macOS hosts, obtains ngspice 47, applies the upstream-derived patch, supplies the Accelerate hook and links Apple’s framework. It also uses Homebrew build dependencies, including SuiteSparse and OpenMP. Thus “no extra libraries” can only describe the Accelerate solver framework itself on macOS; it does not describe the entire build. [3] [3]

## Solver path, reuse and failure handling

**The real path is a KLU-shaped interface to Accelerate, not a call to KLU’s numeric LU.** The hook constructs the sparse structure, calls Apple `SparseFactor` for symbolic analysis and then numeric factorization, and calls `SparseSolve`. On ordinary same-pattern value updates it can call `SparseRefactor`; this computes new numeric factors rather than simply reusing the old ones. [4] [4]

| Change | Correct interpretation |
|---|---|
| RHS only, unchanged matrix | Reuse the existing numeric factors and solve again. Multiple right sides can share a factorization. |
| Values change, pattern fixed | Reuse symbolic structure; normally refactor numerically. The hook also tries zero-delta reuse, cached low-rank Woodbury updates, or stale-LU-preconditioned GMRES. Check the resulting residual. |
| Pattern changes | Rebuild and reanalyze the structure. The inspected hook does not establish a general independent pattern-change guard; the caller must enforce the contract. |
| Complex AC frequency changes | Matrix values generally change with frequency. The complex path refactors per changed frequency and can solve multiple right sides. |

These are different operations. Woodbury is a low-rank update; GMRES is an iterative solve with a stale factor as preconditioner. Chord-Newton also changes when a nonlinear Jacobian is refreshed. It is not merely reuse for a new RHS. A failed GMRES attempt can lead to an exact refactor in the hook. Moderate transient modes also change other simulation choices, so end-to-end speedups cannot be attributed to sparse LU alone. [4] [4] [4] [19] [19]

**Pivot and fallback.** The real hook normally starts unpivoted, then latches upward to supernode-restricted partial pivoting and threshold partial pivoting when factorization fails; it rebuilds symbolic state on escalation. It also detects nonfinite solve results and can retry. If escalation fails, it returns `E_SINGULAR`. The dispatch patch falls back to KLU when accelerator analysis is unavailable or unsuccessful. It does **not** establish automatic KLU retry after every later numeric failure. [4] [4] [19] [19]

For a safety-oriented implementation, start with threshold pivoting, explicitly invalidate factors on structural changes, check status and backward error, and retry a fresh pivoted factorization or a separately initialized KLU backend. Report a singular or failed solve if the fallback also fails. Do not silently accept a nonfinite or inaccurate answer. These are recommendations, not claims about the existing hook.

## Apple SDK, ordering and precision

**Public declarations are not implementation guarantees.** Apple documents `SparseFactorizationLU` from macOS 15.5. The 15.5 SDK `Solve.h` mirror declares default LU, unpivoted LU, supernode partial pivoting, and threshold partial pivoting; default LU is described as currently using threshold partial pivoting. Apple supplies real double and complex-double sparse interfaces. A declaration does not promise a particular internal implementation, full pivoting, exact permutation, or identical results across releases. [8] [5] [22] [6]

The 26.0 SDK `Solve.h` mirror declares `SparseOrderMTMetis` from macOS 26.0. Its description says the **ordering** uses multiple threads, with potentially slightly worse ordering quality. This does not guarantee a particular factorization schedule or scaling. The 26.0 header describes MT-METIS as its current LU default; defaults can change. The project explicitly selects AMD for small matrices and METIS or MT-METIS for larger ones. It rejects COLAMD for this LU path rather than demonstrating COLAMD execution. [6] [9] [4]

**Matching is not fill ordering.** HSL MC64 seeks a useful diagonal by matching and scaling. AMD, COLAMD, METIS and MT-METIS primarily address fill ordering. The 26.0 header adds Hungarian scaling options described as similar to MC64; its scaling-and-ordering option places large matched entries on the diagonal, is LU-only, and requires a combined symbolic/numeric `SparseFactor` call. That is not proof Apple calls the HSL MC64 implementation. The hook’s separate symbolic and numeric path does not select these options. Apple’s documented default LU scaling is none. The hook does equilibrate a **small dense Woodbury system**; that is not equilibration of the main sparse MNA matrix. [23] [6] [4] [4]

Accelerate’s sparse solver is CPU software. Apple says its multithreaded default may produce different valid answers and recommends `VECLIB_MAXIMUM_THREADS=1` for deterministic results. `OMP_NUM_THREADS` controls OpenMP work, not that Accelerate setting. Single-thread the device evaluation too, pin toolchain and OS, and verify repeated outputs. This is a reproducibility configuration, not proof of bitwise identity across machines or versions. [7] [21]

## Numerical claims and Apple GPU boundary

**Voltage-source zero diagonals are real; the rest of the broad claim is not established.** Standard MNA introduces source-current unknowns and a zero block for ideal voltage-source constraints. A zero input diagonal is not itself a singular matrix or proof that pivoted LU fails. [24] [6]

The repository gives no representative PEX matrix population, condition-estimation method, distribution, or raw results to support “routinely κ ≥ 10⁸.” Condition number also depends on scaling, units, matrix norm, and the particular formulation. The 1 mΩ, eight-or-more-corrections and slower-than-FP64 assertion is an author claim, not a reproducible M5 Max measurement in the inspected material. The synthetic grid generator uses resistors in the **0.2–8 Ω** range; it is not the stated milliohm experiment. General mixed-precision convergence theory does not establish that specific result. [21] [17]

Apple’s Metal Shading Language specification excludes `double` from its supported scalar types. Apple’s MPS API documents a **dense** matrix LU with row partial pivoting, not the requested sparse direct LU with nested dissection. The inspected Metal, MPS and Metal 4 materials did not identify a public FP64 sparse pivoted-LU/nested-dissection API. This is an API finding, not a proof that no such private implementation exists. [10] [11] [25]

The separate assertion that every M1 through M5 Max GPU lacks physical FP64 execution hardware is **not established** by these API restrictions. An unsupported language type does not prove absence of silicon units. Apple’s `hasUnifiedMemory` describes shared CPU/GPU memory. It does not eliminate synchronization, bandwidth, allocation or data-movement costs. CPU Accelerate does not require a CPU-to-GPU factorization transfer in the first place. [12]

## M5 Max benchmarks and reproducibility

**Treat the table as author-reported, not independently measured here.** On the stated M5 Max and macOS 27.2.1, the README reports medium transient KLU **59.21 s** versus conservative Accelerate **3.84 s**, with **0.57 mV** output RMS difference. It reports medium AC wall time **18.17 s** versus **2.24 s**. The small schematic remains on KLU, so its reported speedup is not an Accelerate-LU comparison. [21]

The controls do not isolate the solver. The baseline is Homebrew ngspice with KLU and no OpenMP; the accelerated program also changes device evaluation and, in moderate mode, simulation optimizations. The generator is synthetic and PDK-free. The available report does not provide an independent replication, a complete raw run archive, repeated-trial variance, or the specific mixed-precision conditioning experiment. [21] [17]

There are concrete reproduction gaps. In `bench_vs_local.py`, the runner’s third argument is the working directory, but several accelerated calls pass an environment dictionary there. As written, those calls do not supply the intended environment and use an invalid working directory. The same script extrapolates a large KLU baseline, whereas the README presents a large baseline time as measured. Separately, the ASAP7 runner runs its local-KLU comparison only for schematic, small and medium, and its preset loop excludes xlarge. This does not disprove separate measurements, but those rows are not reproduced by that published runner. [18] [18] [18] [20] [21]

**Required rerun:** fix the runner; publish commit and dependency hashes, complete netlists, commands, raw logs, thread settings and machine state. Run matched binaries and settings with warmups and repeated trials. Separate symbolic analysis, numeric factorization/refactor, single and multiple RHS solves, device evaluation and full transient runtime. Compare identical accuracy and timestep trajectories, as well as a practical end-to-end configuration.

## Portable alternatives and application fit

| Backend | Fit and limits |
|---|---|
| **SuiteSparse KLU** | Circuit-oriented sparse direct LU for real and complex systems. Separate symbolic and numeric phases make it a strong portable CPU baseline. Same-pattern refactor reuse needs stability checks; perform a fresh factorization if reused pivots are poor. LGPL-2.1-or-later or alternative license. [13] [26] |
| **SuiteSparse UMFPACK** | General unsymmetric real/complex sparse LU with separate symbolic and numeric phases. Consider for non-circuit matrices and compare fill, robustness and license terms; it is not automatically faster for circuit topology. [27] |
| **SuperLU_MT** | Parallel CPU sparse LU, with real/complex variants and threaded factorization. It is a distinct implementation and license, not a promise of deterministic threaded execution. Check Windows toolchain support and its serial portions for the intended build. [15] [28] |
| **Panua PARDISO** | Licensed parallel sparse direct solver for real/complex systems, including Linux and Windows. It is a vendor dependency; test pivot behavior, determinism and licensing under the actual deployment contract. [16] [16] |
| **CKTSO and independent CPU work** | CKTSO targets circuit matrices and parallel CPU factorization. Its published refactor path has pivoting limitations and its distribution/platform terms need review. Independent implementations such as Eigen SparseLU are possible baselines, but performance and correctness are not established by this repository. [14] [29] |
| **Vulkan** | A portable compute API, not a built-in sparse direct solver. FP64 shader support is optional and must be queried; nested dissection, numeric pivoting and a robust factorization must come from a separate implementation or library. It is not a drop-in substitute for Accelerate. [30] [31] |

For transistor **transient MNA**, use real nonsymmetric, potentially indefinite LU with pivoting and nonlinear convergence checks. PEX and PDN networks can create large sparse systems, but ideal-source constraints rule out assuming every full MNA matrix is positive definite. For **AC**, support complex matrices, frequency-dependent numeric refactors, multiple RHS and transpose/adjoint operations where needed. EM and thermal discretizations may instead be symmetric, indefinite, complex or nonsymmetric; select a solver from the actual operator, not the application label. [24] [4]

## Synthesis

**Choose on three axes:** KLU offers portability and a circuit-focused baseline; Accelerate offers a system FP64 backend on supported macOS versions; parallel commercial or open alternatives may help throughput but add licensing, platform or determinism questions. None is proven fastest or bitwise reproducible for the target PCB workloads by the repository’s reported runs. [13] [8] [21]

**Minimum acceptance tests:**

1. Solve tiny real MNA circuits against a dense FP64 reference: a resistor divider, an ideal voltage source with a zero diagonal, a pivot-requiring case, and a singular voltage-source loop. Verify explicit failure for singular systems.
2. Change only the RHS, then only values, then the sparsity pattern. Verify the intended reuse, numeric refactor and symbolic rebuild. Include poorly scaled resistors around and below 1 mΩ, with recorded matrix scaling and condition estimates.
3. Test complex AC at several frequencies, multiple RHS and transpose/adjoint solves. Measure normalized backward error `||b−Ax||/(||A||·||x||+||b||)` and independent KCL/KVL residuals.
4. Compare full transient waveforms with a tighter reference: max and RMS error, threshold crossings, Newton convergence, accepted/rejected steps and timestep sensitivity. Test Woodbury, GMRES and chord modes separately.
5. Repeat each test under fixed single-thread settings; record hashes and bitwise differences. Exercise failure injection, fresh pivoted refactor and portable fallback. Establish a tolerance-based envelope for parallel execution rather than assuming deterministic bits.

Only after these checks should performance decide whether a backend or optimization is enabled by default. A reproducible FP32-LU/FP64-refinement experiment must separately report iteration counts, convergence failures, accuracy and elapsed time against native FP64 on the same matrices and host.

## References

1. *ngspice-accel/LICENSE at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/LICENSE
2. *Commits · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/commits/main
3. *ngspice-accel/scripts/build_ngspice_macos.sh at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/scripts/build_ngspice_macos.sh
4. *ngspice-accel/src/accelerate_klu_hook.h at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/src/accelerate_klu_hook.h
5. *MacOSX-SDKs/MacOSX15.5.sdk/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A/Headers/Sparse/Solve.h at master · timursavchenko/MacOSX-SDKs · GitHub*. https://github.com/timursavchenko/MacOSX-SDKs/blob/master/MacOSX15.5.sdk/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A/Headers/Sparse/Solve.h
6. *MacOSX-SDKs/MacOSX26.0.sdk/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A/Headers/Sparse/Solve.h at master · timursavchenko/MacOSX-SDKs · GitHub*. https://github.com/timursavchenko/MacOSX-SDKs/blob/master/MacOSX26.0.sdk/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A/Headers/Sparse/Solve.h
7. *Sparse Solvers | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparse-solvers-library
8. *SparseFactorizationLU | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparsefactorizationlu
9. *SparseOrderMTMetis | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparseordermtmetis
10. *Metal Shading Language Specification*. https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf
11. *MPSMatrixDecompositionLU | Apple Developer Documentation*. https://developer.apple.com/documentation/metalperformanceshaders/mpsmatrixdecompositionlu
12. *hasUnifiedMemory | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/mtldevice/hasunifiedmemory
13. *DrTimothyAldenDavis/SuiteSparse/KLU/Doc/License.txt*. https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/KLU/Doc/License.txt
14. *GitHub - chenxm1986/cktso: Pursuing the best performance of linear solver in circuit simulation · GitHub*. https://github.com/chenxm1986/cktso
15. *GitHub - xiaoyeli/superlu_mt · GitHub*. https://github.com/xiaoyeli/superlu_mt
16. *Panua Technologies*. https://panua.ch/pardiso
17. *ngspice-accel/bench/gen_pex_bench.py at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/bench/gen_pex_bench.py
18. *ngspice-accel/bench/bench_vs_local.py at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/bench/bench_vs_local.py
19. *Ngspice 47 Cuda Cudss*. https://github.com/jun1okamura/ngspice-accel/raw/refs/heads/main/patches/ngspice-47-cuda-cudss.patch
20. *ngspice-accel/bench/bench_asap7_bsim4v5_macos.py at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/bench/bench_asap7_bsim4v5_macos.py
21. *GitHub - jun1okamura/ngspice-accel: Native Apple Silicon (Accelerate FP64 LU + ARM64 NEON BSIM4v5) accelerator for ngspice-47 on macOS — zero CUDA · GitHub*. https://github.com/jun1okamura/ngspice-accel
22. *Sparse Matrix Factor Functions | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparse-matrix-factor-functions
23. *HSL_MC64: Permute and scale a sparse unsymmetric or ... - UKRI*. https://www.hsl.rl.ac.uk/catalogue/hsl_mc64.html
24. *Nodal Analysis | DPsim*. https://dpsim.fein-aachen.org/docs/concepts/nodal-analysis
25. *Metal Performance Primitives (MPP) Programming Guide*. https://developer.apple.com/download/files/Metal-Performance-Primitives-Programming-Guide.pdf
26. *DrTimothyAldenDavis/SuiteSparse/KLU/Doc/KLU_UserGuide.tex*. https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/KLU/Doc/KLU_UserGuide.tex
27. *DrTimothyAldenDavis/SuiteSparse/UMFPACK/Doc/UMFPACK_UserGuide.tex*. https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/UMFPACK/Doc/UMFPACK_UserGuide.tex
28. *superlu_mt/License.txt at master · xiaoyeli/superlu_mt · GitHub*. https://github.com/xiaoyeli/superlu_mt/blob/master/License.txt
29. *Eigen: Eigen::SparseLU< MatrixType_, OrderingType_ > Class Template Reference*. https://libeigen.gitlab.io/eigen/docs-nightly/classEigen_1_1SparseLU.html
30. *Features :: Vulkan Documentation Project*. https://docs.vulkan.org/spec/latest/chapters/features.html
31. *Vulkan Environment for SPIR-V :: Vulkan Documentation Project*. https://docs.vulkan.org/spec/latest/appendices/spirvenv.html
