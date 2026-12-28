# Sparse LU for circuit analysis on Apple silicon

28 December 2026. HyperRoute base `4257e46dc`. Parallel CLI `ultra` completed the [request](PROMPT.txt).
Run [`trun_a9856c03704240289dc34e2658b6bcd8`](https://platform.parallel.ai/play/deep-research/trun_a9856c03704240289dc34e2658b6bcd8)
produced the [raw report](REPORT.md). Git stores the text with LF line ends.

The checks below use primary sources. They correct the report where necessary.

**Decision.** Add a portable sparse CPU solver for general linear circuits (569).
Use that solver as the reference for an optional Accelerate experiment (570).
Keep FP64 for both. Do not change a resistance to help a solver.

## Source and license

I cloned [ngspice-accel v0.1.0](https://github.com/jun1okamura/ngspice-accel/tree/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e)
outside the worktree. The tag and HEAD both point to `fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e`.
I checked the six commits, the files below and the Apple API declarations.
I did not build the fork or run its benchmarks on a Mac.

The [license](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/LICENSE)
gives BSD 3-Clause terms for the patches, scripts, headers, shims and synthetic benchmarks.
It names both the ngspice-cuda and ngspice-accel contributors.
The notice excludes the separate ngspice, KLU, Apple, build tool and optional model distributions.
Each has its own terms. This review supplies specifications only. It imports no source, models or benchmarks.

## What Apple supplies

I checked the Apple declarations against a separate mirror of the SDK headers.
The [15.5 header](https://github.com/timursavchenko/MacOSX-SDKs/blob/fea6033393eea73dafc85c9241fd3bd932ee425f/MacOSX15.5.sdk/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A/Headers/Sparse/Solve.h#L1191-L1276)
lists the four LU selectors. Its general order note names COLAMD for nonsymmetric matrices.
The [26.0 header](https://github.com/timursavchenko/MacOSX-SDKs/blob/fea6033393eea73dafc85c9241fd3bd932ee425f/MacOSX26.0.sdk/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A/Headers/Sparse/Solve.h#L1237-L1298)
names MT-METIS specifically for LU. Neither note proves which order a particular run used.

| Claim in the [README](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/README.md#why-apple-accelerate-instead-of-metal-gpu) | Check against Apple documentation |
|---|---|
| No FP64 hardware on every GPU from M1 to M5 Max | **Only the API limit is clear.** The [Metal Shading Language specification](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf), version 4.1, section 2.1, excludes `double`. This prevents a native FP64 shader path through that language. It does not establish the physical execution units on each chip. |
| No sparse direct LU in Metal, MPS or Metal 4 | **No equivalent public solver found.** I checked the [Metal API](https://developer.apple.com/documentation/metal), [Metal updates](https://developer.apple.com/metal/whats-new/) and [MPS index](https://developer.apple.com/documentation/metalperformanceshaders). [MPSMatrixDecompositionLU](https://developer.apple.com/documentation/metalperformanceshaders/mpsmatrixdecompositionlu) gives `PA = LU` with partial row pivots for a dense [MPSMatrix](https://developer.apple.com/documentation/metalperformanceshaders/mpsmatrix). It supplies no sparse symbolic analysis, column order or nested dissection. A custom algorithm remains possible. |
| Sparse FP64 LU from macOS 15.5 | **Yes.** [SparseFactorizationLU](https://developer.apple.com/documentation/accelerate/sparsefactorizationlu) starts at 15.5. Apple identifies [threshold partial pivots](https://developer.apple.com/documentation/accelerate/sparsefactorizationlutpp) as the current default. [Supernode partial pivots](https://developer.apple.com/documentation/accelerate/sparsefactorizationluspp) and [no numerical pivots](https://developer.apple.com/documentation/accelerate/sparsefactorizationluunpivoted) are separate options from 15.5. The LU selector alone does not specify the precision. |
| IEEE-754 and multiple threads | Apple documents [real double](https://developer.apple.com/documentation/accelerate/sparseopaquefactorization_double) and [complex double](https://developer.apple.com/documentation/accelerate/sparseopaquefactorization_complex_double) factors. These types support FP64. The API gives no fixed thread count for each LU phase, strict operation order or bitwise agreement across releases. The [BLAS thread control](https://developer.apple.com/documentation/accelerate/blas_threading) covers BLAS and LAPACK. An OpenMP thread count does not prove that sparse LU used that count. |
| Parallel MT-METIS from macOS 26.0 | **Yes.** [SparseOrderMTMetis](https://developer.apple.com/documentation/accelerate/sparseordermtmetis) specifies multithreaded nested dissection. Apple warns that the order can give more fill. The current documentation names it as the LU default. Do not assume that default on 15.5. [METIS](https://developer.apple.com/documentation/accelerate/sparseordermetis) and [AMD](https://developer.apple.com/documentation/accelerate/sparseorderamd) predate LU. |
| No PCIe transfer or extra libraries | [Apple GPUs share system memory](https://developer.apple.com/documentation/metal/choosing-a-resource-storage-mode-for-apple-gpus). The CPU path needs no GPU transfer in the first place. It still copies data and allocates factors. [Sparse Solvers](https://developer.apple.com/documentation/accelerate/sparse-solvers-library) ships with macOS. The full fork needs more software. |

Apple separates [symbolic analysis](https://developer.apple.com/documentation/accelerate/sparse-symbolic-factorization-functions)
from [numeric factorization](https://developer.apple.com/documentation/accelerate/sparse-matrix-factor-functions).
The [real](https://developer.apple.com/documentation/accelerate/sparserefactor(_:_:_:)-6ttkd)
and [complex](https://developer.apple.com/documentation/accelerate/sparserefactor(_:_:_:)-q0va) refactor calls require the same nonzero structure.
The complex overload with numeric options starts at 15.5.

A live transpose view can force a new allocation.
Release that view before the next refactor.
These calls recompute values. They do not authorize reuse of old factors after a value change.

### Two controls for item 570

Apple confirms [multiple threads by default](https://developer.apple.com/documentation/accelerate/sparse-solvers-library#Sparse-Solvers-and-multithreading).
Different sum orders can give different valid answers.
Apple specifies `VECLIB_MAXIMUM_THREADS=1` for deterministic results. OpenMP uses a separate control, `OMP_NUM_THREADS`.
Use a separate test process for each mode. Check the results again after an OS or SDK change.

The [LU description](https://github.com/timursavchenko/MacOSX-SDKs/blob/fea6033393eea73dafc85c9241fd3bd932ee425f/MacOSX26.0.sdk/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A/Headers/Sparse/Solve.h#L159-L191)
permits row and column scale factors, block decomposition and additional permutations within each block.
Both headers list no scale adjustment as the LU default in the option table.
This is more specific than the general description of automatic scale factors.
Do not assume that a fixed pair of permutations describes all factorizations.

macOS 26 adds [Hungarian scale factors alone](https://developer.apple.com/documentation/accelerate/sparsescalinghungarianscalingonly)
and [scale factors with a permutation](https://developer.apple.com/documentation/accelerate/sparsescalinghungarianscalingandordering).
The second option moves large entries to the diagonal. It requires LU and a combined symbolic and numeric call.
The hook uses neither option. Keep this experiment separate from the path that reuses symbolic analysis.
Compare the residual after removal of all scale factors and permutations.

## What the fork does

The [build script](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/scripts/build_ngspice_macos.sh#L40-L166)
applies a patch to ngspice 47. It substitutes the Apple hook, disables the default GPU assembly path and links Accelerate.

It enables KLU. The instructions specify Homebrew Bison, Flex, SuiteSparse and libomp.
The script permits a build without OpenMP. The inherited `CUDSS` names do not indicate CUDA execution.

- [Selection and order](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h#L187-L245).
  The default minimum size is 3,000. The hook checks macOS 15.5.
  Automatic selection uses AMD below 500, MT-METIS with the 26 SDK and runtime, or METIS otherwise.
  The explicit MT-METIS override checks the SDK only. The hook warns on COLAMD and continues with automatic selection.

  Apple's order table excludes COLAMD for symmetric factorizations. That statement alone does not prohibit COLAMD for all LU implementations.

- [Real factors](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h#L373-L559).
  The hook copies column offsets to long integers. It refers to the original row indices and double values.
  It retries failed symbolic analysis with AMD. A full numerical factorization uses the symbolic object.
  Subsequent calls can refactor in place. A new right side alone needs only a solve.

- [Pivot recovery](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h#L826-L878).
  The normal real path starts without numerical pivots. On factor failure it can progress to SPP and then TPP.

  A new pivot mode requires new symbolic analysis. For invalid input, the hook requests a TPP tolerance of 0.1.
  Apple's [pivotTolerance](https://developer.apple.com/documentation/accelerate/sparsenumericfactoroptions/pivottolerance) page specifies a range of 0 to 0.5.
  Its note limits use of that field to symmetric algorithms.

  Both SDK headers describe the threshold parameter without that restriction.
  The LU selector establishes the pivot method. Check the effect of the numeric override separately.

  [Nonfinite output](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h#L1166-L1199)
  gets at most one stronger solve retry there. The hook can clear the vector and return failure.
  This does not guarantee a fresh KLU solve on every error. Reject all failed results.
  The [dispatch patch](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/patches/ngspice-47-cuda-cudss.patch#L4377-L4389)
  calls KLU if the hook declines analysis. A later factor failure can return `E_SINGULAR` directly.

- [Scale factors and updates](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h#L561-L825).
  The hook uses the Apple [numeric options](https://developer.apple.com/documentation/accelerate/sparsenumericfactoroptions) with a pivot override.
  I found no explicit [MC64](https://www.hsl.rl.ac.uk/catalogue/mc64.html) call or guarantee that Apple uses this method.
  MC64 can permute columns and scale rows and columns. A fill order solves a different problem.

  The fork applies two-sided power-of-two equilibration and one FP64 correction to the small Woodbury system.
  This is no evidence for mixed precision on the full circuit.

- [Reuse](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h#L881-L1159).
  L2-W stores basis responses for changed rows. A zero delta permits exact reuse.
  The optional Chord-Newton filter ignores small changes and checks their current error. Its default floor is zero.
  L2-K uses old LU factors as a right preconditioner for GMRES on the current system.

  The default relative target is `1e-8`. A poor contraction forces a refactor.
  The [work limits](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h#L247-L275) depend on elapsed time. This conflicts with deterministic work limits.

- [Complex batch](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h#L1215-L1397).
  The usual first choice is SPP. The hook factors once per frequency and solves several right sides together.
  It accepts complete matrices or an affine frequency model. It solves the ordinary transpose one column at a time for noise.

  The author reports a fault with several transpose columns on macOS 27.2.1. I found no independent confirmation.
  Check every column against a separate solve. A complex conjugate transpose changes this equation.

## Conditioning and the 1 mΩ claim

An ideal voltage source adds a current unknown. Its equation fixes the voltage difference.
The coefficient of its own current is zero. See [stamp](../../../src/spice_sim.cpp#L350).

This diagonal zero does not imply singularity. A small series resistance adds a large conductance, which can obscure smaller terms.
The condition number depends on the network, units, step size, norm and scale.

The [generator](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/bench/gen_pex_bench.py#L36-L87)
uses ideal sources, 50 mΩ anchors and grid resistors from 0.2 Ω in one direction.
The [resistor patch](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/patches/ngspice-47-cuda-cudss.patch#L18212-L18322)
can limit conductance to 1,000 S. Its default size threshold is 5,000, independent of the hook's 3,000.
The build script substitutes the Apple runtime check. The patch checks `NGSPICE_CUDSS` separately from `NGSPICE_ACCEL`.

A solver switch alone thus does not ensure identical models. Record `NGSPICE_CUDSS_RESMIN=0` for a comparison of the original circuits.

**Unverified.** I found no matrix set with condition estimates or FP32 LU experiment.
The repository gives no correction history or paired M5 Max times for the README claim.
The sources do not establish how often κ reaches 10⁸ or that 1 mΩ requires eight or more corrections.
Eight corrections alone do not establish a stall or a time penalty.

At κ = 10⁸, κ times the FP32 unit roundoff is about 5.96.
This removes a simple small-error assurance. It does not predict a correction count.
[Carson and Higham](https://eprints.maths.manchester.ac.uk/2629/1/paper.pdf) distinguish classical refinement from GMRES refinement and give sufficient conditions for convergence.

### Independent numerical check

I calculated one backward Euler step in Python on Windows. This is a small accuracy check only.
An ideal 1 V source drives a series resistor and a 1 pF capacitor to ground.
The initial capacitor voltage is zero. The step is 1 ns.

Let `g = 1/R` and `h = 0.001` in siemens.

After removal of ground, the variables are the two voltages and the source current.

```text
A = [ g   -g    1 ]    b = [ 0 ]    x = [     1     ]
    [-g   g+h   0 ]        [ 0 ]        [  g/(g+h)  ]
    [ 1    0    0 ]        [ 1 ]        [-gh/(g+h)  ]
```

I used the maximum absolute row sum for each factor of `κ∞ = ‖A‖∞ ‖A⁻¹‖∞`.
I rounded each LU and triangular solve operation to binary32. Partial row pivots kept the first row on ties.
I computed `b - Ax` in binary64, solved for the correction with the same factors and added it in binary64.

| R | Unscaled κ∞ | Absolute source current error before correction | After one correction |
|---|---:|---:|---:|
| 1 mΩ | 4,004 | 2.34e-5 A | 3.40e-12 A |
| 0.1 mΩ | 40,022 | 2.34e-5 A | 8.94e-12 A |

This example shows why the resistance alone cannot specify an iteration limit.
It does not reproduce the author's circuit. Large tests need the actual matrix, right side, scale factors, pivot policy, residual history and reference waveform.

## Benchmark audit

All times and waveform differences below come from the author. None establishes a HyperRoute speed ratio.
The Parallel summary calls both medium results end-to-end measurements.
It quotes wall time for AC and phase time for the transient.

The AC ratio from the printed times is 18.17 / 2.24, or about 8.11.
The transient wall times are 61.09 s and 4.15 s, or 14.72×. The 15.4× ratio excludes other phases.

- The [Apple hook](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h#L1202-L1206)
  returns `-1` for the LU nonzero count. The comparison script takes the fill count from KLU.
  Do not infer the size of the Apple factors from the published KLU counts.
  Apple gives the [minimum factor size](https://developer.apple.com/documentation/accelerate/sparseopaquesymbolicfactorization/factorsize_double)
  and the [workspace size](https://developer.apple.com/documentation/accelerate/sparseopaquesymbolicfactorization/workspacesize_double) in bytes.
  Delayed pivots can increase the actual storage requirement.

- The [comparison script](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/bench/bench_vs_local.py#L15-L25)
  takes the work directory as argument three and the environment as argument four.
  I checked all nine Accelerate calls with the Python syntax tree. They pass a dictionary as argument three.
  The script uses its text as the directory name and omits the environment override.
  Thus the published command cannot reproduce the tables in a fresh work directory.

- The comparison changes the executable, OpenMP, device evaluation, factor reuse and sometimes the model or step policy.
  The 839-row case stays on KLU. Its 1.30× ratio cannot measure Accelerate LU.
  For 14,119 rows, 59.21 / 3.84 gives 15.4× for the transient phase.

  The author reports 0.57 mV RMS on one output. The moderate mode gives 4.95 mV.

- For 35,575 rows, 524.17 / 9.35 gives 56.1× for the transient phase.
  The wall ratio is 542.42 / 10.23 = 53.0×.
  The [script](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/bench/bench_vs_local.py#L196-L217) extrapolates the KLU time from 0.25 ns to 1.8 ns.

  Commit `83c661a` updates only the README with full times. The moderate error of 5.82 mV also exceeds the 1 mV limit in item 405.
  Neither conservative RMS figure proves the 5 mV peak limit on all probes.

- The script compares two DC outputs and four magnitudes from one column of a four-port network.
  The AC cases report time. A zero difference in those magnitudes cannot prove complex phase or noise accuracy.
  The waveform check interpolates at 20 ps up to the shorter trace. It can miss a peak or an incomplete run.

- The [ASAP7 script](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/bench/bench_asap7_bsim4v5_macos.py#L177-L218)
  runs the local reference only through medium. It omits xlarge.
  Commit `2ae25e3` changes only the README. The 60,435-row claim of 357.4× comes from the moderate mode.
  I found no raw logs for that comparison, the corner sweep, NEON parity or the additional noise checks.
  The results do not isolate the effect of MT-METIS or of unified memory.

## Alternatives for Linux and Windows

The [SuiteSparse build guide](https://github.com/DrTimothyAldenDavis/SuiteSparse#readme) covers Linux and MSVC.
Use external reference runs only after a check of the version, build options and terms for each dependency.

| Option | Scope and decision |
|---|---|
| [KLU](https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/KLU/Doc/KLU_UserGuide.pdf), [LGPL-2.1 or later](https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/KLU/Doc/License.txt) | Circuit baseline via ngspice. It uses block triangular form and can use AMD or COLAMD. Section 5.11 warns that refactor keeps the pivot order. Check pivot growth and the true residual. Repeat with new pivots on failure. |
| [UMFPACK](https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/UMFPACK/Doc/UMFPACK_UserGuide.pdf), [GPL-2.0 or later](https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/UMFPACK/Doc/License.txt) | Unsymmetric multifrontal LU can serve as another reference for high fill. Measure memory and the cost of numeric factorization first. |
| [SuperLU_MT](https://github.com/xiaoyeli/superlu_mt/blob/master/README) | The [license](https://github.com/xiaoyeli/superlu_mt/blob/master/License.txt) lists three conditions. Pthreads or OpenMP can parallelize real or complex factorization. The triangular solves remain serial. Verify the compiler and BLAS on each host. |
| [CKTSO](https://github.com/chenxm1986/cktso/tree/98f4077568a56174737016e771aef624d6efe9dc) | The author supplies x86-64 binaries for Windows and Linux. The refactor step selects no new pivots. The [instructions](https://github.com/chenxm1986/cktso/blob/98f4077568a56174737016e771aef624d6efe9dc/license/readme.txt) require a key file. Do not assume redistribution rights or Apple silicon support. |
| [Eigen SparseLU](https://libeigen.gitlab.io/eigen/docs-nightly/classEigen_1_1SparseLU.html) | This supernodal solver supports real and complex matrices with separate analysis and factorization. It can supply another comparison. No local evidence justifies a new dependency. |
| [Panua PARDISO](https://panua.ch/pardiso/) | The vendor lists Linux, Windows and Mac. Access requires a license key. No dependency or redistribution proposal. |
| [Vulkan](https://github.com/KhronosGroup/Vulkan-Docs/blob/main/chapters/features.adoc#features-shaderFloat64) | The feature controls FP64 shader support. It does not supply a sparse solver. Item 405 covers this implementation and optional cuDSS. |
| Independent C++ CPU implementation | A portable reference can support general real and complex equations above the dense limit without an external runtime. Item 569 supplies this reference for all three systems. |

## Check against HyperRoute

I scanned the complete text of all 568 numbered sections and the item table at `4257e46dc`.
I searched `src`, `include` and `tools` for sparse LU, pivot and order methods, factor reuse, refinement, adjoints and solver names.
I checked the relevant code, tests and [earlier CUDA review](../ngspice-cuda-2026-12-25/NOTES.md).
The CUDA hook uses MC64 and a transpose storage convention. Neither establishes the behavior of the Apple hook.

| Items | Existing work and limits |
|---|---|
| 403, 406, 408 | [PEX](../../../src/pex_extract.cpp) uses dense moment matrices, a banded via solve and optional RC reduction. Leave the extraction, EMC checks and signal names intact. Do not add another passive reduction. |
| 404 | [Native MNA](../../../src/spice_sim.cpp#L297) limits the circuit to 1,024 unknowns. It already reuses dense factors at constant steps, checks each residual and solves the ordinary transpose for noise. External ngspice uses KLU or SPARSE for noise. [Tests](../../../tests/test_spice_sim.cpp) cover small circuits, failures and repeatability. |
| 210, 216, 405 | Keep hardware detection, the Metal mixed precision experiment on analytic strips, Vulkan transient LU, Krylov methods, Chord-Newton and CUDA in their current items. The separate item 405 draft at `c3ea8b4c8` uses symmetric factors for positive passive networks in `src/spice_gpu.cpp`. It does not remove the general MNA limit. |
| 343, 407 | [Rail impedance](../../../src/pdn_impedance.cpp) already evaluates the network. The base lacks `src/pdn_cavity.cpp`. I checked [train 21](https://github.com/lfarrand/hyperroute/blob/2a50b5dd8765a2fa8a1f0dbb659db87b5b683706/src/pdn_cavity.cpp) separately. It computes modes on at most 16 × 16 cells, solves a port system and calls `simulate_spice_pulse`. Keep its pulse convergence checks. LU does not replace an eigensolver. |
| 476, 478–480, 513 | Receiver checks, stored sweeps, optional network analyses, IBIS models and waveform metrics already have owners. Reuse these checks. Do not add a second user interface. |
| 554–556 | Preserve the charge law, measured impedance and thermal loss models. A change in differential capacitance invalidates numeric factors. A new source alone need not change them. |
| 515, 537–546 | Antenna checks, mesh connectivity, explicit field updates, ports, validation, radiation, sensitivity, restart and GPU kernels are separate work. No general LU step follows from an explicit field update. |
| 558–568 | Keep the cutout, mesh checks, three external solvers, passive model conversion, stress sweeps, regime selection, verification, pad checks and fixtures. Only the resulting linear circuit can use the new solver. External field solvers retain control of their matrices. |
| 45, 48, 96, 150–156, 324, 477 | [Thermal and DC analysis](../../../src/thermal_dc.cpp#L944) already uses sparse PCG with Jacobi or multigrid and a true residual check. Keep those methods for positive definite systems. General circuit matrices can be indefinite or nonsymmetric. |

**Deferred.** No measured HyperRoute workload yet justifies a Woodbury cache or old-factor GMRES.
The linear solver needs no new compact transistor model or NEON device engine.
First count distinct changed rows, fill, memory and refactors on actual sweeps. Keep all work limits independent of the clock.
The new [plan items](../../PLAN.md#569-solve-large-linear-circuits-with-sparse-cpu-factors) cover only the two gaps.
