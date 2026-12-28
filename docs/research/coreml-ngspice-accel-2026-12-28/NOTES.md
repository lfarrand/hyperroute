# Local circuit advice and Apple compute options

28 December 2026. I checked HyperRoute at `930db4da9ce4a39011fdd5e6e58258bc2a6ccea4`.
Parallel CLI 1.1.0 completed [run trun_a9856c0370424028a674a1cbfd9359fc](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028a674a1cbfd9359fc).
The [report](REPORT.md) contains a provenance line and the complete answer with LF line ends.
The [request](PROMPT.txt) contains no project files, private circuits or model weights.

```text
parallel-cli research run --processor ultra --text -f PROMPT.txt -o REPORT --poll-interval 20
```

I checked Apple declarations and upstream sources independently of the [earlier review](../ngspice-accel-2026-12-28/NOTES.md).
The earlier review uses provisional numbers 569 and 570. The current numbers are **572 and 573**.
Both are open. The report's synthesis incorrectly implies that the sparse reference already exists.

## What a designer can reuse

**Proposed example.** On board A, the designer corrects the upper and lower resistors of an adjustable regulator.
Save the pin roles, source page, load conditions, target voltage, corrected values and independent result after approval.
On board B, use connectivity to find the same feedback circuit with different part names.

For an ideal divider, `Vout = Vref × (1 + Rtop/Rbottom)`.
A 30 kΩ upper resistor and a 10 kΩ lower resistor give 3.2 V at 0.8 V reference.
The same values give 4.8 V at 1.2 V reference. A match on topology alone can give the wrong advice.
Check the actual part law, bias current, tolerances, pin order and variant. If the reference is unknown, say so.

1. **Item 586** stores only examples that a designer explicitly permits another project to read.
   Stable graph search returns a candidate. Current evidence determines applicability.
2. **Item 587** gives the local language model the selected facts and relevant examples.
   It proposes a check and cites both projects. It cannot issue a command or modify the design.
3. **Item 588** can train a separate adapter with additional consent. The frozen model plus the same retrieval is the control.
   Adoption requires better results on independent designs, a review and a reversible version change.
4. **Item 589** evaluates Core ML as an optional local inference path. No Apple hardware is necessary for the library.
5. **Item 590** records matrix changes and precision loss independently of the assistant.

A rejection can suppress an example. It cannot establish the correct replacement.
A passed clearance check cannot establish a regulator voltage.
Use item 461 for regulator feedback where available. Return unknown when evidence is absent.
A model cannot approve its own output.

Store each library outside source control and cloud sync by default. Separate projects by access rights.
Record permission for reuse and permission for weight updates independently.
Exclude unrelated sheets, free text, credentials and private examples from logs, crash reports and public records.
Clear prompt caches and state on project change.

Deletion removes the record and its derived indexes. It cannot undo a weight update.
Disable dependent adapters, checkpoints and exports under local control. Rebuild from the permitted set.
Flag external copies or backups beyond the control of the application. Never claim that deletion erased those copies.

**Feasibility evidence.** The [llama.cpp C API](https://github.com/ggml-org/llama.cpp/blob/92f5e5c9b83623cd51aa3b82ab283db2950c01a2/include/llama.h)
includes file load, grammar constraints, greedy token selection and LoRA adapter load.
Its [license](https://github.com/ggml-org/llama.cpp/blob/92f5e5c9b83623cd51aa3b82ab283db2950c01a2/LICENSE) is MIT.
The [MLX LM guide](https://github.com/ml-explore/mlx-lm/blob/bd0c171d51c5791b9640688ae23b915cf3fdf4b5/mlx_lm/LORA.md)
describes local model paths, local JSONL data and separate LoRA adapters on Apple silicon.
[MLX LM](https://github.com/ml-explore/mlx-lm/blob/bd0c171d51c5791b9640688ae23b915cf3fdf4b5/LICENSE) uses MIT terms.

These are independent examples. I did not verify adapter interchange, select a model or add a dependency.
Do not assume that a runtime license grants rights to model weights, tokenizer, circuit data or derived adapters.
Check each license and data owner before use or distribution. No implicit downloads or remote fallback.

## Core ML facts and limits

Apple's [Core ML overview](https://developer.apple.com/documentation/coreml) permits prediction on the device without a network connection.
That capability gives no guarantee about a complete application, its helper processes or an empty cache.
Trace the complete process tree with the network disabled. Include first use, compilation, failure, cancellation and updates.

| macOS floor | Apple declaration and implication |
|---|---|
| 10.13 and 10.14 | [MLModel](https://developer.apple.com/documentation/coreml/mlmodel) starts at 10.13. [Configured load](https://developer.apple.com/documentation/coreml/mlmodel/init(contentsof:configuration:)) and [MLComputeUnits](https://developer.apple.com/documentation/coreml/mlcomputeunits) start at 10.14. [CPU only](https://developer.apple.com/documentation/coreml/mlcomputeunits/cpuonly), [CPU and GPU](https://developer.apple.com/documentation/coreml/mlcomputeunits/cpuandgpu) and [all](https://developer.apple.com/documentation/coreml/mlcomputeunits/all) restrict eligible devices. |
| 10.15 | [MLUpdateTask](https://developer.apple.com/documentation/coreml/mlupdatetask) needs an [updatable model](https://developer.apple.com/documentation/coreml/mlmodeldescription/isupdatable). The [format](https://apple.github.io/coremltools/mlmodel/Format/Model.html) lists neural networks and nearest-neighbor classifiers. It gives no general update contract for an ML Program LLM. |
| 12 | [ML Program](https://apple.github.io/coremltools/docs-guides/source/target-conversion-formats.html) requires at least macOS 12. Individual operations can require a later system. |
| 13 | [CPU and Neural Engine](https://developer.apple.com/documentation/coreml/mlcomputeunits/cpuandneuralengine) excludes the GPU. None of the four options forces exclusive Apple Neural Engine (ANE) execution. |
| 14.4 | [MLComputePlan](https://developer.apple.com/documentation/coreml/mlcomputeplan-85vdw) gives [anticipated devices](https://developer.apple.com/documentation/coreml/mlcomputeplandeviceusage) and [estimated cost](https://developer.apple.com/documentation/coreml/mlcomputeplancost). Record actual use separately or mark it unknown. |
| 15 | [MLTensor](https://developer.apple.com/documentation/coreml/mltensor) is a Swift structure. [MLState](https://developer.apple.com/documentation/coreml/mlstate) retains buffers between predictions. Serialize access to each state. A token cache does not teach the model a circuit. |
| 26 | These inference APIs predate 26. Check each model and operator on the target OS. The new sparse order below belongs to Accelerate. |

Use an optional Objective-C++ helper for the Objective-C `MLModel` interface.
Keep Swift behind a separate bridge if a tool needs `MLTensor`.
Apple advises one queue per model instance or separate instances.
Use a fresh state for every project. Never read the buffers during a prediction.

The [converter](https://github.com/apple/coremltools/blob/a207b1a3452eafe02f2d870f486287834af2c82d/coremltools/converters/_converters_entry.py) accepts supported PyTorch and TensorFlow inputs.
Pin the converter, source weights, tokenizer, input shapes, precision and deployment target.
Keep the original `.mlpackage`. Use [local compilation](https://developer.apple.com/documentation/coreml/downloading-and-compiling-a-model-on-the-user-s-device) or an Xcode build for `.mlmodelc`.
Check hashes and invalidate incompatible compiled caches. Keep Python out of the inference requirement.

[Weight quantization and palettization](https://github.com/apple/coremltools/blob/a207b1a3452eafe02f2d870f486287834af2c82d/coremltools/optimize/coreml/_post_training_quantization.py) change the stored representation.
macOS 15 adds [per-block quantization](https://apple.github.io/coremltools/docs-guides/source/opt-quantization-perf.html) and [grouped palettes](https://apple.github.io/coremltools/docs-guides/source/opt-palettization-overview.html).
[Apple's examples](https://developer.apple.com/videos/play/wwdc2024/10159/) also cover pruning.
Fewer stored bits prove neither integer arithmetic nor lower latency. Recheck predictions after conversion and compression.

I found no cross-device or cross-release bit identity promise in these APIs.
A fixed seed, greedy token selection or CPU-only execution cannot replace route comparison.
Use the [Core ML Tools license](https://github.com/apple/coremltools/blob/a207b1a3452eafe02f2d870f486287834af2c82d/LICENSE.txt) for the converter (BSD three-clause).
The [Apple SDK terms](https://www.apple.com/legal/sla/docs/xcode.pdf) apply separately. Use the system frameworks on the Mac.
Do not redistribute the SDK or assume that model licenses permit redistribution.

## Which processor can do each job

Apple's [feature tables](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf) map M1, M2, M3, M4 and M5 to Apple7, Apple8, Apple9, Apple9 and Apple10.
They list Metal 3 and 4 for those families. Check the actual OS, device and memory budget.
[Sequoia](https://support.apple.com/en-us/120282) and [Tahoe](https://support.apple.com/en-us/122867) support different Mac models.
Do not assume that a Mac with M5 Max runs macOS 15.

I checked the Max configurations in Apple's [M1](https://www.apple.com/newsroom/2021/10/introducing-m1-pro-and-m1-max-the-most-powerful-chips-apple-has-ever-built/),
[M2](https://www.apple.com/newsroom/2023/01/apple-unveils-m2-pro-and-m2-max-next-generation-chips-for-next-level-workflows/),
[M3](https://support.apple.com/en-us/117736), [M4](https://www.apple.com/newsroom/2024/10/apple-introduces-m4-pro-and-m4-max/) and [M5](https://support.apple.com/en-us/126318) specifications.
The report gives configuration limits. The M5 GPU [Neural Accelerators](https://www.apple.com/newsroom/2026/08/apple-introduces-new-mac-studio-with-m5-max-and-m5-ultra/) differ from the ANE.
No bandwidth or core count establishes a PCB speed ratio.

| Work | Boundary for HyperRoute |
|---|---|
| Sparse circuit equations | Keep general real and complex FP64 LU on the CPU. Use portable results for decisions. Compare Accelerate separately. FP64 does not imply exact real arithmetic. |
| Dense blocks and spectra | [Accelerate](https://developer.apple.com/accelerate/) supplies BLAS and LAPACK for dense algebra and [vDSP](https://developer.apple.com/documentation/accelerate/using-vdsp-for-vector-based-arithmetic) for vector operations. Check reduction order, scaling and error before use. |
| Grids, wavefronts and escape | Metal can batch independent integer or FP32 work. Preserve every candidate, net order, fixed tie rule and expansion budget. A legal alternate path can still break identity. |
| Placement and congestion | Core ML can mark regions for review. Compare with measured route trials. Never prune a placement or prioritize a pin in the default router from a model score. |
| Thermal, EM and FDTD | Compare Metal stencil updates to CPU fields, mesh convergence and independent references. A model can suggest a case for review. It cannot clear a limit or omit a required solve. |
| Circuit intent | Let the model propose net roles or part functions. Check the current pins, values, tolerances and source evidence with deterministic tools. Require separate approval for edits. |

Use bounded queues between these tasks. Reserve memory for the reference solver and discard the optional model first under pressure.
[Shared storage](https://developer.apple.com/documentation/metal/choosing-a-resource-storage-mode-for-apple-gpus) still requires [synchronization](https://developer.apple.com/documentation/metal/resource-synchronization).
Count allocation, conversion, waits and verification. An Accelerate CPU solve needs no GPU transfer.

Decision 48 permits Metal comparisons on Lee's M5 Max against its own CPU.
Item 296 gives the Apple protocol. Neither authorizes a speed claim for Core ML or Accelerate here.
No Mac test, device trace, model trial or speed comparison forms part of this review.

## Apple sparse LU and the fork

I checked [ngspice-accel](https://github.com/jun1okamura/ngspice-accel/tree/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e) at `fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e`.
The [README claims](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/README.md#L13-L38) need these qualifications.

- **Metal.** Section 2.1, page 25 of the [Metal Shading Language specification, 4.1](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf) excludes `double`.
  This establishes the shader limit. It does not reveal all physical execution units on five chip generations.
  [MPSMatrixDecompositionLU](https://developer.apple.com/documentation/metalperformanceshaders/mpsmatrixdecompositionlu) implements row pivots for dense [MPSMatrix](https://developer.apple.com/documentation/metalperformanceshaders/mpsmatrix) data, `PA = LU`.
  I found no public sparse direct equivalent with symbolic order and column permutations in [Metal](https://developer.apple.com/documentation/metal), [Metal updates](https://developer.apple.com/metal/whats-new/) or [MPS](https://developer.apple.com/documentation/metalperformanceshaders).

- **Accelerate.** [SparseFactorizationLU](https://developer.apple.com/documentation/accelerate/sparsefactorizationlu) starts at macOS 15.5.
  The current default uses [threshold partial pivots](https://developer.apple.com/documentation/accelerate/sparsefactorizationlutpp).
  [Supernode pivots](https://developer.apple.com/documentation/accelerate/sparsefactorizationluspp) and [no numerical pivots](https://developer.apple.com/documentation/accelerate/sparsefactorizationluunpivoted) are separate choices.
  The [real](https://developer.apple.com/documentation/accelerate/sparseopaquefactorization_double) or [complex](https://developer.apple.com/documentation/accelerate/sparseopaquefactorization_complex_double) double type selects FP64.

- **Order.** [SparseOrderMTMetis](https://developer.apple.com/documentation/accelerate/sparseordermtmetis) starts at macOS 26.0.
  Apple describes parallel nested dissection, possible extra fill and the current LU default.
  The [general options](https://developer.apple.com/documentation/accelerate/sparsesymbolicfactoroptions) describe COLAMD for unsymmetric matrices.
  Specify the order explicitly. Compare [AMD](https://developer.apple.com/documentation/accelerate/sparseorderamd) and [METIS](https://developer.apple.com/documentation/accelerate/sparseordermetis) on each system.

- **Repeatability.** [Sparse Solvers](https://developer.apple.com/documentation/accelerate/sparse-solvers-library) uses multiple threads by default.
  Apple warns that sums can differ between runs. It recommends `VECLIB_MAXIMUM_THREADS=1` for deterministic results.
  This gives no cross-OS guarantee. [BLAS thread control](https://developer.apple.com/documentation/accelerate/blas_threading) and OpenMP counts do not certify sparse LU thread use.

- **Reuse.** [Real](https://developer.apple.com/documentation/accelerate/sparserefactor(_:_:_:)-6ttkd) and [complex](https://developer.apple.com/documentation/accelerate/sparserefactor(_:_:_:)-q0va) refactor calls require the same nonzero pattern.
  Equal counts alone do not suffice. macOS 26 adds [Hungarian scale factors](https://developer.apple.com/documentation/accelerate/sparsescalinghungarianscalingonly).
  The [permutation option](https://developer.apple.com/documentation/accelerate/sparsescalinghungarianscalingandordering) requires a combined symbolic and numeric LU call.

### Source checks at the pinned commit

The line numbers in this table refer to the [Apple hook](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/src/accelerate_klu_hook.h).

| Lines | Observed behavior and consequence |
|---|---|
| 194–275 | Default minimum size 3,000. Automatic order uses AMD below 500, then MT-METIS where available or METIS. The explicit MT-METIS branch lacks the runtime check. Elapsed time changes the work limits. Keep fixed limits instead. |
| 375–558 | The code widens column offsets, borrows row indices and values, and can copy a coefficient snapshot. It reuses symbolic analysis and factor storage. Line 1063 also copies the right side. This path still moves data. |
| 669–897 | The real path can start without numerical pivots, then try supernode and threshold pivots. The Woodbury path caches responses for changed rows. An optional positive threshold omits small changes. A zero threshold does not remove roundoff. |
| 898–1024, 1124–1141 | Right-preconditioned GMRES uses older factors. Lines 907–913 return success with a zero vector for both zero and nonfinite norms. The usual success path checks a recurrence and finite components. It lacks a final explicit residual against the original equations there. |
| 1065–1190 | Failed corrections can trigger a refactor. A failed solve can clear the output. The [dispatch patch](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/patches/ngspice-47-cuda-cudss.patch#L3860-L3915) does not guarantee a full KLU retry after each failure. |
| 1215–1405 | The complex path normally starts with supernode pivots. It solves the ordinary transpose one column at a time. The reported Apple fault on macOS 27.2.1 remains unconfirmed. Check every column against a separate solve. |

I checked the norm arithmetic in Python binary64. For a single component of `1e200`, `sqrt(x*x)` gave infinity.
For `1e-200`, it gave zero. `hypot(x)` preserved both values.
This demonstrates a failure mechanism. I did not reproduce a failure in a complete ngspice run.

The [build](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/scripts/build_ngspice_macos.sh#L19-L163) can download ngspice 47.
It installs the Apple hook in the build tree, enables KLU and links Accelerate.
The build uses Homebrew tools and permits a build without OpenMP.
The [BSD three-clause license](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/LICENSE) covers the fork contributions.
Separate terms apply to ngspice, [KLU](https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/KLU/Doc/License.txt) (LGPL 2.1 or later), tools, models and SDKs.

The [KLU guide](https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/KLU/Doc/KLU_UserGuide.tex) describes a maximum transversal, block triangular form (BTF) and orders such as AMD or COLAMD.
I found no separate BTF stage in the Apple hook. Structural rank cannot certify numerical rank.
A triangular block solve must retain the contributions from the other blocks.

**Benchmark correction.** I parsed [bench_vs_local.py](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/bench/bench_vs_local.py) with Python's syntax tree.
All nine Accelerate calls pass a settings dictionary as argument three.
Lines 15–22 use that argument as the directory. The environment override is argument four.
The script also defaults missing counters to zero and estimates the large baseline from a shorter run.

The README reports 524.17 / 9.35 = 56.1 times for one transient phase.
The wall ratio is 542.42 / 10.23 = 53.0 times. These figures compare different builds, threads and reuse policies.
One probe's RMS error cannot certify every peak. I found no isolated HyperRoute speed result or reproducible M1 to M5 comparison.

The [resistor patch](https://github.com/jun1okamura/ngspice-accel/blob/fc6ab5bc4d1d40a7f9f183ed2a723312c97b2e1e/patches/ngspice-47-cuda-cudss.patch#L18211-L18249) can impose a 1 mΩ floor from 5,000 unknowns.
It checks a different switch from the Apple hook. Verify `NGSPICE_CUDSS_RESMIN=0` and identical stamps for a comparison.

Match decks, initial conditions, methods, step schedules, tolerances, threads and output work. Vary one factor at a time.
Separate symbolic, numeric, solve, copy, fallback and complete costs. Mark missing counters unknown.

### Independent precision check

An ideal voltage source adds a current unknown. Its voltage equation has zero coefficient for that current.
A grounded ideal source alone gives the invertible matrix `[[0,1],[1,0]]`.
Neither that zero nor a small resistance proves a singular system.

Connect two nodes with 1 mΩ. Connect each node to ground with conductance `h`.
The unscaled nodal matrix has diagonal `1000 + h` and off-diagonal `-1000`, in siemens.
The eigenvalues are `h` and `2000 + h`. Thus `κ₂ = (2000 + h)/h`.
I rounded the assembled entries to binary32 with Python `struct.pack` and `struct.unpack` with format `f`.

| Shunt per node | Exact κ₂ | Rounded diagonal | Determinant of rounded matrix in S² |
|---|---:|---:|---:|
| 1 kΩ | 2,000,001 | 1000.0009765625 | 1.9531259536743164 |
| 100 kΩ | 200,000,001 | 1000 | 0 |

In the second case the matrix loses rank before FP32 LU starts.
The earlier [ideal-source example](../ngspice-accel-2026-12-28/NOTES.md#independent-numerical-check) improves after one correction.
Neither case measures the frequency of extreme conditions in extracted circuits.
I found no reproducible matrix, pivot log or residual history for the claim of eight or more corrections at 1 mΩ.

For any future trial, retain FP64 originals and compute the true residual after each correction.
Report norm, scale, pivot growth, component errors, KCL and waveform errors.
Abort on a bad pivot, nonfinite value, stall or fixed work limit. Repeat the complete solve with item 572.
Never select mixed precision from the smallest resistor alone.

## Duplicate check against the plan

I enumerated all 585 numbered sections and scanned their full text as well as the item table.
I checked these boundaries against [the plan](../../PLAN.md), [GPU research](../../GPU_VENDOR_FEATURES_RESEARCH.md) and current sources.

| Items | Existing scope and disposition |
|---|---|
| 43–44, 47, 62, 100–102, 157, 175–177, 195, 300–301, 328, 335–336, 346–347, 376, 388, 461, 481 | Keep part evidence, deterministic inference, reference poses, templates and circuit checks. Item 586 transfers verified decisions across projects with different names and conditions. |
| 109, 198, 277, 321, 398, 409, 412, 437–439, 557 | Keep revision history and anchors. Item 409 removed the MCP server. The [read-only CLI](../../../tools/design_query_mcp.py) and [review anchors](../../../tools/review_anchors.py) remain. They do not supply a cross-project example library. |
| 286, 430–434, 441, 472, 511, 566 | Item 441 already offers a local model in the plan. Item 434 covers BYOK suggestions. Item 472 covers route previews. Reuse those surfaces and the [offline checks](../../../tests/python/test_offline.py). Items 587–589 add evidence transfer, local adapter evaluation and Core ML qualification. |
| 5, 54, 132–135, 144, 184–185, 224, 284–285, 296, 317, 585 | Reuse family separation, hold-out rules, benchmarks and route identity. Keep the fixed selector in 135. Benchmark access does not grant permission to train. |
| 11, 15, 19, 29, 55, 64, 70, 73–84, 202, 206–215, 230, 262, 297, 372, 535, 549, 553, 579–580 | GPU dispatch, wave replay, escape, raster, searches and conflict work already have owners. Decision 50 keeps 214 and 215 closed. No learned route policy. |
| 46–49, 61, 96, 178–179, 217, 299–302, 350, 428, 509–510, 550–552 | Keep placement trials and the opt-in device exception in decision 47. Item 552 already compares legal placements with short routes. No new predictor without independent labels and a demonstrated gap. |
| 45, 48–49, 93, 96, 117, 150–156, 169, 179, 216, 254, 303–306, 324–325, 477, 507, 533 | Keep [thermal and DC](../../../src/thermal_dc.cpp) PCG and multigrid. Item 216 already proposes Metal iterations with CPU residuals for analytic strips. General MNA can be indefinite. |
| 343, 403–408, 476, 478–480, 513, 554–556 | [Native SPICE](../../../src/spice_sim.cpp#L651-L695) reuses dense factors at constant steps and checks scaled residuals. Item 405 covers Vulkan FP64, CUDA, Jacobians and Krylov trials. Retain PEX reduction, IBIS, sweeps, PDN and capacitor models. |
| 515, 537–546, 558–568 | Preserve mesh, field, port, external solver and validation work. Item 546 covers GPU field updates. Section 5 excludes unsupported neural substitutes. |
| **572–573** | Keep portable sparse FP64 LU, pivot recovery, symbolic reuse, fill counts, Apple comparisons, Hungarian options and full fallback there. Item 590 adds change distributions, BTF diagnostics and loss of terms on conversion. |

**Clarification for 572 and 573.** Invalidate symbolic reuse after a topology, variable, type or option change.
A changed Jacobian with the same pattern still needs new numeric factors. A changed right side alone can reuse both.
Check each original equation and noise column. Keep the ordinary transpose distinct from the complex adjoint.
Keep the reference limits of scaled residual at most one, 1 mV RMS and 5 mV peak for transient probes.

Collect the evidence of item 590 before a Woodbury cache or old-factor GMRES experiment.
A small number of changed rows bounds the rank. It does not establish a stable correction or a speed benefit.
The default CPU output, deterministic budgets, exact copper checks and zero new KiCad DRC violations remain mandatory.
Items 1 to 585 keep their status.
