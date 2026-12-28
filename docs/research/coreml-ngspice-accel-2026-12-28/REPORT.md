Parallel CLI `ultra` · 28 December 2026 · [trun_a9856c0370424028a674a1cbfd9359fc](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028a674a1cbfd9359fc)

# Offline HyperRoute Acceleration and Reliability Assessment

## Executive Summary

- **Keep the existing CPU reference authoritative**: Accelerate sparse LU is an optional comparison, not a replacement for portable FP64 verification. Apple exposes LU from **macOS 15.5** and MT-METIS from **26.0**. [7] [8]
- **Treat Metal as a proposal engine**: Metal shading language has no `double`; MPS does have a **dense**, pivoted LU, but the reviewed Apple interfaces do not establish a built-in FP64 sparse direct LU. [9] [10]
- **Do not assume identical routes**: CPU DRC proves legality, not equality to the reference route. Identical output requires identical discrete decisions or complete, deterministic exact rescoring.
- **Fork speedups are author-reported, not HyperRoute results**: the **56.1×** large transient result uses different binaries and threading; the fork reports tests on **M5 Max / macOS 27.2.1**, not M1–M4 or macOS 15/26. [1] [1]
- **Audit a concrete failure path before reuse**: the fork’s GMRES treats a non-finite right-hand-side norm as a successful zero solution; its convergence path also uses a recurrence estimate without a final explicit true-residual check. These are source observations, not a reproduced production failure. [2] [2]
- **Start local learning with retrieval**: approved, versioned circuit examples and corrections are easier to inspect, revoke and roll back than model-weight updates. Apple’s documented update formats do not establish general LLM adapter training support. [29] [30]
- **Prove offline behavior**: bundle or explicitly provision models and dependencies, deny network access, and test a cold cache. The fork’s build script otherwise downloads ngspice when its tarball is missing. [4]

## Hardware and macOS compute choices

**Takeaway:** choose by measured workload and installed memory, not by chip generation or an advertised GPU/ANE capability. The table gives representative **Max** configurations, not performance measurements. Capacity is unified and shared with macOS and other workloads.

| Max generation | Maximum CPU / GPU cores | Maximum unified memory; advertised bandwidth | Practical implication |
|---|---:|---:|---|
| M1 Max | 10 / 32 | 64 GB; 400 GB/s | Establish the lower-end Apple-silicon baseline. [11] |
| M2 Max | 12 / 38 | 96 GB; 400 GB/s | More capacity and cores, but the same bandwidth ceiling as M1 Max. [12] |
| M3 Max | 16 / 40 | 128 GB; **300 or 400 GB/s**, configuration-dependent | Record the exact SKU; the smaller CPU/GPU version has less bandwidth. [13] |
| M4 Max | 16 / 40 | 128 GB; up to 546 GB/s | Test dense and memory-bound work separately. [14] |
| M5 Max | 18 / 40 | 128 GB; **460 or 614 GB/s**, configuration-dependent | GPU Neural Accelerators are distinct from the Neural Engine; neither implies FP64 GPU LU. [15] [42] |

Apple maps M1–M5 to GPU families Apple7–Apple10 and lists Metal 4 across those families. Metal 4 is a **macOS 26-era API**, not a hardware upgrade to older chips; check the actual device and feature. Apple lists the M1–M5-era MacBook Pro models for macOS 26, but its macOS 15 compatibility list does not include M5 Max machines. Test only supported hardware/OS combinations, not a presumed full Cartesian matrix. [16] [17] [18]

**CPU facts.** Accelerate BLAS/LAPACK targets dense linear algebra; vDSP includes FP64 vector operations, convolution and transforms. They are useful for dense local blocks, filters and spectral work, not automatic replacements for sparse circuit LU. On macOS 26, Apple documents newer LAPACK 3.12 interfaces and optional ILP64; lock headers, macros and integer ABI across builds. [43] [44] [45]

**OS gates.** `SparseFactorizationLU` is available on **15.5+**, not 15.0–15.4; `SparseOrderMTMetis` is **26+**. Apple says its default LU uses threshold partial pivoting, while unpivoted and supernode-pivoted variants are separate choices. [7] [8] [7] Apple’s general symbolic-options page describes COLAMD for unsymmetric defaults, whereas its MT-METIS page specifies MT-METIS for LU and warns defaults can change. Explicitly select and log the ordering rather than assuming either description applies identically to every release. [46] [8]

**Metal facts and experiment.** Apple’s Metal specification excludes `double`. MPS matrix LU computes dense `PA=LU` with row pivoting; it is not evidence of sparse FP64 `PAQ=LU`. The fork’s stronger hardware/no-sparse-solver statement remains an author claim. Metal FP32 dense matrices, grids and stencils are experiment candidates; benchmark packing, dispatch, synchronization and validation, not just kernel time. Shared memory avoids a discrete PCIe transfer but does not remove copies or synchronization. [9] [10] [41]

## Core ML deployment and offline learning

**Takeaway:** use Core ML for optional prediction and ranking, never as a source of routing truth. Its compute choices are permissions, not placement guarantees. MLComputeUnits offers CPU only, CPU+GPU, CPU+Neural Engine, and all available units. There is **no ANE-only guarantee** in these options; CPU+ANE excludes the GPU and is available from **macOS 13**. [19] [20]

MLComputePlan, available from **14.4**, reports anticipated supported/preferred devices and estimated costs per operation; it is not a trace proving actual execution. Compare all four permitted configurations on each target, and use Instruments/Xcode performance evidence as well. [21] [22]

MLTensor and MLState require **macOS 15+**. MLTensor is a Swift structure for ML-oriented tensor operations, not an FP64 sparse solver; a C++/Objective-C++ CLI needs a Swift bridge if it adopts that interface. MLState can retain prediction state such as a KV cache; it is **not persistent model learning**. Allocate/reset state per independent session and do not access it while a prediction is in flight. [23] [6]

**Packaging.** Convert a supported PyTorch or TensorFlow model with coremltools, explicitly pinning converter, source weights, tokenizer, precision, shapes and minimum target. ML Program packages require **macOS 12+** and use `.mlpackage`; compile to `.mlmodelc`, then load it through Core ML’s Objective-C API from a small Objective-C++ boundary. Keep the C++ core independent and ship an explicit CPU-only mode. Model compilation/specialization and cached loads should be timed separately. [24] [25] [26]

**Compression experiment.** Evaluate FP16 against weight quantization, palettization and pruning on the actual model and target. Weight-only compression primarily changes stored weights; it does not by itself establish integer execution or a latency gain. Apple notes that activation quantization can slow CPU/some GPU paths and that macOS 15 adds per-block quantization. Evaluate size, cold load, resident memory, latency, model quality and exact downstream decisions. [27] [28] [47]

**Learning options.** Prefer an immutable local model plus an approved, locally indexed library of verified subcircuits, constraints and corrections. Retrieval can cite and remove a particular example; it does not itself change model weights. An offline adapter or weight update is a later experiment: MLUpdateTask exists from **macOS 10.15**, but requires a deliberately updatable compiled model. Apple’s format reference lists specific neural-network and nearest-neighbor types; do **not** assume an arbitrary converted ML Program LLM or LoRA adapter is trainable through that API. Another explicitly licensed local training stack would need its own compatibility and offline proof. [31] [29] [48]

For either option, require per-project opt-in and access controls, license and approval records, source revision, example hash, circuit context, test results and correction history. Treat retrieved text as untrusted data, not instructions. Hold out entire projects, time periods and circuit families to measure retrieval usefulness, false recommendations, privacy leakage and regressions. Removal must purge source, indexes, caches and backups according to policy; deleting an example does not reliably remove its influence from trained weights. Maintain immutable baseline artifacts, signed or hashed releases, reproducible datasets, rollback and a tested rebuild/retraining procedure. Never implicitly fetch weights, tokenizers, adapters or examples.

## PCB workload fit and validation

**Takeaway:** acceleration is useful only where the cost of a complete, reference-equivalent decision is lower. CPU validation of a GPU or ML proposal can establish legality, but not equivalence to the route the original search would have chosen.

| Workload | Candidate acceleration | Required acceptance and limiting risk |
|---|---|---|
| Congestion and routability | Metal grid binning, density maps, batched feature extraction; optionally Core ML prediction | Use as a hint or conservative bound. CPU recomputes authoritative costs; compare congestion and chosen decisions, not merely prediction error. |
| Pin escape | Parallel candidate generation and obstacle grids | CPU checks exact geometry, layer, via, clearance and stable tie order; missing a candidate can change the route. |
| Placement | Batched density, wirelength or learned scoring | For identical placement, preserve candidate set and exact ranking; quantized surrogate rankings alone cannot guarantee it. |
| Part/net classification | Local Core ML or retrieval suggests labels and constraints | Explicit user approval and deterministic rules resolve conflicts; measure false negatives on held-out projects. |
| EM / FDTD | Metal FP32 tiled stencil and batched field screening | Compare to FP64 CPU and trusted references; test boundaries, material interfaces, time step, mesh convergence and accumulated phase/error. |
| Thermal | Metal stencil or dense reduced-order screening; CPU FP64 reference | Calibrate materials, heat sources and boundary conditions; compare mesh convergence and temperature margins. |

For an **identical-route** experiment, freeze board input, rule deck, candidate enumeration, net order and seed. Preserve the reference’s exact integer geometry and a stable total order for all ties. Either use GPU/ML only for work that cannot change that order, or prove that pruning bounds retain every candidate that might win and exactly rescore the survivors on the CPU. Otherwise, run the reference path and report a different route as such. Compare canonical serialized geometry, vias, net connectivity and a route hash; separately run full CPU DRC. DRC success alone is not a parity test.

For physical screening, FP64 agreement is necessary but not proof of physical correctness. A conventional explicit FDTD update has a CFL stability restriction, while numerical dispersion and material interfaces require resolution studies. Calibrate against known structures and an independent solver or measurement; define uncertainty bands and do not label screening as signoff. [32] [33]

GPU wavefronts require deterministic frontier construction, stable compaction and explicit barriers between dependent passes. Quantize or exactly recompute decision-affecting scores; asynchronous atomics and floating-point reductions can alter ties. On Apple silicon, shared Metal resources still require CPU/GPU synchronization, and Metal 4 resource hazards require explicit coordination. Record transfer, format conversion, launch, wait and CPU-verification time in every result. [41] [34]

## Fork audit and numerical risk

**Takeaway:** the useful new ideas are guarded **low-rank and stale-factor reuse**, not another basic LU implementation. The audited repository revision is **`fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e`**. The observations below refer to that revision, not a moving branch. [49]

**Source facts.** The pinned Accelerate hook, lines 518–558, passes FP64 CSC data to Accelerate and reuses a symbolic factorization and factor storage for refactoring. It snapshots matrix values with a copy; the index array is also widened once, and the solve copies the RHS. Unified memory is therefore not a claim of zero application copies. [2] [2] [2]

The pivot and reuse path, lines 826–878, escalates from unpivoted to supernode-restricted and threshold pivoting after factorization failure, attempts a cached partial-row Woodbury update, and may try stale-LU right-GMRES. Failure of the acceleration attempt can trigger a fresh refactor; the examined factor branch returns singular after exhausted latching rather than itself retrying KLU. Implement an explicit, tested reference-solver fallback and preserve the original matrix and RHS. Algebraically exact Woodbury formulas still incur roundoff; GMRES is tolerance-based, despite the README’s “exact” label. [2] [2] [2]

**Specific guards to add.** In lines 907–913, zero and non-finite RHS norms take the same successful zero-output branch. A finite RHS can also overflow the naive sum of squares; very small values can underflow it. Reject non-finite input, use a scaled norm, distinguish an actually zero vector, and test the caller’s status propagation. In lines 992–1023, the accepted GMRES result is based on its recurrence estimate and finiteness check, without recomputing the final true residual there. Independently check FP64 normwise and componentwise backward error, stagnation and physical KCL before acceptance. [2] [2]

The ordering selection, lines 216–237, has a runtime availability check on the automatic MT-METIS path, but an explicit MT-METIS environment selection is only compile-time guarded. Test and guard that selection on macOS 15. Apple recommends comparing AMD and nested dissection rather than assuming MT-METIS wins. [2] [8]

**BTF and reuse experiments.** KLU uses maximum-transversal/BTF decomposition and typically AMD ordering for circuit matrices. Compare KLU’s whole pipeline against Accelerate with AMD, METIS and MT-METIS, including symbolic cost and repeated numeric solves. A BTF-informed hybrid is a *new experiment*, not proof the fork uses BTF internally: correctly preserve row/column permutations, off-diagonal block coupling and back-substitution. Cache Jacobian structure only while topology, stamp pattern and dimensions remain unchanged; invalidate on topology/model changes. Test low-rank updates only when the actual matrix delta qualifies and the small update system is well conditioned; otherwise refactor. [35] [2] [36]

**Author claims, not independently reproduced.** The pinned README, lines 13–17, claims RC-PEX condition numbers of at least **10⁸**, ideal-voltage-source zero diagonals, sub-milliohm stubs and **8+** FP32-LU/FP64-refinement iterations at **1 mΩ** on M5 Max. The inspected repository source and benchmark inventory do not provide a reproducible mixed-precision run establishing that number. Zero diagonal is not necessarily a singular matrix: matching/permutation and numerical pivoting matter. Condition numbers depend on scaling and norms; do not generalize the number to all boards. [50] [51] [52] [35]

FP32 unit roundoff is approximately **5.96×10⁻⁸**; a condition number near **10⁸** makes the usual sufficient convergence condition for straightforward refinement unfavorable, but does not prove every case fails. More sophisticated GMRES refinement can succeed in cases where ordinary refinement fails, at extra cost. Test it only as optional research: sweep original and equilibrated matrices, zero diagonals and resistance values below/at/above 1 mΩ, without silently clamping stubs. Capture conditioning estimates, pivots, true residuals, forward error against a stronger reference, iterations, failures, total time and fallback frequency. [38] [39]

The author also reports a complex multi-RHS transpose issue on macOS 27.2.1 and uses per-column transpose solves. Treat this as a version-specific report, not an established Apple defect; independently test normal and transpose/adjoint multi-RHS results on each supported OS. [50] [2]

## Benchmark and release gates

**Takeaway:** the current repository measurements motivate experiments but do not isolate a solver speedup. For the 35,575-equation transient, the author reports **524.17 s versus 9.35 s** analysis time, with **14.7 µV** output RMS difference in conservative mode. The baseline is Homebrew KLU without OpenMP; the accelerated build combines ordering, threading and reuse. The author’s 60,435-equation ASAP7 case reports **5,455.50 s versus 18.78 s** conservative, but also a very different KLU fill profile and substantial stale-factor reuse. Neither result establishes HyperRoute or M1–M4 performance. [1] [1] [1]

The pinned benchmark, lines 15–75, defaults OpenMP to eight threads, interpolates waveforms to a common grid and turns missing parsed counters into zero. That comparison is useful but is not bitwise equivalence, full-node validation or a reliable missing-data sentinel. Require complete traces, explicit missing/error status and predeclared voltage/current, timing and physical-error tolerances. [3] [3]

**Run a controlled matrix:**

1. **Ablate one change at a time:** same binary and decks where possible; portable FP64 reference, KLU, Accelerate, then Woodbury and GMRES independently. Match compiler, scaling, ordering, tolerances, thread counts, topology, initial state and output work; report single-thread and best-throughput cases separately.
2. **Cover realistic shapes:** tiny, medium and large boards; sparse/banded and high-fill networks; DC, transient and complex multi-RHS/transpose; ideal sources, near-singular cases and extreme stub distributions. Include multiple approved real designs as well as synthetic decks. Report symbolic, assembly, factor, solve, reuse, pivot and fallback counts, memory peak, matrix/factor nonzeros where actually available, residual distributions and route hashes.
3. **Measure end to end:** cold and warm model compilation/load, kernel launch, CPU/GPU synchronization, explicit and implicit copies, verification, wall time, peak memory, thermal/power state and repeated-run distributions. Apple notes Accelerate sparse multithreading may produce different valid answers between runs; `VECLIB_MAXIMUM_THREADS=1` is its documented deterministic setting, not a promise of bit identity across different OS versions. [40] [41]
4. **Prove isolation:** bundle approved artifacts, pre-stage and hash build inputs, deny outbound and inbound network/DNS, clear caches, then test install, first launch, model load, inference, retrieval, training if enabled, and full CLI operation. Log attempted connections and fail on any attempt, missing artifact or attempted download. The fork’s pinned build script, lines 19–38, fetches ngspice if its local tarball is absent; offline builds must pre-stage it or fail closed. [4]
5. **Pin and audit redistribution:** retain the fork’s BSD-3-Clause copyright, conditions and disclaimer. Separately review ngspice, SuiteSparse, OpenMP, optional benchmark/PDK materials, model weights, tokenizer and training-data licenses; the fork license alone does not cover all dependencies. Record compiler/SDK, OS build, chip SKU, model and input hashes, configuration, environment and seeds. [5]

Reproducibility has two levels: **repeatable on a pinned machine/software stack**, and **identical across different silicon and OS versions**. Floating-point libraries, model placement, compiler choices and reductions can change between stacks. Guarantee the latter only for an explicitly controlled deterministic decision path that passes cross-platform route-hash tests; otherwise disclose numerical tolerances and fail back to the reference path.

## Synthesis

**Recommended sequence:**

1. **Ship the portable CPU path first.** Preserve exact discrete geometry, robust pivoting, original inputs, residual and physical checks; offer Accelerate LU as an explicitly selected, version-gated comparison. This has the best correctness and portability profile. [7] [40]
2. **Prototype reuse before GPU LU.** Test qualified low-rank updates and stale-factor preconditioning against the existing reference, with true-residual gates, explicit fallback and ablations. These are potential incremental gains beyond the already implemented pivots, symbolic reuse and telemetry—not validated speedups for HyperRoute. [2] [2]
3. **Use Metal and Core ML for bounded proposals and screening.** Accept them only when exact CPU decision replay or complete exact rescoring preserves the reference route; otherwise label the mode non-identical and measure its quality separately. GPU resource hazards, model placement and numerical precision remain material risks. [34] [19]
4. **Add retrieval before local training.** Approved local examples provide inspectable provenance and practical deletion; train adapters only after demonstrating compatible tooling, project-separated evaluation, privacy controls and rollback. Never turn model suggestions into unverified design changes. [29] [30]

No HyperRoute benchmarks, offline execution tests or fork bug reproductions were performed for this assessment. The experiments and release gates above are recommendations, not measured results.

## References

1. *ngspice-accel/README.md at fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/README.md
2. *Accelerate Klu Hook.H*. https://raw.githubusercontent.com/jun1okamura/ngspice-accel/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h
3. *Bench Vs Local*. https://raw.githubusercontent.com/jun1okamura/ngspice-accel/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/bench/bench_vs_local.py
4. *Build Ngspice Macos*. https://raw.githubusercontent.com/jun1okamura/ngspice-accel/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/scripts/build_ngspice_macos.sh
5. *ngspice-accel/LICENSE at fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/LICENSE
6. *MLState | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/mlstate
7. *SparseFactorizationLU | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparsefactorizationlu
8. *SparseOrderMTMetis | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparseordermtmetis
9. *Metal Shading Language Specification*. https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf
10. *MPSMatrixDecompositionLU | Apple Developer Documentation*. https://developer.apple.com/documentation/metalperformanceshaders/mpsmatrixdecompositionlu
11. *Introducing M1 Pro and M1 Max: the most powerful chips Apple has ever built - Apple*. https://www.apple.com/newsroom/2021/10/introducing-m1-pro-and-m1-max-the-most-powerful-chips-apple-has-ever-built?1634579443
12. *Apple unveils M2 Pro and M2 Max: next-generation chips for next-level workflows - Apple*. https://www.apple.com/newsroom/2023/01/apple-unveils-m2-pro-and-m2-max-next-generation-chips-for-next-level-workflows?1673964181
13. *MacBook Pro (14-inch, M3 Pro or M3 Max, Nov 2023) - Tech Specs - Apple Support*. https://support.apple.com/en-us/117736
14. *Apple introduces M4 Pro and M4 Max - Apple*. https://www.apple.com/newsroom/2024/10/apple-introduces-m4-pro-and-m4-max
15. *MacBook Pro (14-inch, M5 Pro or M5 Max) - Tech Specs - Apple Support*. https://support.apple.com/en-us/126318
16. *Metal-Feature-Set-Tables*. https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf
17. *macOS Tahoe 26 is compatible with these computers - Apple Support*. https://support.apple.com/en-us/122867
18. *macOS Sequoia is compatible with these computers - Apple Support*. https://support.apple.com/en-us/120282
19. *MLComputeUnits | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/mlcomputeunits
20. *MLComputeUnits.cpuAndNeuralEngine | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/mlcomputeunits/cpuandneuralengine
21. *MLComputePlan | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/mlcomputeplan-85vdw
22. *MLComputePlanDeviceUsage | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/mlcomputeplandeviceusage
23. *MLTensor | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/mltensor
24. *Load and Convert Model Workflow — Guide to Core ML Tools*. https://apple.github.io/coremltools/docs-guides/source/load-and-convert-model.html
25. *Source and Conversion Formats — Guide to Core ML Tools*. https://apple.github.io/coremltools/docs-guides/source/target-conversion-formats.html
26. *Improve Core ML integration with async prediction - WWDC23 - Videos - Apple Developer*. https://developer.apple.com/videos/play/wwdc2023/10049
27. *Post-Training Compression — coremltools API Reference 8.3 documentation*. https://apple.github.io/coremltools/docs/source/coremltools.optimize.coreml.post_training_quantization.html
28. *Performance — Guide to Core ML Tools*. https://apple.github.io/coremltools/docs-guides/source/opt-quantization-perf.html
29. *Core ML Model — Core ML Format Reference documentation*. https://apple.github.io/coremltools/mlmodel/Format/Model.html
30. *Updatable Models — Guide to Core ML Tools - apple.github.io*. https://apple.github.io/coremltools/docs-guides/source/updatable-model-examples.html
31. *MLUpdateTask - documentation - Apple Developer*. https://developer.apple.com/documentation/coreml/mlupdatetask
32. *Introduction - MEEP Documentation*. https://meep.readthedocs.io/en/stable/Introduction
33. *FAQ #*. https://meep.readthedocs.io/en/stable/FAQ
34. *Resource synchronization | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/resource-synchronization
35. *DrTimothyAldenDavis/SuiteSparse/KLU/Doc/KLU_UserGuide.tex*. https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/KLU/Doc/KLU_UserGuide.tex
36. *SparseRefactor(_:_:) | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparserefactor(_:_:)-8vrf5
37. *Accelerating the Solution of Linear Systems by Iterative Refinement in Three Precisions | SIAM Journal on Scientific Computing*. https://epubs.siam.org/doi/10.1137/17M1140819
38. *Multistage Mixed Precision Iterative Refinement*. https://arxiv.org/html/2107.06200v2
39. *A New Analysis of Iterative Refinement and Its Application to Accurate Solution of Ill-Conditioned Sparse Linear Systems | SIAM Journal on Scientific Computing*. https://epubs.siam.org/doi/10.1137/17M1122918
40. *Sparse Solvers | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparse-solvers-library
41. *storageModeShared | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/mtlresourceoptions/storagemodeshared
42. *Apple introduces new Mac Studio with M5 Max and M5 Ultra - Apple*. https://www.apple.com/newsroom/2026/08/apple-introduces-new-mac-studio-with-m5-max-and-m5-ultra
43. *Accelerate Overview - Apple Developer*. https://developer.apple.com/accelerate
44. *Using vDSP for vector-based arithmetic | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/using-vdsp-for-vector-based-arithmetic
45. *BLAS | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/blas-library
46. *SparseSymbolicFactorOptions | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparsesymbolicfactoroptions?changes=la_3__1_6_1_7_8
47. *Palettization Overview — Guide to Core ML Tools*. https://apple.github.io/coremltools/docs-guides/source/opt-palettization-overview.html
48. *Personalizing a Model with On-Device Updates | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/personalizing-a-model-with-on-device-updates
49. *Commits · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/commits/main
50. *Ngspice Accel*. https://raw.githubusercontent.com/jun1okamura/ngspice-accel/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/README.md
51. *ngspice-accel/src at fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/tree/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src
52. *ngspice-accel/bench at fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/tree/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/bench
