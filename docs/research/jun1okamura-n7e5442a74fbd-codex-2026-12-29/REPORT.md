# Technical Review of Accelerated Circuit Simulation

## Executive Summary

- **Article scope:** On **29 December 2026**, jun1okamura reported tests of two SPICE simulator modifications on an Apple M5 Max. The article grew out of open-chip design work and discussions with Gemini. It does not report a PCB-router test. Article. [1]
- **CPU, not Apple GPU:** The Apple variants use the CPU-based Accelerate sparse solver. The CUDA project uses an NVIDIA GPU for substantial linear-algebra work. They are different implementations on different machines. Apple; CUDA project. [18] [12]
- **A large result has a specific baseline:** The article's approximately **290×** result is the reported conservative transient-time ratio for one generated ASAP7-based case against single-threaded Homebrew ngspice with KLU. It is not a general SPICE or routing speedup. Article figure; release report. [2] [10]
- **The SRAM figures are weaker evidence:** Their displayed configurations fall back to KLU. Against the stock baselines, the shown improvements are approximately **1.24–1.32×** for ngspice and **1.01–1.07×** for Xyce. The article's broad “about 2×” summary does not describe all four of these ratios. ngspice figure; Xyce figure. [4] [5]
- **Setup can dominate:** In one reported power-grid case, factorization became faster while complete ngspice wall time increased. Measure parsing, setup, solving and total time separately. Benchmark report. [13]
- **Recommended use:** Profile an optional, local circuit-analysis stage first. Keep the existing solver and a safe fallback. Do not claim a router speed gain without a separate router experiment. The cited tests do not establish one. Article; benchmark scope. [1] [25]

## Article and Experimental Scope

**The article tests simulator specialization, not a general-purpose design tool.** Its title means *“Speeding Up SPICE with Apple Accelerate.framework.”* The author is identified as **jun1okamura**. The page shows **29 December 2026, 15:49**; it does not state a time zone in the displayed text. Original article. [1]

The author says earlier work used Gemini to automate digital and analog designs for **OpenSUSI-MPW** with the **TR-1um** process design kit. A post about the CUDA project's **363×** transient result then led the author to ask whether a Mac could also run SPICE faster. The author used Gemini to discuss the approach and implement tests for ngspice and Xyce. The reported work is an engineering experiment, not an independent audit of Gemini's output. Article. [1]

The author first reports a generated ASAP7-based transient benchmark for ngspice. The author then tests an Accelerate backend for Xyce. Finally, the author uses OpenYield SRAM circuits as a counterexample in which device-model work can matter more than LU factorization. The author concludes that designers can choose between a broadly tested simulator and one optimized for a particular circuit. That is a proposed direction, not proof that either implementation is ready for all production designs. Article. [1] [1] [1]

**Access limits:** The Japanese article was available. Text renderings of all four result figures were also available: ngspice, Xyce, ngspice with SRAM, and Xyce with SRAM. The figure readings below use those text renderings and the associated project reports; ambiguous labels remain a limit. Two attempted public note API endpoints returned **404**. The article did not require them for text access. This review did **not** run the simulators or independently measure their results. [2] [3] [4] [5]

## Circuits, Models, and Baseline

**The three process contexts are not the same workload.** TR-1um explains the author's motivation. It is not identified as the process used in the article's timed ASAP7 or OpenYield cases. OpenSUSI describes TR-1um as an NDA-free **1 µm CMOS** kit based on Tokai Rika material. The 2026 MPW repository is a shuttle aggregation project. The public TR-1um release **v2.2701.0** identifies DRC, mask-preparation and LVS updates. It does not identify the exact TR-1um revision used in the author's earlier design work. TR-1um; release. [6] [7]

| Context | What the source describes | Limit on comparison |
|---|---|---|
| TR-1um | Open 1 µm CMOS design kit and MPW workflow | Motivation, not the timed benchmark shown in the article. |
| ASAP7 test | Generated comparator, active chains and a three-dimensional resistance, capacitance and coupling mesh | A synthetic PEX-like test, not a demonstrated extraction from a fabricated chip. |
| OpenYield | Generated full-transistor 6T SRAM with distributed wiring and 45 nm predictive models | A different topology and device workload; not the ASAP7 comparator. |
| BeGAN | Public chip power-grid SPICE netlists | Useful for DC grid experiments, but not a PCB measurement. |

The ASAP7 benchmark description describes a **0.70 V** StrongARM comparator, buffer chains and a generated RC-plus-coupling mesh. It uses predictive **BSIM-CMG 107** FinFET models. The ngspice port uses OpenVAF and the Open Source Device Interface, or OSDI. Xyce converts the cards to its native level-107 model. Conversion and different integration settings need validation; a common model name alone does not prove equal behavior. ASU says ASAP7 is a research aid and its designs are **not manufacturable**. [8] [8] [14] [29]

The OpenYield paper describes generated SRAM netlists and FreePDK45 support. The Xyce benchmark report identifies full-transistor 6T read cases with **45 nm PTM BSIM4**, distributed RC, nominal conditions and `REAL_CELL_MODE=0`. It refers to OpenYield **v2.2.0**, but does not identify the exact OpenYield commit and input hashes used for the article figures. The current project describes its default wire geometry as illustrative, not extracted metal. Do not treat either predictive model as measured PCB or foundry data. [22] [9] [9] [17]

For a reproducible starting point, the ngspice port has v0.1.0, commit **`fc6ab5bc`**. The Xyce port has v0.2.1, commit **`405fea99`**, with Xyce **7.10.0** and Trilinos **16.1.0**. The earlier CUDA v1.0.0 is commit **`5d08ffd3`**. The OpenYield report is not present in the tagged Xyce release at its current report location; later repository commits contain it. These tags therefore do not by themselves reproduce every article figure. Pin the simulator, model cards, generator, generated deck, options and their hashes together. [19] [20] [21] [11] [30]

The projects state **BSD-3-Clause** for the ngspice and CUDA ports and **GPL-3.0-or-later** for the Xyce port. OpenYield and TR-1um state **Apache-2.0**; ASAP7 states **BSD-3-Clause**. CUDA and cuDSS are separate dependencies. Review the actual model files, build dependencies and redistribution terms before shipping any integration. A repository license does not settle all of those terms. ngspice port; Xyce port; CUDA license; ASAP7. [23] [24] [12] [31]

## Solver Methods and Implementation

**The useful idea is to match the solver to the matrix and the whole job.** SPICE repeatedly linearizes nonlinear devices and solves sparse equations. Sparse LU factors a matrix into components that make repeated solves possible. **FP64** reduces rounding risk, but it does not guarantee convergence or correct circuit behavior. Ideal sources, tiny resistances, poor scaling and near-singular networks can still cause trouble. Apple's sparse-solver documentation distinguishes direct and iterative methods. The KLU paper describes a circuit-oriented unsymmetric solver with block-triangular decomposition and fill-reducing ordering. [27] [16]

**Order and fill.** Factorization can create nonzero entries that were not in the input matrix. This is *fill*. It changes memory use and run time. MT-METIS uses multithreaded nested dissection to choose an order; it is not the numerical LU solver. Apple says order quality and ordering cost vary, and recommends testing alternatives for a given use. Its API lists MT-METIS from **macOS 26** and sparse LU from **macOS 15.5**. The port reports tests on M5 Max and macOS 27.2.1, not all older Macs or operating-system versions. Apple ordering; Apple LU; port limits. [15] [32] [23]

**Reuse and failure recovery.** Symbolic structure can be reused when the matrix pattern stays fixed. Numerical values can still change at each nonlinear iteration. Apple's refactor documentation-8vrf5) requires the same sparsity structure. The ngspice port describes **L2-W** as a cached Woodbury correction for suitable small changes, and **L2-K** as a stale-LU preconditioner for a residual-checked iterative solve. These are not permission to reuse stale factors without checking the current equation. The port reports pivot escalation and a residual target. A stale-factor test on SRAM increased Newton iterations and made the run slower, despite many linear-solve hits. Rebuild or fall back when the pattern, pivot quality, residual or nonlinear convergence requires it. Apple-8vrf5); port settings; rejected test. [28] [10] [13]

**Reduction and device work.** RCR reduction removes selected passive network detail. A method that preserves DC behavior can still change transient or high-frequency behavior. Keep the unreduced network as a reference, preserve required observation terminals and test the frequency range. The CUDA project says its conservative preset disables RCR; its moderate preset uses bounded reduction and other changes to stepping and iteration. Thus, conservative and moderate are not identical experiments. For the tested SRAM cases, OpenMP device evaluation and KLU fallback can matter more than switching LU libraries. An arena allocator can reduce repeated setup allocations; it does not reduce the mathematical work of every solve. Measure its setup and memory effects separately. CUDA presets; SRAM report; article. [12] [9] [1]

The Apple ports use CPU Accelerate; they do not use CUDA or Metal GPU acceleration. The CUDA design overlaps GPU assembly and solving with CPU OpenMP device evaluation. The ports also report a complex transpose/multiple-right-hand-side workaround, and Xyce reports an MPI runtime problem on its tested setup. These are project reports, not independent vendor confirmations. Test the exact analysis and platform before use. Apple; CUDA architecture; Xyce limits. [18] [12] [24]

## Results, Accuracy, and Comparability

**Every speed ratio needs a named numerator and denominator.** In this section, a speedup is baseline time divided by candidate time. The results are the project authors' measurements, not measurements made for this review.

| Comparison | Reported scope and baseline | Interpretation |
|---|---|---|
| Article ngspice, ASAP7 xlarge | Homebrew KLU transient versus conservative port transient | About **290.5×**; moderate gives about **357.4×** under a different preset. |
| CUDA motivation | Single-thread CPU KLU versus one Ada GPU, generated PDK-free large RC mesh | About **363×** in moderate mode; this is not the Mac ASAP7 result. |
| Article Xyce, ASAP7 xlarge | Xyce KLU elapsed versus Xyce Accelerate elapsed | About **60.4×** overall; the reported linear-solver ratio is larger. |
| Article OpenYield | Each simulator's stock KLU versus its shown fallback configuration | Much smaller gains; the shown fallback uses KLU rather than Accelerate LU. |

The tagged ngspice report gives the ASAP7 xlarge transient times as **5,455.50 s** and **18.78 s** for stock and conservative, respectively. It reports **5.19 µV RMS** for that conservative comparison. The moderate result is **15.26 s**, with **0.87 mV RMS**. It also reports **942** iterations, **178** accepted and **65** rejected steps for the stock trajectory, and says conservative followed the same trajectory. These figures support a result for that setup, not a universal accuracy bound. [10]

The initial figure says its bars are full measured runs, but the release report identifies the headline ratios as **transient times** and lists wall times separately. For the PDK-free large case, for example, the reported conservative transient ratio is **56.1×**, while its wall-time ratio is **53.0×**. Do not call the transient ratio an end-to-end ratio. The CUDA benchmark also states that its PDK-free transient ratio excludes one-time parse and symbolic setup. Its **363×** uses moderate mode; conservative is reported as **170×** on that case. [2] [10] [12] [33]

For Xyce, the ASAP7 report reports no RCR for the native-model comparison. It reports approximately **60.4×** elapsed and **102.5×** linear-solver speedup for xlarge, with an RMS comparison to Xyce KLU. It reports six accelerated runs across two sizes and three process corners, with no reported singular matrices and a passing comparator decision. The ngspice report describes **12** size, corner and preset runs. These are case counts, not repeated timing samples or a statistical confidence interval. A passing decision and a small reported RMS do not establish all-node, all-corner or hardware accuracy. [14] [11] [10]

The two OpenYield figures need extra care. The ngspice chart's displayed stock-to-fallback ratios are about **1.32×** and **1.24×** for 16×16 and 32×32. The Xyce chart's corresponding ratios are about **1.01×** and **1.07×**. Some larger annotations compare against a slower **pre-gate Accelerate** run, not against stock KLU. The project subsequently reports other optimized configurations; do not substitute their times for the article's figures. ngspice figure; Xyce figure; optimization report. [4] [5] [9]

The SRAM comparison also has a functional limit. The report says the native Xyce case produced a clean output transition, but the converted ngspice case used **UIC** to skip the normal operating-point calculation and had a lower sense-enable peak. The non-UIC ngspice operating-point attempt timed out. Similar matrix size is therefore not proof of equivalent SRAM operation. The report calls the optimization measurements single-run results. It does not provide a timing distribution for the article figures. SRAM report. [9] [9]

Setup is a separate decision. In one BeGAN report, the reported factorization metric improved from **91.1 ms to 31.7 ms**, but wall time changed from **15.955 s to 18.048 s**. Parsing dominated that single-point job. The current OpenYield project also says its full current screen is incomplete and a 256×256 operating point remains unresolved. Neither a successful solver exit nor a few passing waveforms proves yield or convergence for other cases. [13] [17]

## Offline PCB Application and Tests

**Use the evidence for an optional analysis component, not for the router itself.** A PCB router may use geometry and graph algorithms without solving SPICE matrices. First profile the actual tool. If it has local power-integrity or signal-integrity simulation, measure those stages separately from route generation, design-rule checks and file handling. The public BeGAN netlists offer repeatable chip-grid examples for a solver experiment, but their current maps and IC geometry are not PCB validation. [25] [13]

Use this clean-room test sequence:

1. **Freeze the input.** Create small public or independently generated circuits: a resistor divider, a grounded grid, an RC ladder, coupled lines where the selected solver supports them, and a deliberately floating network. Add representative PCB power and parasitic networks only when their geometry, material data, current loads, models and units are known. Keep all inputs and execution local.
2. **Establish a reference.** Use the existing local solver with declared tolerances and no reduction. Check simple cases against analytic answers. For other cases, compare a second suitable solver where possible. A DC grid and an active transient need different checks.
3. **Measure the complete job.** Record cold and warm wall time, parsing, matrix construction, ordering, symbolic work, numerical factorization, solves, model evaluation, output, peak memory, thread count, iterations and failures. Report setup-inclusive and simulation-only ratios separately. Repeat runs and report the sample count and spread. The BeGAN result shows why a faster factorization alone is not enough. Benchmark report. [13]
4. **Change one feature at a time.** Compare ordering, solver, factor reuse, thread count, allocation and reduction in separate tests. A size threshold alone is not enough: the SRAM report shows large matrices with low fill for which forced Accelerate loses to KLU. Keep the fallback available, and measure the cost of choosing it. SRAM report. [9]
5. **Check the electrical result.** Before testing, set acceptance limits for residuals, node voltages, currents, timing, power, frequency response and relevant worst-case margins. Compare unreduced and reduced networks at retained terminals and over the required time and frequency range. Test small resistances, disconnected nodes, strong coupling, switching loads and near-singular cases. A DC match alone is not a transient or high-frequency qualification. Reduction description; ngspice convergence guidance. [12] [34]
6. **Test repeatability and rejection.** Pin source commits, compiler, libraries, model and deck hashes, OS, hardware, settings and seeds. Fix input ordering and thread policy. Check repeated outputs against a declared bitwise or numerical requirement. Reject missing output, nonfinite values, failed residuals, unexplained waveform differences, invalid models, silent convergence recovery, or a total-time or memory regression beyond the predeclared limit. Preserve failed attempts. Do not count a timeout as a pass. The OpenYield validation notes also distinguish numerical completion from electrical checks. [26]

Run a separate controlled router experiment only if a proposed change actually affects the router. Compare identical board inputs, routing rules, deterministic seeds, outputs, violations and complete wall time. Verify connectivity, clearances and electrical results independently. Do not infer a routing gain from a simulator benchmark. No cloud service, telemetry or AI control of design changes is required for these tests.

## Synthesis

The evidence supports three decisions. **For high-fill simulation**, test an alternate sparse solver and account for ordering and setup. **For model-heavy simulation**, profile device evaluation and retain a good low-fill solver. **For a PCB workflow**, measure the actual local analysis and verification stages before changing anything. The best choice depends on electrical accuracy, complete wall time and memory, not on one factorization ratio. Apple ordering; SRAM report; power-grid report. [15] [9] [13]

Start with an opt-in, offline prototype and an unchanged reference path. Accept it only for the tested workload and stated error limits. The available sources do not prove general SPICE correctness, PCB correlation, a production yield estimate, or any router speedup.

## References

1. *Apple Accelerate.framework による SPICE 高速化｜jun1okamura*. https://note.com/jun1okamura/n/n7e5442a74fbd
2. *assets.st-note.com*. https://assets.st-note.com/img/1798503562-gTFM4sdUrKZ0quyDGXRbL1Hx.png?width=1200
3. *assets.st-note.com*. https://assets.st-note.com/img/1798517055-Pbjud2CaGlornpE5mNBRvXQh.png?width=1200
4. *assets.st-note.com*. https://assets.st-note.com/img/1798518189-XPdBh2oet6jsNrF9pyx1DVJ3.png?width=1200
5. *assets.st-note.com*. https://assets.st-note.com/img/1798518219-uwJPdjx6eytDU5Y4QWSMBphE.png?width=1200
6. *GitHub - OpenSUSI/TR-1um*. https://github.com/OpenSUSI/TR-1um
7. *Release Version 2.2701.0 · OpenSUSI/TR-1um · GitHub*. https://github.com/OpenSUSI/TR-1um/releases/tag/v2.2701.0
8. *ngspice-cuda/bench/asap7_osdi/README.md at main · kentaroy47/ngspice-cuda · GitHub*. https://github.com/kentaroy47/ngspice-cuda/blob/main/bench/asap7_osdi/README.md
9. *Xyce-accel/docs/step5_began_and_openyield.md at main · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/blob/main/docs/step5_began_and_openyield.md
10. *ngspice-accel/README.md at v0.1.0 · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/v0.1.0/README.md
11. *Xyce-accel/README.md at v0.2.1 · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/blob/v0.2.1/README.md
12. *GitHub - kentaroy47/ngspice-cuda: Up to 380x faster simulation in ngspice via FP64 CUDA cuDSS · GitHub*. https://github.com/kentaroy47/ngspice-cuda
13. *ngspice-accel/docs/began_openyield_benchmarks.md at main · jun1okamura/ngspice-accel · GitHub*. https://github.com/jun1okamura/ngspice-accel/blob/main/docs/began_openyield_benchmarks.md
14. *Xyce-accel/docs/step4_asap7_benchmarks.md at main · jun1okamura/Xyce-accel · GitHub*. https://github.com/jun1okamura/Xyce-accel/blob/main/docs/step4_asap7_benchmarks.md
15. *SparseOrderMTMetis | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparseordermtmetis
16. *Algorithm 907: KLU, A Direct Sparse Solver for Circuit Simulation Problems: ACM Transactions on Mathematical Software: Vol 37, No 3*. https://dl.acm.org/doi/10.1145/1824801.1824814
17. *GitHub - ShenShan123/OpenYield: This project is a open-source yield analysis for SRAM circuits · GitHub*. https://github.com/ShenShan123/OpenYield
18. *Accelerate Overview - Apple Developer*. https://developer.apple.com/accelerate/
19. *Ngspice Accel*. https://api.github.com/repos/jun1okamura/ngspice-accel/git/tags/94146014b98b89efcc284a8eadbe16d39dfc5ab1
20. *Xyce Accel*. https://api.github.com/repos/jun1okamura/Xyce-accel/git/tags/dd355a5697eb2ec24e20f3d49744fed3e2e1ae3b
21. *Ngspice Cuda*. https://api.github.com/repos/kentaroy47/ngspice-cuda/git/tags/753c3fd888b050ebb0f20203f841d94c3c7e97fa
22. *: An Open-Source SRAM Yield Analysis and Optimization Benchmark Suite*. https://arxiv.org/html/2508.04106
23. *GitHub - jun1okamura/ngspice-accel: Native Apple Silicon (Accelerate FP64 LU + ARM64 NEON BSIM4v5) accelerator for ngspice-47 on macOS — zero CUDA · GitHub*. https://github.com/jun1okamura/ngspice-accel
24. *GitHub - jun1okamura/Xyce-accel: Native Apple Silicon (Accelerate FP64 LU) Amesos2 sparse solver backend for Xyce 7.10.0 on macOS — zero CUDA · GitHub*. https://github.com/jun1okamura/Xyce-accel
25. *GitHub - UMN-EDA/BeGAN-benchmarks · GitHub*. https://github.com/UMN-EDA/BeGAN-benchmarks
26. *OpenYield/docs/DEVELOPMENT.md at main · ShenShan123/OpenYield · GitHub*. https://github.com/ShenShan123/OpenYield/blob/main/docs/DEVELOPMENT.md
27. *Sparse Solvers | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparse-solvers-library
28. *SparseRefactor(_:_:) | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparserefactor(_:_:)-8vrf5
29. *Welcome | Predictive PDK (ASAP)*. https://asap.asu.edu/
30. *Xyce Accel*. https://api.github.com/repos/jun1okamura/Xyce-accel/commits?path=docs/step5_began_and_openyield.md&per_page=5
31. *GitHub - The-OpenROAD-Project/asap7 · GitHub*. https://github.com/The-OpenROAD-Project/asap7
32. *SparseFactorizationLU | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparsefactorizationlu
33. *ngspice-cuda/README.md at v1.0.0 · kentaroy47/ngspice-cuda · GitHub*. https://github.com/kentaroy47/ngspice-cuda/blob/v1.0.0/README.md
34. *ngspice user manual*. https://ngspice.sourceforge.io/docs/ngspice-manual.pdf
