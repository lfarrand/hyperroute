# Clean-Room Assessment of Accelerated SPICE Simulators

## Executive Summary

- **The headline result is real as a report, not an independently reproduced fact**: the author reports **290.5×** for one ASAP7 extra-large transient in conservative ngspice-accel mode, and **357.4×** in moderate mode, against single-threaded Homebrew ngspice-47 on the same M5 Max. Those figures are not general SPICE speedups. [7]
- **OpenYield is the important counterexample**: its 16×16 and 32×32 SRAM cases were slower with forced Accelerate LU than stock ngspice. The faster configurations route to KLU and use device parallelism; the later **2.00×** figure is for one 16×16 case versus Homebrew, not a 2× LU speedup. [4] [8]
- **Portable first, Apple optional**: build a deterministic CPU baseline for Linux, Windows, and macOS; treat Apple’s sparse solver as an optional macOS backend. `SparseFactorizationLU` requires macOS **15.5+**, while `SparseOrderMTMetis` requires **26.0+**. Apple warns that multithreaded sparse solving can produce differing results across runs. [6] [21] [22]
- **The two forks are not the same implementation**: Xyce-accel adds an Amesos2 backend, an L2-K iterative path and a BSIM4 OpenMP patch. Its own next-steps document lists **RCR and L2-W as future work**, not implemented Xyce features. [9]
- **Factorization is only one phase**: a 280k-node BeGAN operating-point case was reported as **92%–97% parsing**, despite a faster numeric factorization. Profile setup, device load, factorization, solves and convergence separately before optimizing. [5]
- **RCR is approximate dynamically**: the inspected inherited patch protects important nodes and applies guarded passive-RC condensation, but neither a universal waveform bound nor a general formal passivity proof was established. Retain a full-network reference and reject reductions that violate application-specific port, DC, frequency or transient limits. [24] [24]
- **License labels do not describe the complete binary**: Xyce-accel is GPL-3.0-or-later; the ngspice-accel repository is BSD-3-Clause, but ngspice and its dependencies include other licenses. A subprocess boundary helps modularity and provenance; it does not by itself settle distribution obligations. [6] [14] [30]

## Article, Provenance and Performance Claims

**The article argues for circuit-specific optimization, subject to the accuracy needed for that circuit—not that one accelerated solver is best for all circuits.** Its title translates as *Accelerating SPICE with Apple Accelerate.framework*. Published December 29, 2026, it describes the author’s work on OpenSUSI-MPW using the TR-1um open PDK, then inspiration from `kentaroy47/ngspice-cuda` and experiments with Gemini. The proposed Mac-native path combines FP64 sparse LU and MT-METIS with RCR, OpenMP, arena setup and L2-W/L2-K, rather than a direct CUDA-to-Mac-GPU port. The author then adapts the design ideas to Sandia’s Xyce and deliberately tests OpenYield as a less LU-dominated workload. The closing thesis contrasts the large test burden of improving a general-purpose SPICE with an engineer tailoring open-source EDA, assisted by AI, to a particular design while retaining required accuracy. This is the author’s judgment, not proof that generated patches are correct. [1] [1] [1]

The supported provenance is **context and inspiration, not a single verified code-inheritance chain**: OpenSUSI/TR-1um → article’s design context; ngspice-cuda → explicitly acknowledged inspiration and inherited patch techniques in ngspice-accel → design knowledge applied to Xyce-accel, which patches Sandia Xyce. OpenYield is a separate external workload, not a descendant of those forks. TR-1um is an Apache-2.0, NDA-free 1 µm CMOS PDK for an open IC-design flow, not a PCB simulation prerequisite. [7] [6] [40]

### First article figure: ngspice transient results

The table translates all six displayed rows. Times are seconds; the source labels the reference single-threaded Homebrew ngspice-47 and the two accelerated presets conservative and moderate. All are **author-reported**, on M5 Max/macOS 27.2.1. `N` is the reported matrix size. [2] [4]

| Circuit | N | Reference | Conservative | Moderate | Speedup: conservative / moderate |
|---|---:|---:|---:|---:|---:|
| Generic medium | 14.1k | 59.21 | 3.84 | 3.67 | 15.4× / 16.1× |
| Generic large | 35.6k | 524.2 | 9.35 | 8.86 | 56.1× / 59.2× |
| ASAP7 small | 6.7k | 30.49 | 1.84 | 1.37 | 16.5× / 22.3× |
| ASAP7 medium | 14.2k | 107.5 | 3.17 | 2.37 | 33.9× / 45.3× |
| ASAP7 large | 35.9k | 2,242 | 9.53 | 7.80 | 235.2× / 287.4× |
| ASAP7 extra-large | 60.4k | 5,456 | 18.78 | 15.26 | 290.5× / 357.4× |

The repository’s more precise extra-large figures are **5,455.50 s → 18.78 s**, with reported output RMS **5.19 µV** for conservative, versus **0.87 mV** for moderate. The author reports identical baseline/conservative step counts and no RCR in conservative; moderate removes 289 nodes. Neither a single output RMS nor an asserted identical trajectory establishes correctness for every node or circuit. [7]

### Second article figure: Xyce and ngspice

The figure’s seven rows are below. Xyce speedups compare its Accelerate path with **Xyce KLU**, not with ngspice; the latter column is a separate cross-simulator reference. Times are seconds. [3]

| Circuit | N | Xyce KLU | Xyce Accelerate | ngspice-accel | Xyce total / LU speedup |
|---|---:|---:|---:|---:|---:|
| BSIM4 medium | 14.1k | 53.72 | 6.44 | 4.71 | 8.3× / 16.3× |
| BSIM4 large | 35.6k | 403.48 | 10.43 | 8.34 | 38.7× / 75.4× |
| BSIM4 extra-large | 60.1k | 1,003.37 | 15.96 | 16.97 | 62.9× / 105.3× |
| ASAP7 small | 6.7k | 28.76 | 5.82 | 1.49 | 4.9× / 7.9× |
| ASAP7 medium | 14.2k | 77.87 | 7.06 | 2.51 | 11.0× / 19.9× |
| ASAP7 large | 35.9k | 833.34 | 16.43 | 7.56 | 50.7× / 90.1× |
| ASAP7 extra-large | 60.4k | 1,851.97 | 30.69 | 15.28 | 60.4× / 102.5× |

The figure notes native Xyce BSIM-CMG level 107 and **no RCR** for its ASAP7 runs; StrongARM decisions pass TT/FF/SS. The ngspice comparison uses OSDI, so it is not simply a controlled solver substitution within one simulator. [3] [6]

### The two OpenYield figures

The ngspice figure repeats the first table and adds 16×16: **13.75 s baseline, 10.44 s KLU+OpenMP auto fallback, 17.41 s pre-gate Accelerate**; and 32×32: **40.15, 32.45, 42.68 s**, respectively. Its parenthesized 1.67× and 1.32× figures compare post-gate with the slower pre-gate run, not with Homebrew. It also reports BeGAN `sky130_jpeg_irreg` factorization **91.1 → 31.7 ms** and analysis **0.703 → 0.372 s**; these are *not* full wall times. The Xyce figure likewise shows the fallback behavior, with stock Xyce **33.77 / 91.21 s**, pre-gate Accelerate **43.49 / 91.27 s**, and post-gate **33.29 / 85.27 s** for 16×16 / 32×32; the later optimized results are detailed below. [4] [4] [5]

## Xyce Accelerator Architecture and Benchmarks

**Xyce-accel is a macOS-specific integration into Xyce 7.10’s Trilinos solver stack, not a portable replacement for Xyce.** The repository declares GPL-3.0-or-later. Its release page identifies v0.2.1; the inspected main history ends at `a86c763a9d042ff926b13dbcdad7eb3666dea47f`, a documentation commit, with 17 visible commits. Record both the actual checkout and its dependency revisions; a release label alone does not identify a later main build. [6] [11]

The documented build uses Xyce `Release-7.10.0`, Trilinos `trilinos-release-16-1-0`, CMake, Ninja, GCC/gfortran, Open MPI, SuiteSparse, FFTW, OpenMP, bison and flex, with Apple clang and Accelerate. The report’s machine is an **18-core M5 Max, 64 GB, macOS 27.2.1**, with SDK 26.2; the author reports a Homebrew Open MPI 5.0.11 multi-rank exit problem. These are reported build/test conditions, not a Linux or Windows validation. [6] [6]

### Integration and numerical paths

* Stock Xyce exposes its linear solver abstraction in `src/LinearAlgebraServicesPKG/N_LAS_Solver.h`; its transient factory selects KLU, KLU2 and other solvers. There is **no `N_LAS_KLU.C` file in the inspected 7.10 linear-algebra directory**: `N_LAS_AmesosSolver.C` maps `KLU` to `Amesos_Klu`. KLU2 and Basker are separate Amesos2 choices; ShyLU is another native path. [15] [16] [17]
* The fork’s `patches/xyce-7.10-amesos2-accelerate.patch`, `patches/trilinos-16.1-amesos2-accelerate.patch`, and `src/amesos2/Amesos2_Accelerate_def.hpp` register the backend and select it from Xyce. Data are converted/gathered into CSC; a single-process fast path exists, while distributed input is gathered to a root for factor/solve and results are broadcast. This is **not a distributed Accelerate factorization**. [23] [18]
* `src/accelerate_amesos2_ctx.hpp` owns symbolic analysis, numerical factorization and same-pattern `SparseRefactor`, with pivot escalation from unpivoted through static and threshold partial pivoting on failures. Apple documents that refactor requires compatible structure. A direct CSC gather map replaces the earlier transpose-solve approach; the author reports **2.60 → 0.92 ms** per large-case solve and enables stale-LU right-preconditioned GMRES where a measured profitability estimate justifies it. It is not a proof of speedup or convergence on arbitrary matrices. [19] [19] [20] [6]
* Real transient and complex small-signal paths have separate code. An author-reported **101-point AC test** matches KLU in displayed magnitude and phase. The wrapper’s transpose/conjugate-transpose handling merits a dedicated complex nonsymmetric and adjoint test: inspected parameter declarations distinguish modes, while the solve call compresses nonzero flags to a transpose boolean. Do not infer full conjugate-transpose correctness from one AC plot. Explicit equilibration/scaling policy in the Accelerate path was not established; Xyce’s authors specifically leave KLU scaling investigation open. [19] [18] [18] [6] [9]
* Dispatch is material: default **minimum N 1,000** and estimated factor-storage/nnz **minimum fill 6.0** route small or low-fill cases to Amesos KLU. This is a heuristic for this implementation and machine, not a physical law. The KLU fallback enables `TrustMe` and refactorization with recovery to a full factorization under an `rcond` check. The author’s six-thread BSIM4 patch parallelizes `Master::updateState`, not every device or all Jacobian stamping. [23] [23] [5]

The fork contains L2-K and OpenMP device work, plus CSC gathering and dispatch thresholds. **RCR, arena setup, L2-W and parallel Xyce BSIM4 matrix stamping were not established as implemented**; the project explicitly lists RCR, L2-W and the latter stamping change as next steps. A tested KLU2 fallback was slower and used more RAM; disabling the KLU condition check failed. [9]

### Benchmark audit

For PDK-free CMOS transient tests, the reported Xyce KLU → Accelerate times are **53.717 → 6.442 s** medium, **403.482 → 10.426 s** large and **1,003.37 → 15.960 s** extra-large. RMS differences versus the selected KLU reference are **3.63e-9, 1.18e-9, 2.34e-10 V**, respectively; the medium comparison is against KLU2. Reported large and extra-large L2-K hit rates are **59.4% and 56.6%**. These are measured output comparisons, not a blanket error bound. [6]

The additional ASAP7 schematic case was **2.853 → 3.315 s** before small-matrix fallback. TT medium and extra-large Accelerate times were **7.06 / 30.69 s**; FF **7.51 / 33.20 s**, SS **6.70 / 27.30 s**. The six corner decisions passed, but model conversion and operating conditions remain part of the experiment. [6] [9]

All seven BeGAN DC operating-point cases are worth retaining because most do **not** speed up end-to-end. Xyce KLU → Accelerate wall seconds were: `ng45_dyn_reg` **0.381 → 0.420**; `asap7_aes_reg` **0.694 → 0.710**; `sky130_dyn_reg` **1.574 → 1.682**; `sky130_aes_irreg` **3.640 → 3.600**; `ng45_bp_reg` **5.309 → 5.495**; `sky130_jpeg_reg` **8.199 → 8.735**; `sky130_jpeg_irreg` **9.294 → 9.478**. The last uses **280,387** nodes and **5.45 million** reported KLU LU nonzeros. The report says Xyce-to-Xyce parity is zero at displayed precision; its table also lists up to **1e-8 V** in a parity column involving cross-simulator comparisons. These different comparisons should not be collapsed into an unconditional bit-exact claim. [5]

OpenYield 16×16 / 32×32 accelerated totals improve from **43.49 / 91.27 s pre-gate** to **33.29 / 85.27 s with KLU fallback**, then **21.19 / 62.67 s** with six-thread BSIM4 evaluation and KLU refactor. Against stock Xyce the latter are **1.59× / 1.46×**, while **2.05×** is the 16×16 comparison to the slower pre-gate run. Author-reported node RMS for the controlled last comparison is zero at printed precision. One thread sweep gives 32×32 **62.81 s at six threads** versus **74.46 s at 16**; changing thread counts and wait policies matters. [5] [5]

**Reproducibility limits:** datasets are external and not vendored; the exact OpenYield revision and full model-deck hashes are not pinned in the inspected report. Some sources report single runs rather than distributions. The OpenYield ngspice conversion uses `uic` and differs in operating-point/model timing: one cited sense-enable peak is **0.393 V versus Xyce’s 1.01 V**. Thus cross-simulator times are informative workload measurements, not validated equivalent waveforms. Controls, warm/cold state, thread policy, run-to-run variance and all-node error require independent verification. [5] [5] [41]

## ngspice Accelerator Architecture and Benchmarks

**The latest inspected main state is materially later than its first tagged release.** ngspice-accel v0.1.0 is tagged `fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e`; the inspected main history ends at `e0d76f73d5feee31775d9bd6ba7744e0f502a9d5`. Later commits add the fill gate, external benchmark reports and BSIM4 parallel stamping, including `5ad2cc95013273faad8555300a780a5bf91c2167`. These are snapshots of the visible history, not proof of future releases. The repository’s own license is BSD-3-Clause; inherited ngspice and CUDA-named patch material must be audited separately. [12] [13] [14]

The main Apple backend, `src/accelerate_klu_hook.h`, operates in IEEE-754 FP64 using Apple’s sparse LU, an ordering selection including MT-METIS where available, and pivot escalation on singular or non-finite results. Its symbolic factorization can be reused for numeric refactors; it has separate complex small-signal support. A default fill gate avoids Accelerate when estimated fill is low. The Apple implementation is **CPU sparse solving**, not evidence of GPU FP64 LU. The repository also describes ARM NEON SIMD8 BSIM4v5 work and OpenMP device evaluation; those claims apply to its tested model/build, not all device models or all platforms. [27] [27] [7]

**Factor reuse:** L2-W classifies changes to a matrix and uses cached partial-row Sherman–Morrison–Woodbury updates or exact zero-delta reuse; L2-K uses the previous LU as a right preconditioner for a short GMRES solve. Failure falls back to refactor. The source also has optional small-Jacobian filtering and a KCL gate—a chord-like approximation; the default zero floor should not be confused with enabling approximate chord updates. A small residual in the inner linear solve is not by itself a guarantee of unchanged Newton convergence or waveform. The reported OpenYield forced GMRES experiment achieved **87.5% linear hits** yet grew Newton iterations **5,127 → 15,346** and wall time **8.57 → 33.02 s**. [27] [27] [27] [27] [8]

**RCR:** two related artifacts should not be conflated. The standalone `bench/rcr_reduce.py` is an offline netlist reducer. The large inherited `patches/ngspice-47-cuda-cudss.patch` contains an in-memory setup pass. The latter protects ground, nodes touched by non-R/C devices, probes/initial conditions and other protected equations; optionally contracts very small resistances under path limits, then considers low-degree internal nodes using time-constant, fill and Elmore-related guards. Conductance star–mesh transformation preserves the resistive port behavior algebraically for valid positive conductances; a TICER-style redistribution approximates capacitive dynamics. Candidates are ordered by degree, time constant and node identifier. [25] [24] [24] [24] [24] [24]

With **`r_short=0`**, the code’s intended DC-exact mode avoids resistance-short contraction; frequency-domain settings cap the effective time-constant threshold using the highest analyzed frequency. This does **not** mean exact transient or AC response at arbitrary frequencies, a proven uniform error bound, or an independently demonstrated formal passivity certificate. Positive-component construction, DC equivalence, stability and multiport behavior still need testing. A short contraction can change DC IR drop. The inspected reduction code did not establish a wall-clock cutoff; separately, the solver’s runtime-measured profitability gates can affect numerical path selection and determinism. [24] [24] [27]

**Arena/setup:** the inherited patch uses paged COO allocation with **65,536-entry chunks**, parallel arrays and a counting-sort-based COO-to-CSC fast path instead of per-entry allocation. The CUDA upstream reports setup improvements and a cold-transient reduction in its own configuration, but an isolated large-netlist setup-time speedup for the Apple fork was not established. Do not transfer upstream GPU timings to this backend. [24] [24] [26]

The first release already reports the article’s **290.5× / 357.4×** ASAP7 extra-large result; it is not caused by the later OpenYield stamp patch. The later state routes low-fill SRAM back to KLU and adds deterministic-order gather-by-destination BSIM4 stamping. In the author’s controlled eight-thread tests, 16×16 changes **7.81 → 6.87 s**, and 32×32 **29.00 → 25.33 s**, with reported RMS differences **2.25e-11 / 2.24e-12 V**. The resulting **2.00× / 1.59×** comparisons are versus Homebrew. Bypass was rejected for increasing Newton iterations and slowing the large case; it is not a validated dormant-cell optimization here. [7] [8] [8] [8]

## OpenYield and Device-Bound Simulation

**OpenYield is an IC SRAM and yield benchmark, not a representative generic PCB workload.** Its repository is Apache-2.0 and describes transistor-level **6T and 10T SRAM**, distributed parasitics, peripheral circuits, DC/transient simulation, yield analysis and transistor-sizing optimization. Its associated paper is *OpenYield: An Open-Source SRAM Yield Analysis and Optimization Benchmark Suite*, DOI 10.1109/ICCD65941.2025.00030. The current repository describes per-device `vth0`, `u0` and `voff` variation. Its equivalent-cell modes trade detail for speed; **mode 0 keeps the full array** and is the reference for the cited comparison. A reduced mode is not automatically valid for array-wide yield tails. [32] [10] [33] [34]

The author characterizes the workload as having many inactive cells and expensive model expansion. The source supports the general topology but does **not** quantify the fraction of dormant devices or isolate model-expansion time for the article’s runs. For the measured full 6T arrays, KLU fill-in was **5.1% / 17.0%** of input nonzeros at 16×16 / 32×32, while the Accelerate symbolic factor-storage estimate was approximately **2.81–2.85×** input storage. These are **different metrics**, not contradictory percentages. At 32×32, ngspice’s pre-gate load was **20.86 s** on stock versus **10.62 s** accelerated, but factor-and-solve was **12.49 versus 25.25 s**. Device parallelism helped while forced Accelerate LU lost; a KLU fallback retained the former benefit. The large RC-PEX example instead spent **99.4%** of baseline transient time in factorization and had **26.47 million** LU nonzeros. [5] [7]

A phase-level profile should count parse, hierarchy/model expansion, matrix construction, device evaluation, stamping, symbolic analysis, numeric factor/refactor, triangular solves, Newton iterations, rejected steps and output. For setup-bound work, use flat, indexed connectivity and bulk allocation; deduplicate **immutable** model cards only when scope, parameter values and per-instance variation remain distinct. For device-bound work, batch identical model/version evaluations in a structure-of-arrays representation and gather stamps in a stable order. These are clean-room design approaches, not a claim that every simulator’s compact model is safe to vectorize. The fork’s destination-sorted gather and the upstream CUSPICE device-evaluation work provide examples, not correctness guarantees for a new implementation. [8] [42]

Latency insertion and related partitioned methods are established research alternatives for suitable circuit structures; they are not equivalent to blindly skipping inactive transistors. A safe dormant-subcircuit experiment must track all boundary voltages, currents, charge and state changes, wake on inputs or time events, and validate against a no-bypass run. The fork’s own bypass regression is counterevidence to assuming this optimization helps. For passive interconnect, TICER, PRIMA and SPRIM literature offer independent reduction frameworks; select a method based on its actual assumptions, ports and passivity properties rather than treating a project label as proof. [37] [38] [39] [8]

## Portable Clean-Room Engineering and Verification

**Recommended architecture:** a local, offline deterministic circuit representation and solver interface with a portable CPU baseline, fixed input serialization, stable node and stamp ordering, and selectable backends. Use independent clean-room specifications and tests; do not copy upstream implementation. Record source provenance separately from requirements and have reviewers who did not transplant code validate it. Run untrusted netlists and optional reference simulators in resource-limited child processes with no network dependency. Pin executable versions, netlist/model hashes, configuration, compiler, CPU/ISA, OS/SDK, thread settings and seeds in each result manifest.

For a reference backend, KLU is directly relevant to circuit matrices, but its license is **LGPL-2.1-or-later**, with AMD/COLAMD/BTF dependencies whose individual licenses matter. Trilinos defaults to BSD-3-Clause except package/file-specific terms; ngspice’s own COPYING lists modified BSD as the principal license but also LGPL, MPL and other exceptions. Xyce is GPL-3.0 and Xyce-accel GPL-3.0-or-later; OpenYield and TR-1um are Apache-2.0. Obtain advice on the exact combined distribution, dynamic/static linking, notices, source obligations, subprocess protocols and Apple SDK terms; a subprocess is an engineering boundary, **not a legal safe harbor**. The exact Open MPI, OpenMP runtime, METIS and installed model licenses were not fully audited here. [28] [29] [30] [31]

Sandia’s Xyce is a separately developed SPICE-compatible simulator supporting DC, transient, AC, noise, harmonic balance, model reduction, and direct/adjoint sensitivity analyses; it supports MPI and optional solver configurations. It is useful as an optional, pinned, process-isolated reference **alongside ngspice**, not a proof that either engine is a golden oracle. Align models, initial conditions, analysis settings, output interpolation and units before comparing. Xyce’s own user guide distinguishes serial KLU from parallel solver options. [36] [35] [35]

For repeatability, offer two explicit modes: **strict** fixes thread counts, scheduling, ordering, backend and algorithm-selection policy; **performance** permits adaptive or threaded algorithms and records them. Apple documents that its default multithreaded sparse solver can produce different answers across runs and recommends `VECLIB_MAXIMUM_THREADS=1` for deterministic behavior. That is not a promise of bit-identical output across compilers, OS releases, CPUs or backends. The forks’ measured-time `R_est` and profitability gates can choose different paths on repeated runs; disable or freeze those decisions in strict mode. Fixed OpenMP scheduling alone cannot guarantee reproducible floating-point reductions. The Xyce report itself records **2.43e-9 V** between two nominally identical serial runs in one test. [22] [19] [27] [5]

### Proposed acceptance and kill gates

These are **engineering starting points**, not published guarantees or universal industry tolerances. Define tighter limits from each product’s voltage, current, timing and frequency budget before accepting a result. Compare the same circuit, model, initial conditions and analysis; assess complete port waveforms and event timing, not just one RMS value. Verify the reference with analytic circuits and a second engine where practicable.

| Technique | Proposed verification | Falsification / kill condition |
|---|---|---|
| Portable direct solve and refactor | Check true scaled residual `||Ax−b||/(||A||||x||+||b||)` ≤ **1e-10** on well-conditioned tests, and against a trusted direct solve; include singular, badly scaled, changed-pattern and pivot-recovery cases. | Non-finite answer, wrong structural reuse, unreported singularity, or residual beyond the chosen condition-aware bound: refactor/reorder or fail explicitly. |
| Strict reproducibility | Repeat identical jobs at least **30 times**, hash serialized outputs and solver decisions; vary launch order and machine load. Separately compare Linux/Windows/macOS numerically. | Any same-build strict-mode hash mismatch or undocumented algorithm switch; cross-platform mismatch beyond the approved numeric envelope. |
| L2-W / GMRES / chord | Check the **true current-matrix residual**, KCL and Newton convergence; compare all selected port waveforms and accepted/rejected steps with direct refactor. Start at 1e-10 relative linear residual or stricter if circuit tolerances require it. | Residual or KCL failure, changed pass/fail decision, iteration inflation that erases end-to-end gain, or no safe automatic full-factor fallback. Disable approximate chord by default. |
| RCR and passive model reduction | Preserve every declared terminal, source, probe and state boundary. Test DC transfer/IR drop, port admittance over the declared band, transient edges, charge and nonnegative energy; use structural passivity checks or a justified certificate where applicable. Initial screening: port voltage error ≤ **max(10 µV, 0.05% of specified full scale)** and application-specific tighter rail limits. | Any lost terminal, active/passivity violation, unacceptable DC shift, instability, out-of-band use or waveform/edge error beyond the signed-off budget. Restore original network. |
| SoA, OpenMP and gather stamping | Compare every device current, charge, Jacobian entry and assembled RHS with scalar evaluation over model corners, including limiting and exceptional values; race-test and verify stable summation order. | Races, shared mutable model corruption, missed state transitions, nondeterministic strict-mode results, or total runtime regression on the target workload. |
| Arena, flat setup and model deduplication | Compare canonical expanded topology, per-instance parameters and initial states; benchmark cold parse/setup and peak memory with fixed decks, including parameter overrides and Monte Carlo. | Aliased mutable model state, reordered semantics, changed random samples, increased memory beyond budget or no end-to-end gain. |
| Latency / dormant-cell bypass | Include worst-case switching, weak feedback, charge storage and wake-up events; compare outputs, currents and event times with bypass disabled. As a trial gate, edge-time error ≤ **0.1%** or the tighter design budget. | Missed wake-up, incorrect state/charge, pass/fail or yield-tail change, extra iterations that negate the speedup, or lack of a conservative wake condition. |
| Optional Apple backend | Test real and complex nonsymmetric systems, `A`, transpose and conjugate-transpose operations, all supported order/pivot paths and SDK availability. Compare against portable solver under fixed threads. | Unsupported OS, failed pivot recovery, unacceptable residual or waveform difference, or inability to reproduce strict-mode results. Fall back to the portable backend. |

For multiport AC tests, a reasonable **initial** screening threshold is complex relative error **1e-5**, with a separately defined absolute floor near zero. For PDN, set absolute voltage and current limits from the available IR-drop budget; **10 µV is not automatically suitable**. For SRAM, compare read/write pass decisions and yield distributions under identical seeded per-device samples; matching one nominal waveform does not validate rare-event yield. Report both median and spread over repeated end-to-end runs, plus cold setup, peak memory, all solver settings and failure counts. [5] [10]

## Synthesis

Across **portability**, Apple Accelerate is a useful optional macOS experiment but cannot be the only backend for a Linux/Windows/macOS toolkit. Across **workload structure**, fill-heavy, repeated RC-PEX solves benefit most in the author’s measurements, while SRAM favors device evaluation plus KLU fallback and one-shot PDN can be dominated by parsing. Across **assurance**, strict deterministic execution, port-level accuracy and license provenance matter more than a favorable isolated factorization time. [6] [5] [5]

**Prioritize** a portable, auditable baseline and phase profiler; then stable bulk setup and model-safe device batching. Add factor reuse only with residual checks and unconditional safe fallback. Introduce passive RC reduction only behind explicit port, band, DC and error contracts. Treat SIMD, dormancy bypass and Apple dispatch as benchmark-driven optional features with kill switches. Keep Xyce and ngspice as independently versioned external references, not code donors or interchangeable truth sources.

**Unresolved evidence:** no independent execution of the article’s benchmarks was performed for this report; the exact benchmark dataset revisions, complete build manifests and full statistical distributions were not established. The precise Apple-backend scaling behavior, complex conjugate-transpose edge cases, formal RCR error/passivity guarantees, isolated Apple arena setup speedup, and fraction of dormant OpenYield cells remain open. AI-assisted provenance increases the importance of independent code review, numerical tests and licensing review; it does not establish either a defect or correctness by itself.

## References

1. *Apple Accelerate.framework による SPICE 高速化｜jun1okamura*. https://note.com/jun1okamura/n/n7e5442a74fbd
2. *assets.st-note.com*. https://assets.st-note.com/img/1798503562-gTFM4sdUrKZ0quyDGXRbL1Hx.png?width=1200
3. *assets.st-note.com*. https://assets.st-note.com/img/1798517055-Pbjud2CaGlornpE5mNBRvXQh.png?width=1200
4. *assets.st-note.com*. https://assets.st-note.com/img/1798518189-XPdBh2oet6jsNrF9pyx1DVJ3.png?width=1200
5. *Xyce-accel/docs/step5_began_and_openyield.md at main · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/blob/main/docs/step5_began_and_openyield.md
6. *GitHub - jun1okamura/Xyce-accel: Native Apple Silicon (Accelerate FP64 LU) Amesos2 sparse solver backend for Xyce 7.10.0 on macOS — zero CUDA · GitHub*. https://github.com/jun1okamura/Xyce-accel
7. *GitHub - jun1okamura/ngspice-accel: Native Apple Silicon (Accelerate FP64 LU + ARM64 NEON BSIM4v5) accelerator for ngspice-47 on macOS — zero CUDA · GitHub*. https://github.com/jun1okamura/ngspice-accel
8. *ngspice-accel/docs/began_openyield_benchmarks.md at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/docs/began_openyield_benchmarks.md
9. *Xyce-accel/docs/step6_lessons_and_summary.md at main · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/blob/main/docs/step6_lessons_and_summary.md
10. *GitHub - ShenShan123/OpenYield: This project is a open-source yield analysis for SRAM circuits · GitHub*. https://github.com/ShenShan123/OpenYield
11. *Commits · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/commits/main/
12. *Commits · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/commits/main/
13. *Releases · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/releases
14. *ngspice-accel/LICENSE at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/LICENSE
15. *Xyce/src/LinearAlgebraServicesPKG/N_LAS_Solver.h at Release-7.10.0 · Xyce/Xyce · GitHub*. https://github.com/Xyce/Xyce/blob/Release-7.10.0/src/LinearAlgebraServicesPKG/N_LAS_Solver.h
16. *Xyce/src/LinearAlgebraServicesPKG at Release-7.10.0 · Xyce/Xyce · GitHub*. https://github.com/Xyce/Xyce/tree/Release-7.10.0/src/LinearAlgebraServicesPKG
17. *Xyce/src/LinearAlgebraServicesPKG/N_LAS_AmesosSolver.C at Release-7.10.0 · Xyce/Xyce · GitHub*. https://github.com/Xyce/Xyce/blob/Release-7.10.0/src/LinearAlgebraServicesPKG/N_LAS_AmesosSolver.C
18. *Xyce-accel/src/amesos2/Amesos2_Accelerate_def.hpp at main · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/blob/main/src/amesos2/Amesos2_Accelerate_def.hpp
19. *Xyce-accel/src/accelerate_amesos2_ctx.hpp at main · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/blob/main/src/accelerate_amesos2_ctx.hpp
20. *SparseRefactor(_:_:) | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparserefactor(_:_:)-8vrf5
21. *SparseOrderMTMetis | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparseordermtmetis
22. *Sparse Solvers | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparse-solvers-library
23. *Xyce-accel/patches/xyce-7.10-amesos2-accelerate.patch at main · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/blob/main/patches/xyce-7.10-amesos2-accelerate.patch
24. *Ngspice 47 Cuda Cudss*. https://github.com/jun1okamura/ngspice-accel/raw/refs/heads/main/patches/ngspice-47-cuda-cudss.patch
25. *ngspice-accel/bench/rcr_reduce.py at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/bench/rcr_reduce.py
26. *ngspice-cuda/CHANGELOG.md at v1.4.0 · kentaroy47/ngspice-cuda · GitHub*. https://github.com/kentaroy47/ngspice-cuda/blob/v1.4.0/CHANGELOG.md
27. *ngspice-accel/src/accelerate_klu_hook.h at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/src/accelerate_klu_hook.h
28. *SuiteSparse/KLU at dev · DrTimothyAldenDavis/SuiteSparse · GitHub*. https://github.com/DrTimothyAldenDavis/SuiteSparse/tree/dev/KLU
29. *Trilinos/LICENSE at master · trilinos/Trilinos · GitHub*. https://github.com/trilinos/Trilinos/blob/master/LICENSE
30. *ngspice/ngspice/COPYING*. https://github.com/ngspice/ngspice/blob/master/COPYING
31. *GitHub - Xyce/Xyce: The Xyce™ Parallel Electronic Simulator · GitHub*. https://github.com/Xyce/Xyce
32. *OpenYield/LICENSE at main · ShenShan123/OpenYield · GitHub*. https://github.com/ShenShan123/OpenYield/blob/main/LICENSE
33. *: An Open-Source SRAM Yield Analysis and Optimization Benchmark Suite*. https://arxiv.org/html/2508.04106
34. *OpenYield/sram_compiler/equivalent_modeling/README.md at main · ShenShan123/OpenYield · GitHub*. https://github.com/ShenShan123/OpenYield/blob/main/sram_compiler/equivalent_modeling/README.md
35. *SANDIA REPORT Xyce Parallel Electronic Simulator Users’ Guide, Version 7.9*. https://xyce.sandia.gov/files/xyce/Xyce_Users_Guide_7.9.pdf
36. *About Xyce – Xyce*. https://xyce.sandia.gov/about-xyce/
37. *https://ieeexplore.ieee.org/document/5954162*. https://ieeexplore.ieee.org/document/5954162
38. *http://ieeexplore.ieee.org/document/712097*. http://ieeexplore.ieee.org/document/712097
39. *http://ieeexplore.ieee.org/document/1382547*. http://ieeexplore.ieee.org/document/1382547
40. *GitHub - OpenSUSI/TR-1um*. https://github.com/OpenSUSI/TR-1um
41. *Xyce-accel/bench/bench_openyield.py at main · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/blob/main/bench/bench_openyield.py
42. *The revolutionary NGSPICE on CUDA Platforms*. https://www.mos-ak.org/venice_2014/publications/T_2_Lannutti_MOS-AK_2014.pdf
