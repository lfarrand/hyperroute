# SPICE on Apple silicon

## Review record

I checked the [Japanese article](https://note.com/jun1okamura/n/n7e5442a74fbd) on 29 December 2026.
The title means “SPICE acceleration with Apple Accelerate.framework.”
The [public note record](https://note.com/api/v3/notes/n7e5442a74fbd) gives the author as jun1okamura.
It gives the publication time as 15:49:59 JST on 29 December 2026.

I sent the [exact prompt](PROMPT.txt) to Parallel CLI with processor `ultra`.
Run [`trun_a9856c0370424028acc6f682be7171e0`](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028acc6f682be7171e0) produced the [report](REPORT.md).
Only the line ends changed to LF.
The SHA-256 of the report is `a9a22d1aacadcc70a8d4daead590e808936cfdd76498add00081980a2585d3f9`.

The report is a secondary source. I read the article, its public record and all four original figures.
The image URLs in the page with `?width=1200` worked. The bare image URLs returned HTTP 403.
I checked the links and public files below in read-only mode. I did not run external code or reproduce a time.

## What the author says

The author tried digital and analog IC design with Gemini for an OpenSUSI multi-project wafer.
The work used the TR-1um process design kit (PDK).
A report of a 363× speed ratio for CUDA led to a question about the GPU on an M5.
Gemini proposed a native CPU library and changes to the simulator.
The author tried this combination with ngspice and then Xyce.

The author deliberately sought a case where faster LU factorization gives little benefit.
The SRAM example has many MOS devices, many inactive cells and little extra fill.
The author attributes the limit to the device models.
The project profiles also identify the cost to add device contributions to the equations.

The conclusion concerns a choice for the designer.
A general simulator needs tests on many circuits.
A designer can also adapt an open tool to one circuit if the result meets the accuracy requirements.
The article supplies no test of AI quality, board routing, DRC or hardware accuracy.

## Direct source checks

The links below identify the files that I checked. A project result remains a claim by its authors.

### Article links and releases

- [TR-1um at `79d27a16`](https://github.com/OpenSUSI/TR-1um/tree/79d27a16) describes a 1 µm CMOS kit, design rules, mask preparation and layout verification.
  I checked the [release](https://github.com/OpenSUSI/TR-1um/releases/tag/v2.2701.0) and the [OpenSUSI project list](https://github.com/orgs/OpenSUSI/repositories).
  The article gives no revision for the earlier design. The ASAP7 test uses a different kit.

- [ngspice-cuda at `d65dc380`](https://github.com/kentaroy47/ngspice-cuda/tree/d65dc380) describes CPU model evaluation and GPU matrix work.
  I also checked [v1.0.0 at `5d08ffd3`](https://github.com/kentaroy47/ngspice-cuda/tree/5d08ffd3).
  The [test description](https://github.com/kentaroy47/ngspice-cuda/blob/d65dc380/bench/asap7_osdi/README.md) specifies a generated circuit.

- [ngspice-accel at `e0d76f73`](https://github.com/jun1okamura/ngspice-accel/tree/e0d76f73) extends ngspice 47.
  I checked [v0.1.0 at `fc6ab5bc`](https://github.com/jun1okamura/ngspice-accel/tree/fc6ab5bc) against figure 1.
  The [grid and SRAM study](https://github.com/jun1okamura/ngspice-accel/blob/e0d76f73/docs/began_openyield_benchmarks.md) separates the cost of model evaluation from matrix assembly.

- [Sandia](https://xyce.sandia.gov/) describes a parallel SPICE simulator.
  [Xyce-accel at `a86c763a`](https://github.com/jun1okamura/Xyce-accel/tree/a86c763a) adds a solver to Xyce 7.10.0 through [Amesos2](https://trilinos.github.io/amesos2.html) in Trilinos 16.1.0.
  I checked [v0.2.1 at `405fea99`](https://github.com/jun1okamura/Xyce-accel/tree/405fea99).
  The [history of the SRAM study](https://github.com/jun1okamura/Xyce-accel/commits/a86c763a/docs/step5_began_and_openyield.md) includes separate changes for the fill test and parallel device work.

- [OpenYield at `05f34cdb`](https://github.com/ShenShan123/OpenYield/tree/05f34cdb) describes version 2.2.6.
  It converts YAML settings into SRAM circuits, SPICE decks, waveforms and measurements.
  The [paper](https://arxiv.org/html/2508.04106) describes FreePDK45, device variation, process corners, yield and transistor size optimization.
  I checked the [ICCD 2025 record](https://doi.org/10.1109/ICCD65941.2025.00030).
  The [development notes](https://github.com/ShenShan123/OpenYield/blob/05f34cdb/docs/DEVELOPMENT.md) separate functional checks from size qualification.
  The project reports an incomplete screen and no converged DC solution for 256 × 256.

### Specifications and methods

- [Apple Accelerate](https://developer.apple.com/accelerate/) supplies numerical routines.
  [SparseFactorizationLU](https://developer.apple.com/documentation/accelerate/sparsefactorizationlu) starts at macOS 15.5.
  Apple names threshold partial pivot selection as the current default.
  [MT-METIS](https://developer.apple.com/documentation/accelerate/sparseordermtmetis) starts at macOS 26.
  It orders variables by parallel nested dissection. Order affects fill and memory.
  [SparseRefactor](https://developer.apple.com/documentation/accelerate/sparserefactor%28_%3A_%3A%29-8vrf5) requires the same sparse structure.

- The [Metal language specification](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf), version 4.1, section 2.1, excludes `double`.
  This is a language limit. It gives no inventory of physical GPU units.
  [cuDSS](https://docs.nvidia.com/cuda/cudss/latest/index.html) supplies direct sparse solvers for CUDA.
  Neither Apple project reports a Metal port.

- The ACM page for [Algorithm 907](https://doi.org/10.1145/1824801.1824814) returned HTTP 403.
  I checked the [bibliographic record](https://api.crossref.org/works/10.1145/1824801.1824814) and the [KLU guide](https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/KLU/Doc/KLU_UserGuide.pdf), version 2.3.6, section 5.11.
  KLU can retain the pivot order for a refactor. Check the residual against the original equations.

- The [Xyce solver study](https://github.com/jun1okamura/Xyce-accel/blob/a86c763a/docs/step3_csc_gmres_and_validation.md) describes a map from row storage to compressed sparse columns (CSC).
  This permits a direct solve without a transpose.
  L2-K uses old factors as a right preconditioner for GMRES on the current matrix.
  L2-W in the [ngspice port](https://github.com/jun1okamura/ngspice-accel/blob/e0d76f73/src/accelerate_klu_hook.h) uses a Woodbury correction for changed rows.
  Neither method proves convergence of the complete nonlinear circuit.

- The article names OpenMP and an arena for `CKTsetup`.
  An arena allocates memory in blocks for circuit setup. It cannot reduce the number of required equations.
  OpenMP can distribute device evaluations. Each device can contribute to several common matrix entries.
  A stable sum order at each entry keeps the result independent of worker order.

- The [ngspice hook](https://github.com/jun1okamura/ngspice-accel/blob/e0d76f73/src/accelerate_klu_hook.h#L512-L519) divides estimated factor bytes by eight and then by the input nonzero count.
  The [Xyce adapter](https://github.com/jun1okamura/Xyce-accel/blob/a86c763a/src/accelerate_amesos2_ctx.hpp) supplies an estimate to the [solver patch](https://github.com/jun1okamura/Xyce-accel/blob/a86c763a/patches/xyce-7.10-amesos2-accelerate.patch#L182-L199).
  Both use 6 as a default cutoff. A storage estimate differs from the count of extra nonzeros in KLU.
  The estimate costs a symbolic analysis.

- The [ngspice manual](https://ngspice.sourceforge.io/docs/ngspice-manual.pdf), version 47+, page 338, explains `UIC`.
  The simulator can use initial conditions and omit the initial DC solution.
  This choice can change the experiment.

## Evidence from the figures and project reports

The four figures specify an M5 Max and macOS 27.2.1.
The ngspice reference uses one thread with KLU and no OpenMP.
The ratio equals reference time divided by candidate time.
These values come from the figures and project records. I calculated the SRAM ratios from the displayed seconds.

### Transient tests

[Figure 1](https://assets.st-note.com/img/1798503562-gTFM4sdUrKZ0quyDGXRbL1Hx.png?width=1200) shows the ngspice results.
The [ASAP7 project](https://asap.asu.edu/) specifies a predictive kit for research only.
The generated test has a StrongARM comparator, active chains and a mesh of resistors, capacitors and mutual capacitance.
The ngspice test uses BSIM-CMG through [OpenVAF](https://github.com/OpenVAF/OpenVAF-Reloaded) and OSDI.
The [Xyce test](https://github.com/jun1okamura/Xyce-accel/blob/a86c763a/docs/step4_asap7_benchmarks.md) uses native level 107 and no RCR reduction.

| Source and scope | Reference | Candidate | Reported ratio |
|---|---:|---:|---:|
| CUDA project, 35.6k unknowns, no PDK, moderate preset, Ada GPU | 729.3 s | 2.01 s | 363× |
| Figure 1, ASAP7 xlarge, conservative transient | 5,455.50 s | 18.78 s | 290.5× |
| Figure 1, same case, moderate transient | 5,455.50 s | 15.26 s | 357.4× |
| [Figure 2](https://assets.st-note.com/img/1798517055-Pbjud2CaGlornpE5mNBRvXQh.png?width=1200), Xyce, ASAP7 xlarge, elapsed time | 1,851.97 s | 30.686 s | 60.4× |
| Figure 2, same case, linear solver only | 1,836.96 s | 17.927 s | 102.5× |

The CUDA result is a third-party claim. The article gives no direct link to the original social post.
The CUDA project gives 4.84 mV RMS for the moderate case and 17 µV for the conservative case at 4.30 s.
The two presets change more than the solver.

The ngspice release gives 5,456.29 s and 19.34 s for the complete conservative comparison.
The transient ratio excludes some setup costs.
The project reports 26.47 million KLU factor entries and 5,420.04 s for factorization.
It reports 942 iterations, 178 accepted steps and 65 rejected steps for the reference.
The author reports the same step history for the conservative case.

The table gives 5.19 µV RMS for the conservative result and 0.87 mV for the moderate result.
The comparator trip delay changes from 64.6 to 67.3 ps between presets.
RCR reduction removes passive nodes. DC agreement alone cannot establish the transient error.
The Xyce report gives 1.869 × 10⁻¹¹ V RMS for xlarge against its own KLU reference.
It also records an EOTACC value outside the model limits.

The two projects report tests at typical, fast and slow corners.
Six Xyce cases and twelve ngspice cases cover different sizes, corners or presets.
These counts give no distribution of repeat times for one configuration.

### SRAM and grid tests

The [SRAM study](https://github.com/jun1okamura/Xyce-accel/blob/a86c763a/docs/step5_began_and_openyield.md) describes OpenYield 2.2.0, nominal 6T reads, distributed RC and 45 nm PTM BSIM4.
The estimated storage ratios of 2.81 to 2.85 caused a return to KLU.
All times below are in seconds. The last column compares stock KLU with the automatic choice.

| Source | Array | Stock | Forced Accelerate | Automatic | Ratio |
|---|---:|---:|---:|---:|---:|
| [Figure 3](https://assets.st-note.com/img/1798518189-XPdBh2oet6jsNrF9pyx1DVJ3.png?width=1200), ngspice | 16 × 16 | 13.75 | 17.41 | 10.44 | 1.32× |
| Figure 3, ngspice | 32 × 32 | 40.15 | 42.68 | 32.45 | 1.24× |
| [Figure 4](https://assets.st-note.com/img/1798518219-uwJPdjx6eytDU5Y4QWSMBphE.png?width=1200), Xyce | 16 × 16 | 33.77 | 43.49 | 33.29 | 1.01× |
| Figure 4, Xyce | 32 × 32 | 91.21 | 91.27 | 85.27 | 1.07× |

The author says about twice as fast. These four ratios do not support that statement for the configurations in the figures.
For example, 17.41 / 10.44 gives 1.67× against forced Accelerate.
The [ngspice summary](https://github.com/jun1okamura/ngspice-accel/blob/e0d76f73/docs/optimization_summary.md) gives 6.87 s and 25.33 s with parallel assembly.
The [Xyce summary](https://github.com/jun1okamura/Xyce-accel/blob/a86c763a/docs/step6_lessons_and_summary.md) gives 21.19 s and 62.67 s with parallel device work and KLU refactors.
These are different configurations.

The ngspice project reports 4.716 s for serial assembly and 3.198 s for parallel model evaluation on the larger array.
It groups contributions by destination. It reports that a change of the right-side buffer address caused unnecessary rebuilds.

The project reports the shortest 32 × 32 run in its thread sweep at eight threads.
The Xyce report favors six threads with a passive wait policy.
Neither count applies to a different host without a local test.

A bypass trial increased the iteration count. An L2-K trial accepted 87.5% of linear attempts but increased Newton iterations from 5,127 to 15,346.
One block contained 44,262 of 44,534 rows. A large block limits parallel work across blocks.

The [BeGAN data](https://github.com/UMN-EDA/BeGAN-benchmarks/tree/f7ce3d1d) include regular and irregular IC grids.
For `sky130_jpeg_irreg`, the ngspice study reports 91.1 ms versus 31.7 ms for two factorizations.
The complete DC job took 15.955 s versus 18.048 s. Input cost dominated.

Figure 4 also gives 15.0 ms for Xyce. That value covers one factorization.
No grid result measures a PCB or a route.

## Comparison limits

The SRAM study reports a sense enable peak of 1.01 V in Xyce and 0.393 V after conversion to ngspice with `UIC`.
The ordinary ngspice DC start exceeded the time limit.
A comparison within one engine cannot prove that both engines performed the same read.

The [ngspice waveform check](https://github.com/jun1okamura/ngspice-accel/blob/e0d76f73/bench/verify_waveforms.py#L29-L51)
and the [SRAM check](https://github.com/jun1okamura/Xyce-accel/blob/a86c763a/bench/bench_openyield.py#L206-L218)
use the smaller channel count and the earlier end time.
A common sample grid can miss a short pulse. Neither check alone proves complete data.
This is a limit of those checks. I found no proof that an article trace lost data.

I did not verify the exact deck hashes, all model revisions, the trial logs or the contribution of Gemini.
I did not verify the port reports of a complex transpose issue or an MPI failure on another installation.
The article gives no independent hardware reference, repeat distribution or full set of probe limits.

## HyperRoute gap analysis

I checked base `f97da370b99809a00c98aebed443b511c3269d28`.
I used [AGENTS.md](../../../AGENTS.md), [status](../../../STATUS.md), the [plan](../../PLAN.md), the [manual](../../../README.md),
the [architecture](../../ARCHITECTURE.md) and the [research index](../README.md).
I checked the [CUDA review](../ngspice-cuda-2026-12-25/NOTES.md), [CPU review](../ngspice-accel-2026-12-28/NOTES.md)
and [matrix review](../coreml-ngspice-accel-2026-12-28/NOTES.md) against the current source.

I read the item inventory with [the plan reader](../../../tools/plan_graph.py).
The table and the numbered sections each contain all IDs from 1 through 634.
I screened the full sections for solvers, devices, models, reuse, probes, events, workload selection and AI.
I compared each candidate with the relevant scope, tests and source.
The last 40 items include BV (595 to 597), BW (598 to 619) and BX (620 to 634).

**Implemented** means that the base contains the stated capability.
**Planned** includes incomplete work. **New** identifies a separate acceptance test.
**Excluded** gives the reason to omit an idea. The numbers in the last column identify the relevant items.

| Idea | Class | Existing scope or decision |
|---|---|---|
| Digital and analog IC automation, PDK setup, masks, wafer service and LVS | Excluded | Items 400 to 402 cover board design. IC process support needs a different scope. |
| Approved offline circuit examples | Implemented | 586 covers reuse across local projects. |
| Designer advice, private models, device choice and controlled updates | Planned | 587 to 589 and 620 to 634 cover local AI. Items 627 to 631 limit design trials to proposals and checks. |
| Cloud dependence, model control of design edits or automatic solver changes | Excluded | Preserve 286 and 620 to 634. No telemetry or AI in placement, routing, pour or DRC loops. |
| Extract R, L, C and mutual terms, connect ports and reduce passive RC | Implemented | 403 and 404. [Extraction](../../../src/pex_extract.cpp#L2337) already has resistance and time constant limits. |
| A second RCR reducer or an assumed transient bound from DC | Excluded | 403 already reduces networks. Use the original ports and the full transient reference for checks. |
| Local DC, AC, transient, noise, network and distortion analysis | Implemented | 404 and 479. The [native solver](../../../src/spice_sim.cpp) covers linear circuits. The optional engine extends the analyses. |
| Receiver checks, IBIS, probes, plots, parameter and standard value trials, model provenance | Implemented | 476, 478, 480 and 513. Keep the local sources and measurements. |
| PDN loss, rail impedance, load steps, capacitor models and thermal checks | Implemented | 45, 117, 343, 407, 477 and 554 to 556. IC grids cannot validate the board models. |
| Field conversion, stress checks, physical regime and budget | Implemented | 558, 559 and 562 to 568. Item 565 selects a physical analysis. It does not compare linear solver costs. |
| Larger thermal solves and external field solvers | Planned | 96, 560 and 561 remain open for work. Circuit LU does not replace those methods. |
| Portable real and complex CSC, pivot checks, residuals, symbolic reuse and identical numeric factors | Implemented | 572. [Sparse LU](../../../src/sparse_lu.cpp) already separates factorization and solve. |
| Accelerate, AMD, METIS, MT-METIS, scale, transpose, multiple columns and CPU recovery | Planned | 573 has a [comparison harness](../../../src/sparse_lu_accelerate.cpp). The Mac comparison remains open. |
| GPU assembly, FP64 direct and iterative methods, device work, Chord-Newton, hardware and memory limits | Planned | 210 and 405. [PEX trials](../../../src/spice_gpu.cpp#L278) already check CPU fallback and waveform error. Item 405 remains open. |
| Multi-GPU pools, host memory spill and parallel noise experiments | Excluded | 405 targets PEX transients. No local memory or noise profile supports a wider GPU task. |
| Metal emulation of FP64, unchecked FP32, fixed pivot suppression or weaker condition tests | Excluded | Retain the safeguards of 405, 572, 573 and 590. No evidence supports weaker checks. |
| Change counts, block structure, FP32 loss and candidate storage | Implemented | 590. The [diagnostic](../../../include/kr/sparse_sweep_diag.hpp) does not choose a solver. |
| L2-W updates, L2-K with old factors and parallel block refactors | Excluded | [Item 590 evidence](../../ARCHITECTURE.md#sparse-circuit-sweeps) shows 4,096 changed rows of 4,099 on the ladder. The extract had 1,999 unchanged steps after the first change. |
| General transistor engine, BSIM SIMD, device bypass, OpenVAF compiler and MPI distribution | Excluded | 404 delegates extended models. Item 405 covers CPU device work. No native transistor workload justifies a second engine. |
| SRAM compiler, yield, Monte Carlo farms and transistor optimization | Excluded | Keep board tolerance checks in 507 and component trials in 478 and 513. IC yield needs different models and evidence. |
| Import external decks, replicate vendor presets or offer another general simulator | Excluded | Use original circuits. The evidence does not establish a missing board analysis in 404 or 479. |
| Complete transient equivalence across sample grids and start conditions | New | **635** adds probe completeness, interval coverage and ordered event checks. Items 405 and 513 check errors and individual metrics. |
| Arena allocation for `CKTsetup`, fast deck input and process pools as separate products | Excluded | No local evidence isolates these costs. Keep the trial local and count preparations in 636. |
| Prepare a sweep once, reuse matrix destinations and derive plots from the full trial | New | **636** extends 478 across trials. Item 572 reuses factors. Item 405 prepares a separate GPU network. |
| Predict the benefit of a backend from structure and reuse on independent jobs | New | **637** compares fixed rules with total job costs. Items 405 and 573 check backends. Item 590 supplies observations. |
| Automatic use of the external cutoff, run time or a trained selector | Excluded | 637 checks a hypothesis offline. Keep the portable result. Items 135, 622 and 630 concern other decisions. |
| A routing speed claim, new router backend or replacement for the CPU verifier | Excluded | Items 19, 202 and 206 to 217 concern router workloads. No circuit test measures a path search. |

One resistor change affected only two rows in the item 590 reference.
This case can justify a separate measurement if large sweeps exhibit the same pattern.
The present data give no cost comparison with a fresh factorization.

The [sweep loop](../../../src/schematic_sweeps.cpp#L265) extracts a nominal circuit once.
Each trial still calls [the simulator](../../../src/spice_sim.cpp#L1569), which compiles the deck.
The [plot path](../../../src/schematic_sweeps.cpp#L228) can repeat the solve with fewer output points.
The [sparse path](../../../src/spice_sim.cpp#L673) builds new columns when the coefficients need a new stamp.
These are specific opportunities for item 636. They do not establish a speed gain.

## Licenses and clean-room limits

- [TR-1um](https://github.com/OpenSUSI/TR-1um/blob/79d27a16/LICENSE) and [OpenYield](https://github.com/ShenShan123/OpenYield/blob/05f34cdb/LICENSE) state Apache-2.0 at the root.
  Check separate IP, model and data terms before use.

- [ngspice-cuda](https://github.com/kentaroy47/ngspice-cuda/blob/d65dc380/LICENSE) and [ngspice-accel](https://github.com/jun1okamura/ngspice-accel/blob/e0d76f73/LICENSE) state BSD-3-Clause for their contributions.
  [ASAP7](https://github.com/The-OpenROAD-Project/asap7/blob/master/LICENSE) and [BeGAN](https://github.com/UMN-EDA/BeGAN-benchmarks/blob/f7ce3d1d/LICENSE) also state BSD-3-Clause.

- [Xyce-accel](https://github.com/jun1okamura/Xyce-accel/blob/a86c763a/LICENSE) states GPL-3.0-or-later.
  [KLU](https://github.com/DrTimothyAldenDavis/SuiteSparse/blob/dev/KLU/Doc/License.txt) states LGPL-2.1-or-later.
  The host simulators, compiler, SDKs, CUDA and cuDSS have separate terms.

- I found no license in the article for reuse of its figures.
  I copied no external code, models, datasets, decks, figures or patches.
  The report is reference material only. Use independent fixtures and local files.
  No new dependency, service, telemetry or design mutation results from this review.
