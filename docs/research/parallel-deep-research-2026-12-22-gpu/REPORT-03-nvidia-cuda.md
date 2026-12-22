# NVIDIA CUDA for Deterministic PCB Routing

## Executive Summary

- **Use CUDA as a proposal engine, not the legality oracle**: CUDA kernels can accelerate candidate generation and optimization, but floating-point solver results and RT-core hits are not cross-platform proofs; keep final geometry and legality decisions in the exact CPU verifier [28][50].
- **Exploit NVIDIA's RT cores selectively**: OptiX custom geometry and RT-core traversal are promising for broad-phase clearance, but published spatial-query results vary by workload and do not establish exact PCB clearance; require conservative candidate bounds and CPU confirmation [8][5].
- **Batch irregular routing work**: Published global-routing work reports GPU speedups, and your older measurement also favors batches over single-window search. Rebenchmark the changed router; do not reuse the old 43x result as a current guarantee [61][16].
- **Treat the literature as VLSI evidence, not PCB validation**: Most published routers target Manhattan or preferred-direction chip routing, rather than 2-32-layer boards with arcs, drills, net classes, and fabrication clearances [63][15].
- **Select sparse solvers by memory and determinism needs**: cuDSS provides sparse direct factorization, while AmgX offers iterative and multigrid methods; cuDSS's documented determinism is scoped to the same GPU architecture and SM count, not cross-platform identity [50][40].
- **Keep arithmetic decisions reproducible**: Use integer or fixed-point costs, canonical tie-breaking, and ordered reductions for decisions that affect the board. CUDA floating-point contraction and reduction order can change results [20].
- **Ship CUDA as an optional backend**: Separate the CUDA module from the CPU executable, check driver/runtime availability at startup, and fall back cleanly. CUDA runtime redistribution is permitted under its terms, but those terms are not a blanket redistribution license for every NVIDIA library [76][2].

## 1. NVIDIA-Specific Options, Maturity, and Licensing

The table distinguishes documented capabilities from items whose exact license or redistribution terms were not confirmed in the sources reviewed. NVIDIA's CUDA and library ecosystem is proprietary in important parts; an open-source wrapper or algorithm does not automatically make its NVIDIA SDK, runtime, or binary dependencies redistributable. Audit the precise versioned license and notice files before shipping each dependency.

| Component | PCB use and maturity | License and redistribution status |
|---|---|---|
| **OptiX 8/9** | Mature ray-tracing API. Custom intersection programs and built-in curve support can form spatial broad-phase indexes; acceleration structures support updates and compaction. OptiX 9.1 documentation specifies an R590 driver requirement. Any-hit execution order is not a correctness ordering guarantee [17][28]. | Free to use under the OptiX SDK license, not an unrestricted open-source license. The precise OptiX SDK/runtime redistribution allowance was not confirmed; check its EULA separately from CUDA runtime terms [19]. |
| **RT-core spatial-query research** | RayJoin reports 3.0-28.3x for its tested workloads; LibRTS reports workload-specific maxima of 85.1x, 94x, and 11x. These are research results, not PCB clearance guarantees [8][5]. | RayJoin and LibRTS sources reviewed identify MIT licensing. Their code and dependencies still need version-specific review before integration [8][5]. |
| **RTScan / RTNN / RTIndeX** | RTScan is a fixed-workload research system; its paper reports large speedups but also single-precision and update limitations. RTNN's default KNN is approximate; neither should be treated as an exact DRC engine. I could not confirm a dependable PCB-relevant speedup or license for RTIndeX [7][13][57]. | RTScan's cited release is CC BY-NC-ND, which is unsuitable for ordinary commercial modification/distribution without separate permission. RTNN's repository is MIT; verify exact terms for the release used [7][13]. |
| **cuSpatial** | RAPIDS spatial primitives may help with spatial analytics, but I could not confirm current release status or a specific exact-geometry PCB path from the material reviewed. Do not assume its GPU predicates replace the CPU verifier. | Exact current package and redistribution terms not confirmed here. |
| **cuGraph** | Useful for supported graph routines including BFS, SSSP, and connected components. I did not confirm stock maximal-independent-set or graph-coloring APIs in the reviewed algorithm documentation; implement a custom deterministic kernel if those are required [37]. | The repository identifies Apache-2.0 licensing; check bundled dependencies and the exact release [37]. |
| **cuDSS** | Mature NVIDIA sparse direct-solver option for sparse Cholesky/related factorizations. Its documented deterministic mode is limited to repeatability on the same GPU architecture and SM count; documented limits include a 2^31-row ceiling [54][50]. | NVIDIA library with version-specific terms. Redistribution permission was not established from the pages reviewed; obtain the exact library license. |
| **cuSOLVER / cuSPARSE** | Dense and sparse solver primitives. NVIDIA is steering users from legacy cuSolverSP toward cuDSS. cuSPARSE documents algorithm-specific determinism, not a universal cross-GPU guarantee [43][53]. | NVIDIA library terms; do not infer redistribution rights from API documentation. |
| **AmgX** | Open-source GPU library for iterative and algebraic-multigrid methods, including CG/AMG and mixed-precision options. Appropriate to benchmark for large SPD thermal or DC systems [40]. | Exact license and packaged dependency terms were not confirmed in the reviewed excerpts; inspect the repository's license files. |
| **cuOpt** | NVIDIA optimization toolkit supports LP and other optimization problem families; mixed-integer features are identified as beta in the reviewed documentation. Use for relaxations or candidate solutions, then independently check feasibility and repair [21]. | The repository identifies Apache-2.0, while product documentation also describes NVIDIA program/license requirements. Reconcile source-code licensing, service access, and binary redistribution for the exact distribution model [21]. |
| **cuPDLP-C / cuPDLPx** | GPU first-order LP solvers suitable for large relaxations; they are not exact integer solvers and do not by themselves produce a legal routing assignment [42][41]. | cuPDLP-C identifies MIT; cuPDLPx identifies Apache-2.0. Check their dependencies and versions [42][41]. |
| **cuFFT** | Useful for convolution-like placement or field calculations, but bitwise repeatability is documented only under the same GPU model, plan parameters, and library version; not a cross-vendor numerical contract [55]. | NVIDIA library terms and redistribution must be checked for the shipped version. |
| **Thrust / CUB / CCCL** | Useful scans, reductions, sorting, and device-wide primitives. CUB's documented determinism guarantees are scoped; do not assume every reduction is stable across architectures or versions [6]. | Verify the exact CCCL release license and notices before bundling. |
| **CUDA Graphs / streams / MPS** | CUDA Graphs can reduce repeated launch overhead for fixed routing waves. Stream priorities and MPS can improve scheduling or multi-process utilization, but do not guarantee preemption or deterministic scheduling. MPS is a multi-process feature, not a single-process speedup switch [73][70]. | CUDA SDK/runtime terms apply; MPS also requires deployment and administrator configuration. |
| **Unified memory / HMM / cooperative groups** | Unified memory and HMM can simplify data access, but page migration and concurrency are unsuitable as implicit deterministic scheduling. Cooperative groups support explicit block/grid cooperation; use only where launch constraints and synchronization are controlled [48][68]. | CUDA terms; exact redistribution depends on the runtime and toolkit version. |
| **Warp / PhysicsNeMo / TensorRT** | Warp can prototype geometry or differentiable simulation; PhysicsNeMo can support learned thermal surrogates; TensorRT can deploy an inference model. Keep all such outputs advisory. Warp reports determinism modes, but those are not a general guarantee for arbitrary CUDA code [71][75]. | Warp identifies Apache-2.0. PhysicsNeMo identifies Apache-2.0. TensorRT uses NVIDIA license terms; its runtime redistribution conditions must be checked [71][74][76]. |

## 2. Published CUDA Routing and Placement: Results and PCB Transfer

The speedups below are the papers' or authors' reported results, with their stated comparator where available. They are not directly comparable: benchmarks, CPU baselines, GPU models, netlists, and quality metrics differ. A dash in the transfer column means the reviewed work did not demonstrate the relevant PCB feature, not that it could never be engineered.

| Work | Published evidence | Fit to 2-32 PCB layers, non-Manhattan tracks, drill rules, net classes |
|---|---|---|
| **GAMER** | Reports 2.7x overall; separate coarse/fine-stage results include 19.85x and 2.59x on its evaluated VLSI tasks [61]. | VLSI grid/maze-routing method. Layer-count and PCB drill/net-class semantics not demonstrated; adapt costs and legality checks. |
| **FastGR** | Reports 2.489x over CUGR and 9.324x over a sequential L-shape pattern baseline [56]. | Global routing, not detailed PCB routing. Manhattan/gcell abstractions do not establish support for arcs, arbitrary-angle copper, drill spacing, or PCB net classes. |
| **InstantGR** | Reports 2.16x over the ISPD24 contest winner and 10.7x for its node-level versus net-level GPU formulation on the reported A800 setup [67]. | VLSI global-routing model; PCB-specific geometry and constraints not demonstrated. |
| **HeLEM-GR** | Reports 1.62-2.07x speedup and 4.8-5.8% better routing quality than three contest winners in its evaluation [63]. | Congestion-aware global routing, not PCB DRC. No demonstrated 2-32-layer, arbitrary-angle, drill-rule, or class-aware result. |
| **GGR / Superfast global routing** | Reports 13.3x over multi-threaded CUGR with a reported 0.2% quality change in its test [16]. | Strong evidence for GPU global-routing potential, not for legal board-level copper. PCB constraints need explicit extensions and exact verification. |
| **DGR** | Differentiable routing reports quality comparisons against CUGR2, Yao, and SPRoute; no comparable speedup was confirmed in the reviewed source [59]. | Optimization/gradient method; floating-point sensitivity makes it a proposal mechanism, not deterministic board construction. PCB rule coverage not demonstrated. |
| **GTA track assignment** | Reports about 20x for track assignment, but only 3.7% improvement for the combined track-assignment and detailed-routing metric in the cited comparison [15]. | VLSI preferred-direction tracks. No proof of PCB differential pairs, drill spacing, 32 layers, or arbitrary-angle track assignment. |
| **GPU detailed routing / GPU pin access** | GTA is track assignment, not evidence of a complete legal GPU detailed router. I could not confirm a CUDA GPU-pin-access result with comparable PCB-ready constraints in the reviewed sources. | Treat as unverified for arbitrary-angle PCB routing, via/drill rules, and net classes. |
| **DREAMPlace** | Reports 35x/43x placement speedup in its evaluated global-placement comparisons and about 5x for the full flow; the cited setup is VLSI standard-cell placement [60]. | Not a PCB component placer; board outlines, keepouts, connectors, routing congestion, and side/layer constraints require a different model. |
| **Xplace** | Reports about 3x faster global-placement iterations than DREAMPlace in the cited evaluation; its deterministic mode is a project feature, not a cross-platform bitwise guarantee [26]. | VLSI placement, not board placement. Adapt the objective and discrete board rules; verify every final placement. |
| **Cypress PCB placement** | Directly relevant PCB work reports a 492.3x runtime speedup in its evaluated comparison; it handles PCB component placement, not complete routing [58]. | Most relevant placement precedent, but its supported board geometry, layer model, and net-class constraints do not establish full support for your board formats and rules. Source repository identifies Apache-2.0 [24]. |
| **X-Check / OpenDRC / PDRC** | X-Check reports workload-specific width/spacing speedups; OpenDRC's cited table shows 2,341x versus KLayout and 53.7x versus X-Check for one width-check case; PDRC reports 30-50x in its evaluated comparisons [66][22][23]. | These are not interchangeable with full PCB DRC. PDRC addresses some non-Manhattan geometry, but no cited result establishes your full set of drills, creepage, return-path, antipad, zone, and net-class rules. |
| **GPU Steiner tree / GPU SAT** | A GPU rectilinear Steiner-tree study reports 29.47x over one CPU and 10.47x over a 40-CPU baseline in its evaluated cases [62]. FastFourierSAT reports greater than 100x against its prototype baselines, not a PCB-specific benchmark. | Steiner work is Manhattan/grid based; SAT is a general tool whose usefulness depends on encoding. Neither establishes drill-aware, class-aware, arbitrary-angle PCB output. |
| **GPU PCB-router prototype** | OrthoRoute is a project report for a large multilayer PCB experiment; it is evidence of exploration, not an independently validated performance or legality benchmark [65]. | Do not use as proof of production support for strict DRC, net classes, or all source formats. |

**Case study: global routing is the strongest transfer candidate.** GAMER, FastGR, InstantGR, HeLEM-GR, and GGR demonstrate that parallelism can help at the global-routing level, while their differing speedups show that algorithm, baseline, and task formulation dominate any single headline number. The transferable mechanism is large batches of independent or weakly coupled net/cell work; the missing piece is your board-specific legality model. Use those papers to design candidate-generation experiments, not to claim a PCB speedup before measuring it.

**Case study: placement evidence is more directly relevant, but still bounded.** DREAMPlace and Xplace accelerate standard-cell placement, while Cypress specifically studies PCB placement. Cypress is consequently the closest placement precedent, but it does not establish a drop-in solution for your annealing, board constraints, and downstream routing interaction. Use GPU placement gradients or candidate scores as proposals, then run deterministic CPU scoring and legality checks.

## 3. Deterministic Arithmetic and Reproducibility

CUDA's numerical behavior is not a cross-vendor reproducibility contract. Fused multiply-add changes rounding relative to separate operations; fast-math options may alter division, square root, and denormal handling; and reductions can change with execution order [20]. Even when each operation is IEEE floating point, changing the reduction tree can change the final bits.

For routing costs, priorities, layer choices, and tie-breaks, use fixed-point or integer arithmetic with specified units, saturation/overflow behavior, and a canonical lexicographic tie-break. Keep candidate ordering explicit: sort by stable net ID, window ID, and candidate ID before reductions or conflict resolution. Avoid unordered atomic floating-point accumulation in any branch that can change final board decisions.

CUDA supports 128-bit integer emulation in relevant compiler paths, but this is not a general native 128-bit arithmetic or atomic facility. The reviewed documentation describes 128-bit `atomicCAS` for supported compute capabilities and alignment/type restrictions, not a universal 128-bit add/min primitive [49][45]. For wider exact accumulators, implement checked multiword arithmetic, hierarchical reductions, or CPU accumulation. Prove that all intermediate sums fit the chosen representation.

CUB and cuSPARSE determinism claims are operation- and configuration-specific. cuDSS's stated deterministic behavior is constrained to the same architecture and SM count; cuFFT's repeatability is constrained to the same model, plan, and library version [6][50][55]. Therefore, route decisions must not depend on GPU solver output bits. Treat GPU thermal, DC, placement, and LP answers as estimates or proposals; use a canonical CPU path for any decision that must be identical across platforms.

Recommended reproducibility contract:

1. Serialize canonical board inputs and integer geometry to the GPU; no platform-specific preprocessing that changes entity order.
2. Use fixed-point costs and deterministic per-window tie-breaks. If a floating-point model proposes candidates, quantize only under a documented deterministic rule and let the CPU verifier decide legality.
3. Avoid relying on atomic arrival order. Use stable sort/scan or deterministic ownership for writes and reductions.
4. Test bitwise outputs across thread counts, architectures, toolkit/driver versions, and CUDA versus non-CUDA backends. Define which outputs must match exactly and which are advisory.
5. Keep CPU verification authoritative for geometry, DRC, zone topology, and final serialization.

## 4. Best NVIDIA-Specific Path by Workload

| Workload | Recommended NVIDIA path | Evidence and principal risk |
|---|---|---|
| **(a) Thousands of independent small grid searches** | Use one or a small group of CTAs per bounded window, persistent or batched frontier work, integer costs, and CUDA Graphs for repeated wave structure. Keep data resident and batch enough windows to amortize launch and transfer costs. Keep deterministic tie-breaks; have CPU verify selected geometry. | Published GPU global routers support the value of parallel routing, but do not prove your A* radix-heap implementation wins. Your old 160-window/43x result is historical only. Main risk: irregular frontier divergence and poor occupancy for small waves. |
| **(b) Segment, capsule, and polygon broad-phase clearance** | Build an OptiX acceleration structure over conservative AABBs or suitable proxy primitives; query candidates in batches on RT cores. Expand bounds by a mathematically safe tolerance, then run the exact CPU continuous-geometry predicate for every candidate. Use refit for mostly stable geometry and rebuild when topology changes. | RayJoin and LibRTS support RT-core spatial querying as a research path, but their speedups are workload-specific [8][5]. FP32 bounds, update cost, and any-hit ordering can cause incorrect assumptions if treated as final DRC. |
| **(c) Copper rasterization, zone fill, islands, density, distance fields** | Implement conservative fixed-point rasterization with integer cell ownership, stable scans, and deterministic component labeling. Use CUB scan/sort or custom integer kernels; keep a one-cell or geometry-derived conservative boundary band for CPU exact checks. Use float distance fields only for heuristics. | CUDA primitives can accelerate bulk cell work, but the sources reviewed do not establish a production exact PCB zone-fill result. Main risk: rounding at arcs, slivers, holes, and touching copper boundaries. |
| **(d) SPD thermal and DC solves, 1M-50M unknowns** | Benchmark cuDSS for direct sparse factorization when fill and device memory fit; benchmark AmgX/CG or AMG for large iterative SPD cases. Keep a CPU multifrontal reference for small/medium systems and verification. For large systems, compare residuals and physical invariants, not output bit identity. | cuDSS is direct and has scoped same-architecture determinism; AmgX offers iterative/AMG and mixed precision [50][40]. No reviewed source confirms a general 50M-unknown PCB solve, memory fit, or cross-GPU determinism. Sparse fill, conditioning, RHS count, and transfers control the outcome. |
| **(e) Analytical placement gradients** | Use DREAMPlace-style GPU gradient evaluation or a PCB-specific differentiable objective; use Cypress as a PCB placement reference. Compute the proposal in CUDA, then quantize positions and use deterministic CPU objective/constraint checks and annealing acceptance. | VLSI global placement has published GPU wins; Cypress is a PCB-specific placement precedent [60][58]. Gradient optimization does not by itself guarantee legal board placements or stable cross-device minima. |
| **(f) MIS, coloring, conflict-graph scoring** | Store conflict graphs in stable CSR; implement deterministic priority ordering, greedy MIS/coloring, and integer score accumulation. Use cuGraph for supported BFS/SSSP/components, not as an assumed source of MIS/coloring APIs [37]. | Graph algorithms can parallelize, but a race-dependent independent set or coloring can vary across runs. Main risk: graph construction and tie-breaking dominate small conflict graphs. |
| **(g) LP relaxations for layer/escape/track assignment** | Form a sparse LP relaxation, test cuOpt and cuPDLP-C/cuPDLPx, and feed rounded solutions to a deterministic CPU repair/search. Compare objective and infeasibility certificates, not just iteration throughput. | cuOpt and cuPDLP-type packages provide optimization options, but a first-order or beta mixed-integer result is not an exact routing proof [21][42][41]. Main risk: rounding creates unroutable or illegal solutions. |

## 5. Windows and Linux Deployment

There is no single minimum CUDA version that can be stated for every RTX 40, RTX 50, professional, and data-center GPU plus every library in this report. Pin a tested toolkit, driver, OptiX SDK, and library matrix per release. The reviewed OptiX 9.1 material specifies R590; cuOpt documentation has its own CUDA and driver requirements, so a package-wide minimum cannot be inferred from the CUDA runtime alone [17][21]. For RTX 50, require a toolkit that explicitly supports the target Blackwell compute capability; verify the versioned release notes rather than assuming an RTX 40 build is sufficient.

On Windows desktop systems, long-running GPU kernels can encounter the Windows TDR watchdog. Split work into bounded kernels, checkpoint between tiles, and expose progress/cancellation; do not depend on changing a user's system timeout. The Windows driver model and available professional/data-center configurations differ by GPU and driver. On Linux, document the supported driver branch and permissions for MPS or other administrator-managed services. MPS is useful for concurrent processes, not required for the normal single-process backend [70].

Ship a CPU-only executable plus a separate optional CUDA module. Resolve the NVIDIA driver/runtime at startup, load the plugin only when present and compatible, and fall back to CPU without changing serialized results. CUDA provides versioned entry-point lookup; keep the plugin's dependency set isolated and test clean machines with no toolkit installed [44]. NVIDIA permits redistribution of specified CUDA runtime libraries under its terms, but the application must meet the applicable license conditions; do not generalize that permission to OptiX, cuDSS, cuOpt, TensorRT, or other components [76][2].

Blender is a useful deployment pattern, not a mandate: it exposes CUDA and OptiX as separately selectable rendering backends, and the user selects the backend in preferences. For your application, select CUDA only after capability and module checks, record the selected backend in diagnostics, and never let device discovery change the board's deterministic output [72].

## 6. Five Ranked NVIDIA Experiments

The batch sizes below are **engineering estimates for first crossover tests**, not published thresholds. The only historical project measurement supplied in the question is the old-version 160-window result; it is not a current benchmark. Use the same board, same 16-core CPU, warm/cold-cache protocol, and end-to-end timing for both implementations.

| Rank | Experiment and APIs | First crossover range to test (estimate) | Pass/fail criterion | Main risk |
|---|---|---|---|---|
| **1** | Batched window search: CUDA Graphs, custom integer frontier/radix queue, CUB scan/sort; test 32, 64, 128, 256, and 512 independent windows. | Start at **128 windows**; measure where throughput first exceeds the 16-core CPU. | Pass if end-to-end throughput is at least **1.5x** CPU at a useful wave size, candidate paths match the deterministic cost/tie-break contract, and CPU DRC accepts them. Otherwise keep the CPU path for small waves. | Frontier divergence, launch overhead, and version-specific atomic behavior. |
| **2** | Conservative broad phase: OptiX acceleration structures and RT-core traversal, with CPU exact predicates; test **100,000** batched queries and scale candidate counts upward. | Start at **100,000 queries** and report build/refit plus query plus filtering time. This is an estimate, not an observed crossover. | Pass if total broad-phase time is at least **2x** faster than 16 CPU cores and a conservative test corpus has zero missed true intersections. Any miss is an unconditional fail. | FP32 proxy bounds, rebuild costs, and query/candidate explosion. |
| **3** | Fixed-point copper raster and topology: CUDA integer kernels, CUB scan/sort, deterministic union-find or connected-component labeling; test **16M** cell-layer samples and larger tiled boards. | Start at **16M samples**; test both one large board and many small tiles. Estimate only. | Pass if end-to-end zone/island preprocessing is at least **2x** faster and the CPU exact geometry check finds no missed boundary/contact condition. | Sliver geometry, arcs, holes, and tile-boundary stitching. |
| **4** | Sparse thermal/DC solve: cuDSS versus AmgX versus CPU multifrontal/iterative baseline; test **1M, 5M, and 10M** unknowns first, increasing only where memory fits. | No universal crossover is established. Treat **1M+ unknowns** as the first comparison size, not a promised win; include matrix assembly and transfers. | Pass if the GPU produces the agreed residual and physical invariants at lower end-to-end time and within device memory. If same-board repeatability is required, test multiple runs and architectures separately. | Fill-in, memory capacity, conditioning, preconditioner setup, and solver non-determinism. |
| **5** | Combined placement/conflict/LP batch: CUDA placement gradients plus stable-CSR conflict kernels and cuOpt/cuPDLP relaxation; test **250,000+** candidate moves or graph incidences and separately report LP variable/nnz counts. | Start at **250,000** candidate records; for LP, sweep actual model sizes rather than inventing a universal threshold. Estimate only. | Pass if the proposal stage is at least **1.5x** faster, produces a strictly feasible rounded solution after deterministic CPU repair, and gives no worse agreed objective than the CPU baseline. | Gradient drift, relaxation infeasibility after rounding, graph-order sensitivity, and solver licensing. |

## Synthesis

NVIDIA's clearest platform-specific advantage for this router is the combination of CUDA's mature execution ecosystem and OptiX's access to RT-core traversal. The former is best applied to large batches of integer, tiled work; the latter is best used as a conservative spatial candidate filter. Neither replaces your exact CPU geometry verifier, and neither guarantees identical outputs across vendors.

The published evidence is strongest for VLSI global routing and standard-cell placement, weaker for full GPU detailed routing and pin access, and only partly transferable to PCB-specific work. Cypress is the closest placement precedent; RayJoin and LibRTS are relevant spatial-query prototypes; neither validates your complete PCB rules. Solver libraries can accelerate analysis or relaxation, but their licenses, numerical repeatability, and memory limits are component-specific. The practical architecture is therefore a CUDA plugin that proposes routes, placements, candidates, and field/solver results, with canonical integer interfaces and CPU acceptance. The performance decision should be made by the five experiments above, because no paper's speedup predicts the changed router's crossover.

## References

1. *NVIDIA OptiX 9.1 - Programming Guide*. https://raytracing-docs.nvidia.com/optix9/guide/index.html
2. *Software License Agreement — NVIDIA cuDSS*. https://docs.nvidia.com/cuda/cudss/latest/license.html
3. *InstantGR: Scalable GPU Parallelization for Global Routing*. https://shijulin.github.io/files/1239_Final_Manuscript.pdf
4. *Determinism — CUDA Core Compute Libraries*. https://nvidia.github.io/cccl/unstable/cccl/determinism.html
5. *GitHub - RTSpatial/RTSpatial: This repo contains the source code for our paper "LibRTS: A Spatial Indexing Library by Ray Tracing" published in PPoPP'25 · GitHub*. https://github.com/RTSpatial/RTSpatial
6. *Determinism — CUDA Core Compute Libraries*. https://nvidia.github.io/cccl/unstable/cub/determinism.html
7. *RTScan: Efficient Scan with Ray Tracing Cores*. https://www.vldb.org/pvldb/vol17/p1460-lv.pdf
8. *GitHub - pwrliang/RayJoin: This repo contains the code of the paper "RayJoin: Fast and Precise Spatial Join", ICS'24 · GitHub*. https://github.com/pwrliang/RayJoin
9. *Introduction — NVIDIA cuOpt (26.10)*. https://docs.nvidia.com/cuopt/user-guide/latest/introduction.html
10. *GAP-LA: GPU-Accelerated Performance-Driven Layer Assignment*. https://arxiv.org/html/2507.13375v2
11. *RayDB: Building Databases with Ray Tracing Cores*. https://vldb.org/pvldb/vol19/p43-shi.pdf
12. *Releases · NVIDIA/optix-sdk · GitHub*. https://github.com/NVIDIA/optix-sdk/releases
13. *GitHub - horizon-research/rtnn · GitHub*. https://github.com/horizon-research/rtnn
14. *NVIDIA cuDSS: A high-performance CUDA Library for Direct Sparse Solvers — NVIDIA cuDSS*. https://docs.nvidia.com/cuda/cudss/latest
15. *GTA: GPU-Accelerated Track Assignment with Lightweight Lookup Table for Conflict Detection*. https://yibolin.com/publications/papers/ROUTE_ICCAD2025_Zhao.pdf
16. *Superfast Full-Scale GPU-Accelerated Global Routing*. https://appsrv.cse.cuhk.edu.hk/~sjlin/Superfast.pdf
17. *Releases · NVIDIA/optix-dev · GitHub*. https://github.com/NVIDIA/optix-dev/releases
18. *1. Introduction — PTX ISA 9.5 documentation*. https://docs.nvidia.com/cuda/parallel-thread-execution/index.html
19. *NVIDIA OptiX™ Downloads | NVIDIA Developer*. https://developer.nvidia.com/designworks/optix/download
20. *1. Introduction — Floating Point and IEEE 754 13.5 documentation*. https://docs.nvidia.com/cuda/floating-point
21. *GitHub - NVIDIA/cuopt: GPU accelerated decision optimization · GitHub*. https://github.com/NVIDIA/cuopt
22. *OpenDRC: An Efficient Open-Source Design Rule Checking Engine with Hierarchical GPU Acceleration*. https://www.cse.cuhk.edu.hk/~byu/papers/C172-DAC2023-OpenDRC.pdf
23. *PDRC: Package Design Rule Checking via GPU-Accelerated Geometric Intersection Algorithms for Non-Manhattan Geometry*. http://www.cse.cuhk.edu.hk/~byu/papers/C219-DAC2024-PDRC.pdf
24. *GitHub - NVlabs/Cypress · GitHub*. https://github.com/NVlabs/Cypress
25. *CUDA GPU Compute Capability | NVIDIA Developer*. https://developer.nvidia.com/cuda/gpus
26. *GitHub - cuhk-eda/Xplace: Xplace 3.0: An Extremely Fast, Extensible and Deterministic Placement Framework with Detailed-Routability and Timing Optimization · GitHub*. https://github.com/cuhk-eda/Xplace
27. *1. NVIDIA Blackwell Tuning Guide — Blackwell Tuning Guide 13.5 documentation*. https://docs.nvidia.com/cuda/blackwell-tuning-guide
28. *NVIDIA OptiX 9.1*. https://raytracing-docs.nvidia.com/optix9/guide/optix_guide.251219.A4.pdf
29. *NVIDIA RTX BLACKWELL GPU ARCHITECTURE*. https://images.nvidia.com/aem-dam/Solutions/geforce/blackwell/nvidia-rtx-blackwell-gpu-architecture.pdf
30. *DGR: Differentiable Global Router | Proceedings of the 61st ACM/IEEE Design Automation Conference*. https://dl.acm.org/doi/10.1145/3649329.3656530
31. *GPU-Accelerated Rectilinear Steiner Tree Generation | Proceedings of the 41st IEEE/ACM International Conference on Computer-Aided Design*. https://dl.acm.org/doi/10.1145/3508352.3549434
32. *Cypress: VLSI-Inspired PCB Placement with GPU Acceleration | Proceedings of the 2025 International Symposium on Physical Design*. https://dl.acm.org/doi/10.1145/3698364.3705346
33. *Massively Parallel Continuous Local Search for Hybrid SAT Solving on GPUs*. https://ojs.aaai.org/index.php/AAAI/article/download/33211/35366
34. *FastGR: Global Routing on CPU–GPU With Heterogeneous Task ...*. https://ieeexplore.ieee.org/document/9931135
35. *GAMER: GPU-Accelerated Maze Routing*. https://ieeexplore.ieee.org/document/9799536
36. *HeLEM-GR: Heterogeneous Global Routing with Linearized Exponential Multiplier Method | Proceedings of the 43rd IEEE/ACM International Conference on Computer-Aided Design*. https://dl.acm.org/doi/10.1145/3676536.3676650
37. *List of Supported and Planned Algorithms — NVIDIA cuGraph*. https://docs.nvidia.com/cugraph/latest/graph_support/algorithms/index.html
38. *libcuGraph API — NVIDIA cuGraph*. https://docs.nvidia.com/cugraph/26.12/api_docs/libcugraph/index.html
39. *Getting Started — NVIDIA cuDSS*. https://docs.nvidia.com/cuda/cudss/latest/getting_started.html
40. *GitHub - NVIDIA/AMGX: Distributed multigrid linear solver library on GPU · GitHub*. https://github.com/NVIDIA/AMGX
41. *GitHub - MIT-Lu-Lab/cuPDLPx: A GPU-Accelerated First-Order LP Solver · GitHub*. https://github.com/MIT-Lu-Lab/cuPDLPx
42. *GitHub - COPT-Public/cuPDLP-C: Code for solving LP on GPU using first-order methods · GitHub*. https://github.com/COPT-Public/cuPDLP-C
43. *1. Introduction — cuSOLVER 13.5 documentation*. https://docs.nvidia.com/cuda/cusolver/
44. *4.23. Driver Entry Point Access — CUDA Programming Guide*. https://docs.nvidia.com/cuda/cuda-programming-guide/04-special-topics/driver-entry-point-access.html
45. *5.4. C/C++ Language Extensions — CUDA Programming Guide*. https://docs.nvidia.com/cuda/cuda-programming-guide/05-appendices/cpp-language-extensions.html
46. *GitHub - NVIDIA/optix-sdk: OptiX Software Development Kit · GitHub*. https://github.com/NVIDIA/optix-sdk
47. *WDDM Support for Timeout Detection and Recovery (TDR) - Windows drivers | Microsoft Learn*. https://learn.microsoft.com/en-us/windows-hardware/drivers/display/timeout-detection-and-recovery?redirectedfrom=MSDN
48. *4.1. Unified Memory — CUDA Programming Guide*. https://docs.nvidia.com/cuda/cuda-programming-guide/04-special-topics/unified-memory.html
49. *Implementing High-Precision Decimal Arithmetic with CUDA int128 | NVIDIA Technical Blog*. https://developer.nvidia.com/blog/implementing-high-precision-decimal-arithmetic-with-cuda-int128
50. *cuDSS Data Types — NVIDIA cuDSS*. https://docs.nvidia.com/cuda/cudss/latest/types.html
51. *cuDSS Advanced Features — NVIDIA cuDSS*. https://docs.nvidia.com/cuda/cudss/advanced_features.html
52. *GitHub - NVIDIA/optix-dev: OptiX SDK headers, everything needed to build & run OptiX applications. SDK samples not included. · GitHub*. https://github.com/NVIDIA/optix-dev
53. *1. Introduction — cuSPARSE 13.5 documentation*. https://docs.nvidia.com/cuda/cusparse
54. *Release Notes — NVIDIA cuDSS*. https://docs.nvidia.com/cuda/cudss/latest/release_notes.html
55. *1. Introduction — cuFFT 13.5 documentation*. https://docs.nvidia.com/cuda/cufft/
56. *FastGR: Global Routing on CPU&#x2013;GPU With Heterogeneous Task Graph Scheduler*. https://www.cse.cuhk.edu.hk/~byu/papers/J86-TCAD2023-FastGR.pdf
57. *RTIndeX: Exploiting Hardware-Accelerated GPU Raytracing for Database Indexing | Proceedings of the VLDB Endowment*. https://dl.acm.org/doi/10.14778/3625054.3625063
58. *Cypress: VLSI-Inspired PCB Placement with GPU Acceleration*. https://www.csl.cornell.edu/~zhiruz/pdfs/cypress-ispd2025.pdf
59. *DGR: Differentiable Global Router*. https://wadmes.github.io/cv/raw/DAC24.pdf
60. *DREAMPlace: Deep Learning Toolkit-Enabled GPU Acceleration for Modern VLSI Placement*. https://research.nvidia.com/sites/default/files/pubs/2019-06_DREAMPlace%3A-Deep-Learning//54_1_Lin_DREAMPLACE.pdf
61. *GAMER: GPU-Accelerated Maze Routing*. https://appsrv.cse.cuhk.edu.hk/~sjlin/GAMER%20TCAD2023.pdf
62. *GPU-Accelerated Rectilinear Steiner Tree Generation*. https://yibolin.com/publications/papers/ROUTING_ICCAD2022_Guo.pdf
63. *HeLEM-GR: Heterogeneous Global Routing with Linearized Exponential Multiplier Method*. https://guozz.cn/publication/helemgriccad-24/helemgriccad-24.pdf
64. *GitHub - bbenchoff/OrthoRoute: OrthoRoute: A GPU-accelerated PCB autorouter for KiCad · GitHub*. https://github.com/bbenchoff/OrthoRoute
65. *OrthoRoute | Benchoff Design Portfolio*. https://bbenchoff.com/pages/OrthoRoute.html
66. *X-Check: GPU-Accelerated Design Rule Checking via Parallel Sweepline Algorithms*. https://www.cse.cuhk.edu.hk/~byu/papers/C149-ICCAD2022-GPU-DRC.pdf
67. *InstantGR: Scalable GPU Parallelization for 3-D Global Routing*. https://qqq1357962.github.io/pdf/instantgr2.0.pdf
68. *4.4. Cooperative Groups — CUDA Programming Guide*. https://docs.nvidia.com/cuda/cuda-programming-guide/04-special-topics/cooperative-groups.html
69. *Devices - Blender Developer Documentation*. https://developer.blender.org/docs/features/cycles/devices
70. *Architecture — Multi-Process Service*. https://docs.nvidia.com/deploy/mps/architecture.html
71. *GitHub - NVIDIA/warp: A Python framework for GPU-accelerated simulation, robotics, and machine learning. · GitHub*. https://github.com/Nvidia/warp
72. *GPU Rendering - Blender 5.3 Manual*. https://docs.blender.org/manual/en/latest/render/cycles/gpu_rendering.html
73. *4.2. CUDA Graphs — CUDA Programming Guide*. https://docs.nvidia.com/cuda/cuda-programming-guide/04-special-topics/cuda-graphs.html
74. *GitHub - NVIDIA/physicsnemo: PhysicsNeMo is an open-source framework for researching, implementing, training, and deploying state-of-the-art Physics-AI models · GitHub*. https://github.com/NVIDIA/physicsnemo
75. *Deterministic Execution — Warp 1.20.1*. https://nvidia.github.io/warp/stable/user_guide/deterministic_execution.html
76. *LICENSE AGREEMENT — NVIDIA TensorRT*. https://docs.nvidia.com/deeplearning/tensorrt/latest/reference/sla.html
