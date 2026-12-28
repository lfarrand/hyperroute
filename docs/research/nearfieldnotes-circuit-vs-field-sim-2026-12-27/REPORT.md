# Deterministic PCB Electromagnetics: Evidence and Roadmap

*Assessment date: 27 December 2026. Numerical results below are simulations unless explicitly identified as measurements. Recommendations are engineering judgments, not claims that a feature is absent from your existing codebase.*

## Executive Summary

- **Combine circuit and field models:** Near Field Notes 91 reports **48.98 V** for a circuit-only motor-driver simulation versus **81.15 V** with extracted board parasitics, against an **80 V** transistor rating. The latter is a modeled warning, not a measured failure. Prioritize a traceable, validated field-to-circuit path. [1] [1]
- **Model uncertainty can dominate the verdict:** In the same example, changing assumed capacitor-branch damping from **0.3 Ω to 3 Ω** reduces the modeled peak from about **81 V to 60 V**. Report sensitivity and an unresolved status rather than a binary pass. [1]
- **Localize expensive work:** The switching-loop field run used **5.98 million cells**, **1,009 seconds**, and **25 threads**; a connector example used **40.3 million cells** and **77 minutes**. Cutouts, mesh controls and repeatability are prerequisites for routine local use. [1] [1]
- **Adopt unit-test discipline, not an agent dependency:** PCBUnit evaluates **15 boards**, organizes part-by-physics checks and makes unresolved cases into bench plans. Its whole-board compute comparison includes an estimated **25,900 core-hours**, not a completed exhaustive run. Reuse the protocol with deterministic local checks. [7] [7]
- **Treat learned EM claims as screening evidence:** Arena’s paper reports **0.13 s versus 275 s**, approximately **2,100×**, under its stated benchmark; a website’s **>10,000×** is a separate marketing claim, not the same measured comparison. Public evaluation labels are simulated rather than measured. [9] [10] [12]
- **Analog benchmark scores are task-specific:** Analog Design Bench reports a best configuration around **98.7%**; AnalogLayoutWorld reports **70.8%** acceptance for a particular configuration. Neither measures PCB field-solver accuracy or proves general electrical signoff. [16] [17]
- **Build around existing open tools:** Palace, openEMS and PyPEEC address different regimes; existing KiCad/Gerber bridges already perform parts of the proposed workflow. Integrate and verify them before building another solver or importer. [19] [20] [21] [26]
- **Best first investment:** A versioned region/port/stackup contract, followed by convergence checks, passive circuit coupling and physical fixtures, offers a more defensible local roadmap than reproducing proprietary models. [26] [31] [34]

## What the Moteus Example Actually Establishes

**The result is a warning about interaction, not proof of an 80 V part failing in hardware.** Michael Walker’s Note 91, published **26 December 2026**, uses a moteus-c1 r1.2 half bridge to distinguish a part-dominated circuit question from a copper-geometry question. The moteus repository provides the board revision; the project identifies Apache-2.0 licensing. Verify the license and provenance of each incorporated hardware and device-model file separately. [1] [6] [39]

The circuit uses a **Toshiba TPN19008QM** FET and **TI DRV8323S** driver, at **48 V and 10 A**. Circuit-only ngspice predicts a **48.98 V** peak; combining it with board inductance gives **81.15 V**, above the FET’s **80 V** rating. The extraction reports **1.83 nH at 150 MHz** from an openEMS model with **5,976,048 cells**, taking **1,009 seconds on 25 threads**. The analysis uses additional field runs to separate the gate and capacitor branches; the reported **62/38 current split** is conditional on that model and geometry. Do not substitute the single number for a multiport representation without checking the topology. [1] [1]

Important uncertainties are explicit: device characteristics are fitted, the capacitor-branch **0.3 Ω** damping is an assumption, and **3 Ω** produces approximately **60 V**, dramatically changing the apparent rating margin. There is no published oscilloscope validation of this exact peak in the note. Probe loading, package and pad inductance, capacitor ESR/ESL, temperature, operating point and model bandwidth can all alter the result. Package parasitics already inside a transistor model must not be counted twice. Use the simulation to prioritize a measurement and bound assumptions, not to assert a field failure. [1]

The companion notes broaden the use cases without removing these limitations:

| Companion | What it contributes | What it does **not** establish |
|---|---|---|
| Note 4: half-bridge drive | A **16-setting, 10 mA–1 A** driver-current sweep illustrates ringing versus switching speed, and the importance of gate-loop inductance. | A universal best gate current; the modeled circuit and package/probe assumptions matter. [2] |
| Note 1: ground under connector pads | A **327-run** field sweep explores a local geometry change around high-speed pads. | General measured SI performance: it uses idealized materials and omits important pad, pin and protection details. [3] |
| Note 8: eye diagrams | Statistical extrapolation changes an illustrated opening from **82% at 10⁻⁵** to **70% at 10⁻¹²**. | A measured full channel: omitted package, connector, vias and crosstalk can matter. [4] |
| Note 20: FET choice | At **48 V, 10 A, 30 kHz**, conduction and switching losses trade off, with a modeled crossover near **290 mA** gate drive. | A general part ranking; hand-fitted models and omitted package, temperature and driver effects constrain it. [5] [5] |

The connector example’s **40.3 million cells and 77 minutes** is a distinct simulation, not a scaling law for the moteus loop. Runtime, memory and error depend strongly on local detail, domain, bandwidth, boundary conditions, solver and hardware. [1]

## PCBUnit and the Cost of an Electrical Verdict

**PCBUnit’s transferable insight is a structured evidence pipeline, not automatic assurance that every board-level effect has been modeled.** The Johns Hopkins–led paper, Unit Tests for Circuit Boards, submitted **16 December 2026**, organizes checks across parts and physics. It uses different simulators according to the physical regime, grounds limits in datasheets, records verdicts and sends ambiguous cases to an ordered bench plan. Its project page says code is **coming soon**; the paper and examples are public, but a complete public implementation should not be assumed. [7] [7] [8]

The reported evaluation includes **15 open-source boards**, **1,440 parts** and **5,760 part-by-category cells**. These are coverage units, not 5,760 independent physical measurements. The paper’s estimated **25,900 CPU core-hours** for an exhaustive higher-fidelity approach is a cost comparison, not proof that those solves were actually run. The project’s HackRF example reports **42 of 45** reported violations as real and **1,540 checks in 0.27 CPU core-hours**; those are the authors’ evaluation and its inexpensive checks should not be mistaken for 1,540 full-wave runs. [7] [8]

For implementation, represent each check by board revision and asset hashes; target component, net and operating condition; explicit source and version of every limit; test method; numerical result and interval; and **pass, fail or unresolved**. Record which effects and couplings were omitted. Order manual measurements by severity, plausible exposure and cost, but keep the weighting and its assumptions visible. The PCBUnit authors explicitly identify whole-board effects as future work. Therefore, a cutout must preserve the relevant return paths and surrounding coupling rather than equating an isolated component test with system-level coverage. [7] [7]

A useful acceptance criterion is an independent replay of the saved artifact, not the system’s own assertion that it passed. In particular, a result near a rating remains unresolved if mesh variation, parameter sensitivity or measurement uncertainty straddles the limit. Reuse existing rules and solvers; the incremental product is their provenance, orchestration and uncertainty contract—not a second implementation of an existing audit.

## Surrogates and Analog Benchmarks: What Transfers

**The transferable value is a testable interface and independent evaluation, not a basis for replacing local physics with a proprietary prediction.** Arena Physica’s Heaviside paper, dated **18 December 2026**, describes a **340 million-parameter** model trained on roughly **250,000 simulations** across **25 structure families**. Its examples use approximately **8 mm × 8 mm** structures, Palace-derived labels and sampled frequencies and fields. The paper reports **0.13 seconds** for inference versus a **275-second median** Palace comparison under its stated setup, about **2,100×**. The A10G inference context and solver conditions must accompany that ratio; it is not a full-board end-to-end speedup. [9] [9] [9]

The Heaviside-1 product page also advertises **more than 10,000×** speedup. Different workloads, baselines and measurement boundaries can explain different figures, but the public material does not make them interchangeable. Heaviside-2, announced **15 December 2026**, claims a **1-billion-parameter** model and expanded far-field, antenna and SerDes coverage. Its vendor-reported EMVal results include **0.55 dB S-parameter error** and **22.8% near-field error**, each under the published metric and test distribution—not a guaranteed tolerance on an arbitrary board. [10] [11] [11]

EMVal offers a public **500-structure** evaluation set, but its labels are simulation outputs, **not instrument measurements**, and its **CC BY-NC 4.0** data license restricts commercial use. Public data availability is not a grant to redistribute proprietary model weights, and no public Heaviside weights or independent exact-model reproduction were established here. Use a deterministic analytic bound or validated reduced-order model for local pre-screening; reserve full-wave and measurement for the decisions that need them. [12] [12]

Mach42’s Discovery Platform describes physics-aware neural emulation around circuit simulation. Its **4 December 2026** DVCon account describes a differentiable JAX-based circuit simulator and Verilog-A work, while its **2 March 2026** whitepaper is gated. These are company descriptions, not a publicly reproducible, independently verified speed-and-accuracy benchmark for PCB fields; neither code nor model weights were established as openly available. Do not infer support for local AGPL redistribution or use it as a solver requirement. [13] [14] [15]

The two analog benchmarks target different problems. The **17 December 2026** Analog Design Bench paper describes **50** expert-sourced SKY130 circuit tasks, ngspice-based verification and a best reported configuration of approximately **98.7%**. The **12 November 2026 v1** AnalogLayoutWorld paper has **40** fixed-netlist SKY130 layout tasks and evaluates DRC, LVS, extraction and post-layout performance; **70.8%** is acceptance for one reported configuration, not the overall benchmark pass rate. Its later abstract gives a different aggregate acceptance from v1, so version-specific numbers should not be mixed. These are IC-agent benchmarks, not measurements of PCB EM accuracy. Their useful lesson is a fresh, independent verifier and explicit acceptance contract. Analog Design Bench’s software and task content have different licenses; its noncommercial task data must not be silently bundled into a commercial product. [16] [17] [17] [17] [18]

## Solver, Geometry and Circuit-Coupling Choices

**Use complementary local backends behind one contract; no source establishes a universal accuracy or runtime ranking for PCB cutouts.** The table describes the upstream projects, not a guarantee of identical behavior in every release. Pin versions, platforms, compiler flags and solver settings; deterministic inputs and execution make results reproducible within a stated numerical tolerance, but parallel floating-point reductions need not be bitwise identical. [19] [20] [21]

| Tool | Regime and useful output | Scaling, integration and license considerations |
|---|---|---|
| Palace | 3D FEM: driven fields and ports, plus electrostatic capacitance and magnetostatic inductance options; useful for SI/RF cutouts and multiport coupling. | Apache-2.0; headless and parallel. Needs an external mesh. Mesh/refinement and frequency-sweep costs depend on geometry; adaptive circuit synthesis needs validation, especially outside the fitted band. [19] [40] [31] |
| openEMS | EC-FDTD time-domain full-wave fields, ports and broadband responses; a direct match to the Note 91 workflow. | GPL-3.0; headless scripted workflows exist. Cartesian mesh, fine features, time step and large domains can dominate resources. Convergence is case-specific. [20] [1] |
| PyPEEC | Quasi-magnetostatic voxel/PEEC current and frequency-dependent R/L; useful for compact power loops and current crowding. | MPL-2.0 core with additional dependency/license considerations; not a dielectric-capacitance or general full-wave replacement. Regular voxels can inflate small-feature costs. [21] [21] |
| FastHenry2 / FasterCap | Quasi-static conductor R/L and electrostatic capacitance extraction respectively. | FasterCap identifies LGPL-2.1; FastHenry distributions and branches have differing histories and terms. Audit the exact branch and dependencies before bundling; do not assume all are MIT-licensed. [22] [23] [41] |
| Elmer | General multiphysics FEM, useful where electrical and thermal boundary conditions interact. | GPL/LGPL mixture; audit each used component. More general setup is not automatically a faster PCB workflow. [42] [24] |
| Meep | General FDTD fields and wave propagation. | GPL-2.0; local/headless but not a turnkey PCB importer or a drop-in electrical signoff tool. [25] |

**Geometry is already an ecosystem, not a blank slate.** gerber2ems and Antmicro’s KiCad wrapper already perform important geometry preparation, selection and grid steps. pcbmodelgen, PCB EM Lab, FieldForge and Z2 EMS also advertise relevant paths. Their actual topology coverage, mesh failures, port assumptions and version-specific licenses differ. FieldForge itself identifies measurement validation as unfinished. Evaluate existing tools on the target boards before implementing any overlapping importer or mesher. [26] [27] [28] [29] [30] [30]

For coupling, preserve port order, orientation, reference impedance, return conductor and frequency range. Palace can synthesize circuit representations; scikit-rf supports vector fitting, passivity checks/enforcement and SPICE subcircuit export. ngspice has applicable transfer-function and newer RF interfaces, but version and analysis-mode support must be tested: an AC Touchstone import is not automatically a valid transient model. Check stability, causality, passivity, out-of-band behavior and fit residuals before using the model in a switching transient. [31] [43] [33] [44]

**License architecture:** use versioned, file-based subprocess interfaces where feasible; do not assume that invoking a separate executable resolves every distribution or combined-work question. GPL-3 tools can be compatible with an AGPL-3 distribution under applicable terms, but linking, modifications, network use, source-offer obligations and mixed dependencies require counsel’s review. Gmsh is GPL-2-or-later with stated exceptions; scikit-rf is BSD-licensed; ngspice contains components under multiple terms. Treat data/model licenses separately from code licenses. [36] [37] [38]

## Recommended Clean-Room Work Packages

All packages are **local-first**: deterministic C++20 core where geometry or numerical throughput warrants it; Python for job generation, orchestration and test harnesses; browser UI only as a local artifact viewer, never as a required cloud service. Browser output must not be the authoritative numerical record. Effort labels are relative engineering estimates, not vendor quotes: **S** = small, **M** = moderate, **L** = large. Before starting, map each package to existing and planned capabilities; extend an existing implementation when present. Primary-source dates below are publication dates where available, otherwise the source is identified as undated and reviewed on the assessment date.

### 1. Versioned region, stackup and port contract

**What and gap:** Specify copper, vias, dielectric/loss, thickness, ROI boundary, included components, ports and returns in a solver-neutral, hashable schema. Existing importers already do parts of this; the missing capability to test for is lossless, reproducible exchange among the chosen tools—not polygon import itself. **Source:** Note 91, **26 Dec 2026**; gerber2ems, undated repository. **Local work:** C++20 geometry kernel or existing board API; Python schema/job adapter; browser overlay of included and excluded copper. **Benefit:** motor-driver loops and high-speed connectors; eliminates silent return-path and stackup mismatch. **Effort:** M. **Risk:** cut boundaries can remove real coupling; respect importer licenses. **Cheapest falsification:** export one two-port coupon twice and compare topology, port orientation, units and file hashes; reject if a known return via disappears. [1] [26]

### 2. Mesh, boundary and convergence gate

**What and gap:** Attach mesh-quality checks, port sanity, energy/reciprocity checks where applicable, and at least two controlled refinements to every consequential field result. This extends existing meshers rather than replacing them. **Source:** Note 91, **26 Dec 2026**; Palace adaptive-sweep documentation, undated. **Local work:** Python job matrix and numeric tolerance checks; C++20 only for needed geometry checks; browser plots convergence and failed preconditions. **Benefit:** switches and SI/RF cutouts; flags an apparently precise but mesh-dependent voltage or S-parameter. **Effort:** M. **Risk:** convergence to a wrong material/port model is still wrong; increased CPU and memory. **Cheapest falsification:** refine a simple analytic transmission line and a moteus loop once each; block a verdict if the specified quantity changes more than the predeclared tolerance. [1] [32]

### 3. Palace backend through a file boundary

**What and gap:** Add or harden a local, reproducible FEM backend for driven multiports and electrostatic/magnetostatic cases; reuse an existing KiCad–Gmsh–Palace path if it satisfies the contract. **Source:** Palace and PCB EM Lab, undated repositories. **Local work:** Python deck generation, subprocess control and extraction; C++20 only for uncovered conversion; browser shows ports, field slices and diagnostics. **Benefit:** RF connectors and coupled traces needing complex geometry. **Effort:** M–L, excluding upstream solver development. **Risk:** Gmsh and dependencies impose separate license obligations; poorly defined ports or mesh invalidate results; parallel runs may vary slightly numerically. **Cheapest falsification:** reproduce the upstream microstrip or two-port example locally and compare its response with a refined run under a fixed error budget. [19] [29]

### 4. openEMS backend and existing importer integration

**What and gap:** Run pinned local openEMS jobs using the existing Gerber/KiCad adapters, with saved grid, excitation and outputs. The goal is a validated bridge for switching-loop and broadband studies, not another FDTD engine. **Source:** Note 91, **26 Dec 2026**; openEMS, undated repository. **Local work:** Python process/deck adapters; optional C++20 geometry validation; local browser field and return-path inspection. **Benefit:** switching power and SI designs, using an evidenced workflow. **Effort:** M. **Risk:** GPL-3 obligations, Cartesian mesh inflation and unrealistic lumped-component substitutions. **Cheapest falsification:** run a simple line/coupon through the existing adapter and compare impedance and S-parameters with a published analytic expectation and one mesh refinement. [20] [26] [26]

### 5. Quasi-static R/L and current-density route

**What and gap:** Offer PyPEEC or a legally reviewed R/L extractor for low-frequency conductor questions and current-crowding visualization; explicitly escalate when dielectric capacitance, radiation or propagation matter. **Source:** PyPEEC, undated repository; Note 91, **26 Dec 2026**. **Local work:** Python adapter to an external pinned solver; C++20 voxel or conductor conversion only if existing conversion fails; browser current-density display with scale and frequency. **Benefit:** compact power loops, coils and busbars. **Effort:** M. **Risk:** voxel cost, quasi-static regime misuse and component-specific MPL/dependency terms; FastHenry branch licensing remains a separate audit. **Cheapest falsification:** compare R/L of two simple conductor geometries against analytic estimates, then compare one loop with a refined full-wave extraction in the overlapping regime. [21] [21]

### 6. Passive field-to-circuit macromodel bridge

**What and gap:** Convert validated multiport responses into a stable, causal, passive in-band circuit model, recording fit residual, reference impedance and port mapping. This is not merely exporting a Touchstone file. **Source:** Palace circuit synthesis and scikit-rf SPICE export, undated documentation. **Local work:** Python fitting/verification and ngspice subprocess; C++20 optional for validation; browser overlays original and fitted response and reports failed passivity/stability checks. **Benefit:** fast-switching power loops and SI channels. **Effort:** L. **Risk:** fit extrapolation, port/reference errors, double-counted package inductance and license compatibility. **Cheapest falsification:** fit a known passive two-port, check passivity on a denser frequency grid, and compare a transient against a directly specified RLC network; reject unstable or materially inaccurate fits. [31] [43] [33]

### 7. Switching-stress sensitivity harness

**What and gap:** Coordinate existing circuit and extracted models over gate-drive, damping, supply and parasitic assumptions, with worst-case and unresolved bands. **Source:** Note 91, **26 Dec 2026**, and Note 4, companion note. **Local work:** Python deterministic parameter grid and ngspice runner; C++20 optional for reporting; browser plots peak voltage, ringing and model assumptions. **Benefit:** motor drives and switch-mode power; identifies design decisions sensitive to uncertain damping. **Effort:** M, after package 6. **Risk:** uncalibrated device models and transient accuracy can make even a dense sweep misleading; verify device-model redistribution rights. **Cheapest falsification:** reproduce the direction and scale of the **0.3 Ω versus 3 Ω** sensitivity with a documented reconstructed model; if not, label the case unreproduced and stop before issuing a rating verdict. [1] [2]

### 8. Deterministic regime triage and compute budget

**What and gap:** Route each requested quantity to analytic bounds, circuit simulation, quasi-static extraction or full-wave analysis using explicit size, frequency, geometry and required-output rules; estimate cell/mesh and resource envelopes from prior local runs. **Source:** Note 91, **26 Dec 2026**; PCBUnit paper, **16 Dec 2026**. **Local work:** C++20 or Python rules with fixed thresholds and audit log; browser shows recommendation, assumed bandwidth and escalation trigger. **Benefit:** mixed power/SI boards; avoids treating every problem as a full-board full-wave solve. **Effort:** S–M. **Risk:** rules can under-classify resonant or strongly coupled structures; cost estimates are not error guarantees. **Cheapest falsification:** apply rules to one electrically short loop, one connector and one long line; have an expert independently check whether each escalation is conservative. [1] [7]

### 9. Independent verification and bench-plan evidence ledger

**What and gap:** Add immutable case manifests, independent replay, source-linked limits, sensitivity bands and safe bench steps to existing checks. Take the PCBUnit protocol, not its agent architecture or unpublished implementation. **Source:** PCBUnit paper, **16 Dec 2026**; Analog Design Bench, **17 Dec 2026**. **Local work:** Python runner with isolated verifier and pinned versions, C++20 checker where useful, local browser evidence viewer; no model-generated physics. **Benefit:** all board classes, especially cases near safety or device ratings. **Effort:** M. **Risk:** incorrect datasheet interpretation or falsely narrow uncertainty; do not redistribute noncommercial benchmark content without permission. **Cheapest falsification:** corrupt a limit, swap two ports and alter a result after execution; each mutation must be detected or the verdict downgraded to unresolved. [7] [16] [18]

### 10. Open-hardware measurement and regression fixtures

**What and gap:** Establish a small, versioned validation ladder: analytic line and RLC cases, Antmicro SI coupon with available VNA data, then a safely instrumented moteus-class switching loop. Keep simulation and measurement uncertainties separate. **Source:** Antmicro SI test board, undated repository; Antmicro validation account, **2023**; Note 91, **26 Dec 2026**. **Local work:** Python comparison and calibration metadata, C++20 only if needed for data processing, browser overlays measured/simulated traces and error bars. **Benefit:** high-speed digital and motor-control boards; detects common errors that mesh convergence cannot. **Effort:** M software plus fixture, instrument and laboratory costs. **Risk:** fixture de-embedding, probe bandwidth and unsafe high-energy switching; the board’s open license does not automatically license every datasheet or measured dataset. **Cheapest falsification:** first compare the public coupon’s available S-parameter example with a pinned simulation and calibration assumptions; only proceed to powered switching measurements with a safe current-limited test plan. Antmicro’s published agreement is its own report, not an independent replication of the moteus result. [34] [35]

## Synthesis

The preferred sequence balances **physical validity**, **engineering effort** and **license/distribution risk**. First standardize the board/port contract and convergence evidence; next connect existing open solvers and a validated passive circuit bridge; finally use measurement and uncertainty-aware decision records to decide what is fit for a particular board. The recommended order below reflects dependency and risk reduction, not a claim that all projects need every backend. A team with a mature importer or circuit pipeline should start at its first demonstrable gap.

| Rank | Work package | Effort | Decision gate |
|---:|---|:---:|---|
| 1 | Region, stackup and port contract | M | Topology and return paths survive repeatable export. |
| 2 | Mesh, boundary and convergence gate | M | Predeclared quantity stabilizes under refinement. |
| 3 | Independent evidence and bench-plan ledger | M | Corrupted inputs and results are caught; uncertain cases stay unresolved. |
| 4 | Open-hardware measurement fixtures | M + lab | Coupon prediction agrees within a stated measurement and model budget. |
| 5 | Passive field-to-circuit bridge | L | Stable, passive fit and transient agree with controlled references. |
| 6 | openEMS backend integration | M | Pinned example reproduces an analytic/refined reference. |
| 7 | Switching-stress sensitivity harness | M | Reconstructed case captures damping sensitivity without overstating certainty. |
| 8 | Palace backend integration | M–L | Ports and FEM result survive a reproducible reference case. |
| 9 | Regime triage and resource budget | S–M | Rules conservatively classify representative cases. |
| 10 | Quasi-static R/L and current density | M | Simple-conductor results agree within the declared domain. |

**Searched but not established:** a published independent measurement reproducing Note 91’s exact **81.15 V** case; public scripts and all fitted models sufficient to reproduce that exact case without reconstruction; a released complete PCBUnit implementation or general automatic full-board cutout system; public Heaviside model weights and independently measured validation for its quoted model scores; a public Mach42 engineering paper with independently reproducible PCB accuracy/speed results; an apples-to-apples runtime/accuracy comparison across all listed solvers on the same board, mesh and hardware; and unambiguous redistribution terms for every FastHenry2 branch. These are evidence gaps, not proof that such assets do not exist. Until resolved, treat extrapolations, solver rankings and signoff claims as hypotheses requiring local tests. [1] [8] [12] [14] [22]

## References

1. *Do you need a circuit sim or a field sim?*. https://nearfieldnotes.com/notes/circuit-vs-field-sim/index.html.md
2. *How hard should you drive a half bridge?*. https://nearfieldnotes.com/notes/gate-ringing/
3. *Should you cut ground under connector pads?*. https://nearfieldnotes.com/notes/ground-cut/
4. *How do you read an eye diagram?*. https://nearfieldnotes.com/notes/eye-diagram/
5. *Is the FET with the lowest Rds(on) the best one?*. https://nearfieldnotes.com/notes/fet-choice/
6. *GitHub - mjbots/moteus: Brushless DC motor controller · GitHub*. https://github.com/mjbots/moteus
7. *Unit Tests for Circuit Boards: Closing the Feedback Loop for AI Hardware Design*. https://arxiv.org/html/2612.27211v1
8. *PCBUnit: Unit tests for circuit boards*. https://hopwinslab.com/project/2027-MobiSys-PCBUnit
9. *A Foundation Model for Time-Harmonic Electromagnetic Behavior*. https://arxiv.org/html/2612.31575
10. *Introducing Heaviside-1 | Arena Physica*. https://arenaphysica.com/publications/heaviside-1
11. *Introducing Heaviside-2 | Arena Physica*. https://arenaphysica.com/publications/heaviside-2
12. *ArenaPhysica/EMVal · Datasets at Hugging Face*. https://huggingface.co/datasets/ArenaPhysica/EMVal
13. *Mach42*. https://mach42.ai/the-discovery-platform.html
14. *Mach42*. https://mach42.ai/resource-InsightsfromDVCon2026inMunich.html
15. *Mach42*. https://mach42.ai/resource-WhitepaperPhysics-AwareAIPoweredAnalogVerifi.html
16. *Long-Horizon Analog Design Bench:Benchmarking Agents on Hours-LongAnalog and Mixed-Signal Circuit Design Tasks*. https://arxiv.org/html/2609.33356v2
17. *AnalogLayoutWorld: An Open Benchmarkfor Agentic Analog Layout Design*. https://arxiv.org/html/2611.16991v1
18. *GitHub - Arcadia-1/analog-design-bench · GitHub*. https://github.com/Arcadia-1/analog-design-bench
19. *GitHub - awslabs/palace: 3D finite element solver for computational electromagnetics · GitHub*. https://github.com/awslabs/palace
20. *GitHub - thliebig/openEMS: openEMS is a free and open-source electromagnetic field solver using the EC-FDTD method.*. https://github.com/thliebig/openEMS
21. *GitHub - otvam/pypeec: PyPEEC - 3D Quasi-Magnetostatic FFT/PEEC Solver · GitHub*. https://github.com/otvam/pypeec
22. *Download - Fast Field Solvers*. https://www.fastfieldsolvers.com/dwnld02.htm
23. *GitHub - ediloren/FasterCap: FasterCap is a powerful three- and two-dimensional capactiance extraction program. · GitHub*. https://github.com/ediloren/FasterCap
24. *ElmerCSC/elmerfem/LICENSE.md*. https://github.com/ElmerCSC/elmerfem/blob/devel/LICENSE.md
25. *NanoComp/meep/COPYRIGHT*. https://github.com/NanoComp/meep/blob/master/COPYRIGHT
26. *GitHub - antmicro/gerber2ems: Python interface to OpenEMS, for PCB trace simulation. Accepts Gerber files as input. Features automatic grid generation and postprocessing. · GitHub*. https://github.com/antmicro/gerber2ems
27. *GitHub - antmicro/kicad-si-simulation-wrapper: Prepare and optimize your KiCad PCB design for simulation with OpenEMS (https://github.com/thliebig/openEMS) · GitHub*. https://github.com/antmicro/kicad-si-simulation-wrapper
28. *GitHub - jcyrax/pcbmodelgen: Convert KiCAD PCB files to models for import in openEMS · GitHub*. https://github.com/jcyrax/pcbmodelgen
29. *GitHub - gerhardmalberg/pcb-em-lab: Electromagnetic simulation for KiCad PCBs using Gmsh and Palace. Reproducible workflows for impedance, transmission lines and S-parameters. With CPU and CUDA support. · GitHub*. https://github.com/gerhardmalberg/pcb-em-lab
30. *GitHub - 0xSufi/fieldforge: Open-source, GPU-first EM simulation + automated meshing for KiCad*. https://github.com/0xSufi/fieldforge
31. *Circuit Synthesis from AC Simulations · Palace*. https://awslabs.github.io/palace/stable/features/circuit_extraction
32. *Adaptive Frequency Sweeps for Driven Simulations · Palace*. https://awslabs.github.io/palace/stable/features/adaptive_driven_solver
33. *skrf.vectorFitting.VectorFitting.write_spice_subcircuit_s *. https://scikit-rf.readthedocs.io/en/latest/api/generated/skrf.vectorFitting.VectorFitting.write_spice_subcircuit_s.html
34. *GitHub - antmicro/signal-integrity-test-board · GitHub*. https://github.com/antmicro/signal-integrity-test-board
35. *High-frequency hardware design with open source signal integrity analysis*. https://antmicro.com/blog/2023/11/open-source-signal-integrity-analysis/
36. *Gmsh: a three-dimensional finite element mesh generator with built-in pre- and post-processing facilities*. http://gmsh.info/
37. *GitHub - scikit-rf/scikit-rf: RF and Microwave Engineering Scikit · GitHub*. https://github.com/scikit-rf/scikit-rf
38. *ngspice/ngspice/COPYING*. https://github.com/ngspice/ngspice/blob/master/COPYING
39. *moteus/hw/c1/r1.2 at main · mjbots/moteus · GitHub*. https://github.com/mjbots/moteus/tree/main/hw/c1/r1.2
40. *Home · Palace*. https://awslabs.github.io/palace
41. *wrcad.com*. http://www.wrcad.com/ftp/pub/README.FASTHENRY
42. *License – Elmer FEM*. https://www.elmerfem.org/blog/license
43. *skrf.vectorFitting.VectorFitting.passivity_enforce *. https://scikit-rf-official.readthedocs.io/en/latest/api/generated/skrf.vectorFitting.VectorFitting.passivity_enforce.html
44. *ngspice/ngspice/README.rf*. https://github.com/ngspice/ngspice/blob/master/README.rf
