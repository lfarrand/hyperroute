# Apple Silicon Acceleration for a Deterministic PCB Router

## Executive Summary

- **Batching Is The First Opportunity**: Your historical result was **43x for 160 independent windows**, while isolated GPU searches lost. Those are your measurements, not a prediction for the current router. -> Retest whole routing waves against the current multicore CPU implementation before accelerating single-net repair.
- **Unified Memory Changes The Integration Cost**: Apple documents CPU/GPU access to the same resource without the traditional system-memory/video-memory copy. Synchronization is still required. -> Keep immutable board snapshots and batched results in shared, versioned arenas rather than repeatedly constructing GPU-only copies. [36]
- **M5's Biggest New Compute Feature Is Not An A* Accelerator**: M5 adds a Neural Accelerator inside each GPU core; M5 Max reaches **40 GPU cores and 614 GB/s**. Apple's greater-than-4x claim concerns peak GPU compute for AI, not integer graph traversal. -> Use TensorOps for suitable dense predictors, while tuning routing kernels separately. [22]
- **Verification Does Not Guarantee Reproducibility**: A GPU can return a different legal route on each platform. A published Metal graph implementation explicitly allows varying BFS parents when several same-depth parents are valid. -> Specify canonical route selection, not just a final legality check. [14]
- **Native Metal Ray Tracing Is Worth Testing, Not Trusting Blindly**: M3 introduced hardware traversal, and Metal supports custom bounding-box intersections and compute queries. These are ray operations, not exact capsule-distance queries. -> Use them as a conservative, independently checked broad phase. [40][19]
- **Copper Images Can Exploit Apple's Tile Architecture**: Tile shaders and imageblocks combine rendering and compute without materializing every intermediate image in device memory. -> Test tile-local integer coverage and reductions, but do not equate ordinary raster coverage with exact copper geometry. [16]
- **Sparse Solves Need A CPU Precision Partner**: Metal lacks native `double`; Accelerate Sparse supports single- and double-precision matrices. Its default multithreaded summation can vary across runs. -> Start with GPU FP32 iteration plus CPU FP64 residual checks, while keeping any board-changing decisions deterministic. [4][13]
- **There Is No Defensible Published Apple PCB Speedup Yet**: The available evidence includes useful algorithms, Apple architecture documentation, and counterexamples, but not this router on these machines. -> Treat the five crossover ranges below as explicit experimental hypotheses, not forecasts.

**Evidence convention.** Hardware and API statements below are verified primary-source facts where cited. Your earlier measurements are identified as supplied measurements. Proposed architectures, crossover ranges, acceptance thresholds, and calculated memory budgets are engineering recommendations or estimates. The report uses documentation available for the requested late-2026 scope; an API's presence in documentation does not establish its availability on the OS installed on either test machine.

## 1. What Is Distinctive About Apple Silicon, And What M5 Changes

Not every requested feature is unique to Apple. Ray tracing, sparse resources, tensor computation, indirect resource binding, and graph execution should not be classified as capabilities without discrete-GPU counterparts. The distinctive opportunity is their integration with Apple's memory topology, tile-local rendering architecture, CPU libraries, and separate Neural Engine.

| Apple feature | What is distinctive here | PCB application | Important qualification |
|---|---|---|---|
| Unified physical memory | CPU and GPU operate on shared resource storage | Shared geometry, congestion snapshots, candidate lists, numerical fields | Shared access still needs synchronization. [36] |
| Large unified capacity | A large board database and numerical workspace can occupy the same system-memory pool | Large tiled boards, multiple routing windows, solver hierarchies | Installed RAM is not an allocation or residency guarantee. [34] |
| TBDR, imageblocks, tile shaders | Rendering and compute can cooperate through temporary tile-local storage | Coverage masks, local copper statistics, tile-local labeling | Local storage does not provide a global board-wide barrier. [16] |
| Metal 4 plus Apple GPU tensors | Native command, binding, synchronization, and ML integration | Repeated routing/field/predictor pipelines | Hardware support and SDK/API availability are separate gates. [29] |
| GPU Neural Accelerators plus separate Neural Engine | Two different acceleration paths for learned models | GPU-resident predictors versus Core ML scheduled inference | They are not interchangeable devices or programming interfaces. [31][33] |
| Accelerate CPU libraries | CPU-side sparse, dense, vector, and neural computation | FP64 correction, coarse solves, small dense blocks, CPU fallback | Library optimization is not a cross-platform bit-identity guarantee. [32][13] |

The implication is architectural specialization, not an Apple-only algorithm: preserve the router's deterministic semantics while implementing a genuinely native Apple execution backend.

### M5 family: verified specifications

Apple announced base M5 on **October 15, 2025**, and M5 Pro/Max on **March 3, 2026**. [24][22]

| Chip/configuration | GPU cores | Unified-memory bandwidth | Relevant compute facts |
|---|---:|---:|---|
| M4 Pro | 16 or 20 in the cited MacBook Pro configurations | 273 GB/s | Useful lower-memory test platform; your machine has 24 GB. [28] |
| M5 | 10 | 153 GB/s | Neural Accelerator in each GPU core; third-generation ray tracing. [24] |
| M5 Pro | Up to 20 | Up to 307 GB/s | Same new GPU architecture; up to 64 GB unified memory. [22] |
| M5 Max, 32-core GPU | 32 | 460 GB/s | Lower-bandwidth Max configuration. [17] |
| M5 Max, 40-core GPU | 40 | 614 GB/s | Up to 128 GB; the cited specifications associate 128 GB with this GPU configuration. [17] |

Thus, your **128 GB M5 Max corresponds to the 40-core configuration** in Apple's cited specifications. Its nominal bandwidth is about **2.25x** the M4 Pro's, calculated as 614/273; that is not a kernel-speedup prediction.

M5's material changes are per-core GPU Neural Accelerators, an enhanced shader core, **second-generation Dynamic Caching**, and **third-generation ray tracing**. M5 Pro and Max also introduce Apple's Fusion Architecture connecting two dies. Apple reports up to 20% higher graphics performance versus the corresponding M4 Pro/Max, and ray-tracing application uplifts of up to 35% for Pro and 30% for Max. Those are selected graphics results, not clearance-query measurements. [22]

**Case study: M5's dense-compute improvement versus routing.** Apple's M5 compute talk describes the new per-shader-core hardware as matrix-multiplication machinery. TensorOps can use it on M5, while older Apple GPUs fall back to optimized shaders. This directly benefits dense convolution or matrix stages, but does not turn priority queues, irregular frontiers, or integer predicates into matrix operations. [31]

For this router, the architectural lesson is to use M5-specific tensor paths for genuinely dense work, not to restructure A* merely to claim Neural Accelerator utilization. Public GPU-core counts also should not be translated into an assumed number of CUDA-equivalent arithmetic lanes; that mapping was not confirmed.

**Decision:** Treat M5 Max as both a larger-capacity platform and a newer dense-ML platform. Measure its integer-routing advantage independently of Apple's AI and rendering claims.

## 2. Shared Memory And Metal 4: Build The Apple Backend Around Them

### Zero-copy buffers: useful, with specific ownership rules

`storageModeShared` makes resource storage accessible to CPU and GPU. Apple recommends shared storage for CPU-populated or CPU/GPU-shared data; private storage remains useful for GPU-only resources. Unified memory removes a transfer boundary, not synchronization or memory-access cost. [7]

`makeBuffer(bytesNoCopy:length:options:deallocator:)` wraps an existing contiguous allocation. Its pointer must be **page-aligned**, the requested length must describe a **page-aligned region**, and the allocation must lie within **one virtual-memory region**. The allocation must remain alive while Metal uses it; an optional deallocator can release it when the buffer is deallocated. [5]

Recommended implementation:

1. Obtain the actual platform page size; do not hard-code a size based on a particular Mac.
2. Allocate page-backed arenas, round allocation lengths appropriately, and retain stable addresses.
3. Wrap arenas with shared no-copy buffers and correctly matched ownership/deallocation.
4. Publish immutable snapshots to the GPU; use separate output arenas or disjoint ranges.
5. Wait for the appropriate completion/event before CPU consumption or arena reuse.

Do not wrap an arbitrary `std::vector` allocation and assume that contiguous storage satisfies page alignment, virtual-region, lifetime, and reallocation requirements.

### Large GPU-visible memory: distinguish three different numbers

- **Installed unified memory:** capacity shared with the CPU, OS, and applications.
- **`maxBufferLength`:** maximum size of one `MTLBuffer`; Apple documents a minimum supported value of **268,435,456 bytes**, but the actual property is device-dependent. [6]
- **`recommendedMaxWorkingSetSize`:** an approximation of resource/heap footprint that avoids adversely affecting GPU runtime performance, not a promise that all installed RAM is available without penalty. [34]

I could not confirm authoritative numeric `maxBufferLength` values for the exact M5 Max and M4 Pro test machines. Query and log them. Do not substitute 128 GB or 24 GB for that property, or assume a historical percentage of RAM remains correct.

**Calculated example:** 5,900 windows of 128 x 128 x 4 states, with only three 32-bit arrays per state, consume **4.64 GB** in decimal units. That excludes occupancy, frontiers, obstacles, congestion, and allocator overhead. Capacity matters even before considering numerical analysis.

### Metal 4's command model is more than a renamed queue

Metal 4 introduces independent `MTL4CommandQueue`, `MTL4CommandBuffer`, encoder, and allocator types. Command buffers can be encoded independently, submitted in groups, and reused; allocator storage is recycled after the associated GPU work finishes. [21]

Use:

- **`MTL4ArgumentTable`** for indexed resource bindings across stages.
- **`MTLResidencySet`** for long-lived board resources and per-wave workspaces, attached to a command buffer or queue.
- **Explicit barriers and events** for dependencies.
- **`MTLTensor`** and **`MTL4MachineLearningCommandEncoder`** for GPU-timeline inference between feature generation and scoring. [29][15]

Two correctness traps deserve emphasis: Metal 4 treats resources as **untracked**, and `MTL4CommandBuffer` does not automatically create strong references to resources as traditional command buffers normally do. Residency, lifetime, and synchronization must be designed deliberately. Events can coordinate old and new Metal queue types. [21]

**Case study: Apple's GPU-timeline ML sample.** Apple converts a Core ML model into a Metal package, compiles a GPU pipeline, binds tensors through an argument table, and encodes inference in a command buffer. It uses a shared event before retrieving results; dynamic input shapes require distinct pipeline states for distinct dimension combinations. [15]

For the router, the corresponding proposed pipeline is congestion-field generation -> fixed-shape predictor -> candidate scoring, without a CPU round trip between every stage. Keep inference explicitly separate from the deterministic commit decision.

For C++20 integration, Apple's **Metal-cpp** is header-only, requires C++17 or later, and reports no measurable wrapper overhead. Confirm coverage in the installed headers for newer APIs; the page inspected did not establish Metal 4 coverage. [39]

**Decision:** Use shared arenas and a native Metal 4 resource/synchronization layer first. Poor submission and ownership design can erase an otherwise fast kernel's advantage.

## 3. Exact Arithmetic And Bit-Identical Final Boards

### Verified limits and unresolved boundaries

| Topic | Verified limit or behavior | Consequence |
|---|---|---|
| 64-bit integers | MSL provides signed `long` and unsigned `ulong`; these are 64-bit types. `long long` is not an MSL substitute. [4] | Use explicit-width host representations and checked layouts, especially across Windows and Apple hosts. |
| Integer arithmetic | Unsigned arithmetic is modulo 2^n; signed overflow is undefined. [4] | Prove ranges or implement checked/multiword arithmetic. |
| Division/remainder | Out-of-range integer division is unspecified; the cited remainder rules leave negative-operand cases undefined. [4] | Explicitly implement required signed rounding and remainder semantics. |
| 32-bit atomics | MSL lists integer atomic types and aliases, including `atomic_int` and `atomic_uint`; it also lists `atomic_bool`. [4] | Use documented 32-bit integer atomics as the baseline. |
| Floating atomics | `atomic_float` is available on OSes supporting Metal 3 or later; the family table lists floating atomics from Apple7. [4][2] | Availability does not make floating accumulation order-independent. |
| 64-bit atomics | Current feature tables advertise the full set on Apple9+, while the MSL subsection directly confirmed here explicitly describes `atomic_ulong` min/max. [2][4] | See the documentation qualification below; do not silently assume 64-bit CAS compiles everywhere. |
| Native FP64 | MSL does not support `double`. [4] | FP64 numerical correction belongs on CPU, or needs explicit software arithmetic. |
| Threads per threadgroup | Apple9/Apple10 theoretical maximum: **1,024**. Actual per-pipeline maximum can be lower. [2] | Query `maxTotalThreadsPerThreadgroup`. |
| Threadgroup memory | Apple9/Apple10: **32 KB** total allocation limit in the table. [2] | Full search windows generally cannot live entirely in threadgroup memory. |
| SIMD scheduling width | Exposed by `threadExecutionWidth`; per-pipeline limits depend on resources. [46] | Do not bake an assumed subgroup width into correctness. |
| Single-buffer size | Runtime `maxBufferLength`, documented as at least 256 MiB. [6] | Segment very large arrays when required. |
| Compute timeout | The system may terminate work that runs too long, or times out waiting for an event. No numeric universal limit was stated. [23] | Split persistent work into bounded, restartable dispatches. |

The important distinction is that integer width, atomic width, compiler support, and GPU-family support are separate questions.

**64-bit atomic qualification.** The current hardware table maps M3/M4 to **Apple9** and M5 to **Apple10**, and explicitly says full 64-bit atomics begin at Apple9. However, I could not establish the exact language/SDK gate or callable general 64-bit compare-exchange overload from the MSL material retrieved. The dedicated subsection confirms unsigned 64-bit min/max. This is a real documentation boundary, not grounds to state either "Metal has no 64-bit atomics" or "every 64-bit atomic operation is usable in every target build." [2][4]

Compile operation-specific probes for the deployed SDK and language version. A safe implementation strategy is 32-bit atomic state where bounds permit it, documented 64-bit minima where needed, and a separate deterministic reconstruction phase rather than a mandatory packed 64-bit distance/parent CAS.

### Fast math: disabling it is necessary, not sufficient

The specification gives separate controls for math optimization mode and FP32 function precision. Both default to fast behavior. `-fno-fast-math` selects safe mode and precise FP32 functions, but **safe mode still sets FP contraction on**. Use `-ffp-contract=off` when contraction must be disabled. [4]

Even then, the specification permits denormal flushing and describes more than one rounding behavior. Safe FP32 is therefore not a general cross-vendor bit-identity contract. [4]

### A deterministic protocol, not just deterministic kernels

Recommended contract:

1. Quantize coordinates, costs, penalties, and committed scores with specified units and rounding.
2. Bound every intermediate, including squared distances and orientation products. Use localized coordinates, multiword arithmetic, or CPU fallback where 64 bits are insufficient.
3. Define a total ordering for ties: net ID, layer, coordinates, predecessor ID, candidate ID, and iteration as appropriate.
4. Use snapshot-based waves and deterministic merges. Never let first-finishing work determine ownership.
5. Reconstruct canonical paths from finalized distance labels, rather than accepting whichever atomic predecessor update won a race.
6. Keep stopping criteria semantic: iteration count, exhausted frontier, or proven bound, not elapsed wall time.
7. Make CPU fallback implement the same selection contract, not merely return another legal route.

**Case study: legal BFS trees that are not identical.** The Metal graph source explicitly permits BFS parent variation. Every resulting tree can be correct, yet a router using those parents would emit different traces. [14]

The same problem applies to floating predictors and solvers. Their outputs can be advice only if they change scheduling without changing the reference-defined committed choice, or if the decisive values are recomputed under a deterministic contract. CPU validation of a GPU-proposed route's clearance alone does not establish that contract.

**Decision:** Define canonical observable results before optimizing. Otherwise platform-specific acceleration will produce platform-specific boards even when every board passes DRC.

## 4. Workload A: Thousands Of Independent Small Shortest-Path Searches

**Best fit:** native integer Metal compute, shared snapshots, SIMDgroup cooperation, and Metal 4 batched submission. The primary parallelism should be **across windows**, with carefully bounded cooperation inside a window.

A practical starting design is one threadgroup per small window, or a deterministic assignment of several groups to larger windows through separate dispatch phases. Store full labels/frontiers in device buffers; reserve threadgroup memory for local queues, compact frontier fragments, or reductions. A 128 x 128 x 4 window already has 65,536 states, so even one 32-bit label per state exceeds the documented 32 KB threadgroup budget. [2]

Use size buckets to prevent a few difficult windows from dominating a dispatch. Compare bounded bucketed relaxation, active-frontier relaxation, and CPU A*; do not assume that replacing the radix heap with full-window sweeps is beneficial. Across negotiated-congestion waves, evaluate all searches against an immutable congestion snapshot, then merge occupancy and history updates deterministically.

**Case study: your previous 160-window result.** Your supplied experiment showed that one GPU window lost badly, wavefront search performed 2.3-2.7x more expansions, and full sweeps performed roughly 10x more cell updates. Yet batching 160 independent windows produced a reported 43x advantage over the stated CPU comparison. The mechanism is amortization and concurrency despite extra work, not a superior single-search algorithm.

The current 60-130+ net waves may sit near an implementation-dependent crossover, while a first pass involving thousands of nets provides much more batching opportunity. Neither observation establishes the crossover against today's multicore CPU code; window dimensions, frontier shape, and the independence partition matter more than net count alone.

**Published evidence:** no Apple-specific speedup was confirmed for weighted, bounded 3D PCB A* matching this workload. As adjacent evidence, `metal-graph` reports **1.5 ms** BFS on an M4 Max for an RMAT graph with 262k vertices and 4.2M edges. It is unweighted graph traversal, not thousands of small grid searches, and its comparisons are end-to-end library API comparisons. [14]

**What can go wrong:** excess relaxations, frontier contention, register pressure, long-tail windows, occupancy loss, shared-memory bandwidth competition with CPU work, and unsafe global spin barriers. Differential-pair routing must preserve its coupled state and constraints; splitting the two members into unrelated shortest paths is not a valid acceleration.

**Decision:** Prioritize first-pass independent windows and batched BGA alternatives. Keep single-net repair, narrow endgames, and highly constrained paired searches on CPU until measurements show otherwise.

## 5. Workload B: Hardware BVHs For Clearance Queries

**Best fit:** `MTLAccelerationStructure`, primitive and instance descriptors, custom bounding-box geometry, intersection functions, and compute-kernel intersection queries. M3/Apple9 introduced hardware traversal and intersection-function reordering. [20][40]

A proposed PCB representation is a primitive structure per layer or spatial partition, with instances where useful for repeated or transformed geometry. Represent segment, arc, pad, drill, and polygon bounds conservatively; retain exact original geometry and stable object IDs in separate buffers. Native triangles are useful for suitable decompositions, but neither triangle nor curve hits are exact clearance predicates.

Metal supports **Bezier, Catmull-Rom, B-Spline, and linear curves**, with interpolated radii; round curves default to cylindrical cross sections, with flat curves also available. These may help represent rounded traces for broad-phase purposes, but they do not replace exact arc/capsule arithmetic. [19]

### The essential distinction: ray intersection versus swept-volume overlap

For a finite-segment clearance query, a possible broad phase is to expand obstacle bounds by a conservatively chosen query envelope, then trace the centerline over a bounded interval. Different width/clearance classes may justify separate structures or conservative maximum expansion. This is an engineering construction, not a native Metal "capsule clearance" operation.

Endpoint contact, zero-length segments, tangencies, layer separation, coordinate conversion, and floating-point BVH bounds all require explicit handling. Enumerate candidate intersections rather than accepting only a nearest hit; deduplicate and canonicalize IDs before exact processing. Metal's intersection-query interface explicitly supports enumeration, whereas an intersector calls a table of custom intersection functions. [20]

**Case study: moving traces and refit.** Apple's ray-tracing guidance describes refitting an existing structure for changed primitive positions as cheaper than rebuilding, while compaction reduces structure storage. For routing, this suggests a relatively static obstacle structure plus a smaller changing structure for newly committed traces. [19]

The benefit depends on amortization: repeated clearance queries against stable geometry can repay construction, whereas rebuilding after every tiny route edit may not. Refit also needs benchmarking against periodic rebuilds as spatial quality changes; no PCB-specific ratio was confirmed.

**Published speedup:** none confirmed for exact Apple PCB clearance checking. Apple's M5 rendering uplifts do not establish the speedup of custom bounding-box queries plus CPU exact predicates.

**Critical safety rule:** a final CPU verifier must independently verify the board, not merely check the GPU's returned candidates. An omitted candidate cannot be repaired by testing the candidates that were returned. Zero misses in testing is necessary, but a conservative-domain argument and ambiguous-case fallback are still required.

`MPSRayIntersector` is legacy: Apple marks it deprecated, including **macOS 14.0**. New work should target native Metal acceleration structures; the inspected deprecation page itself did not state a replacement recommendation. [26]

**Decision:** Test native BVHs for large repeated batches, but retain the CPU geometry index and independent exact audit as correctness backstops.

## 6. Workload C: Copper Rasterization, Zones, Islands, And Distance Fields

**Best fit:** a hybrid of coarse rendering, tile shaders/imageblocks, and integer compute. Apple's tile architecture can keep intermediate per-tile data local; raster order groups order qualified accesses by overlapping fragments at the same pixel/sample. They are not general synchronization for arbitrary memory locations. [16]

Programmable blending can implement application-specific combinations of coverage or attributes. Imageblocks can hold tile-local masks, counts, or intermediate classifications. Use integer operations for committed occupancy; do not assume ordinary fixed-function blending provides arbitrary integer reductions or exact geometric coverage.

### Conservative rasterization status

**I could not confirm a public Metal conservative-rasterization mode or an API guarantee equivalent to hardware overestimate rasterization in the consulted primary documentation.** The feature tables document programmable blending, tile shaders, imageblocks, and raster order groups, but do not establish conservative copper coverage. [2]

Accordingly, design as though hardware conservative coverage is unavailable. Ordinary rasterization and MSAA sample coverage do not establish that every cell touched by arbitrarily thin copper is emitted. A safe proposed method is conservative integer cell bounds followed by exact integer segment/cell, arc/cell, or polygon/cell tests, with explicit overflow handling.

**Case study: the original Jump Flooding Algorithm.** Rong and Tan's paper explicitly presents an approximation: some cells can fail to receive their true nearest seed. The reported errors are often few, and variants reduce them, but that is not exact Euclidean-distance correctness. [42]

If a missed nearest seed makes the selected seed farther away, treating that distance as a clearance certificate can be unsafe. Use jump flooding for congestion shaping, visualization, or seed proposals; use an exact discrete distance transform, a proven conservative bound, or exact boundary checks when the field can authorize routing. Even an exact distance to raster seeds is not automatically distance to the original continuous copper boundary.

### Sparse images and heap management

Sparse textures are useful for large board fields with inactive regions. Metal uses sparse heaps, tile mappings, and residency tracking; sparse heaps use private storage and sizes that are multiples of the queried `sparseTileSizeInBytes`. [8][47]

Mapping uses `MTLResourceStateCommandEncoder` and tile-coordinate regions. Mapping is asynchronous; Apple explicitly warns against changing assigned memory during reads/writes and requires synchronization. Multiple resource-state encoders accessing the same sparse heap must execute sequentially. [43]

Do not assume sparse textures provide a general sparse-buffer facility for CSR matrices. For aliasing heaps, similarly track the last use before recycling storage.

| Copper operation | Recommended representation | Principal risk |
|---|---|---|
| Zone coverage and fill support | Conservative cell classification plus continuous boundary geometry | Raster connectivity differs from electrical connectivity |
| Island detection | Integer connected components with canonical labels | Thin necks, diagonal contact rules, and tile seams |
| Copper density/balance | Integer counts or fixed-point area accumulators | Overflow and inconsistent boundary-cell area rules |
| Clearance field | Exact/conservative transform with geometry refinement | Approximate distance overestimates safety |

The common requirement is a specified relationship between continuous geometry and cells, not merely a fast image kernel.

**Published speedup:** no matched Apple PCB result was confirmed. The original JFA measurements used a GeForce 6800 GT and cannot predict current Apple performance. [42]

**Decision:** Exploit tile-local work, but preserve continuous geometry as the authority for zone topology, clearances, creepage, antipad slivers, and return-path audits.

## 7. Workload D: Thermal And DC SPD Solves With 1-50M Unknowns

**Best fit:** matrix-free or compact-stencil Metal compute, preconditioned conjugate gradient, a suitable multigrid/domain preconditioner, and CPU FP64 residual/correction work. This is a proposed design, not a measured Apple result.

For regular finite-volume regions, matrix-free application avoids explicitly loading every column index. Irregular geometry, anisotropic material coefficients, interfaces, and electrical connectivity may still require compact sparse structures. First establish the mathematical system: an unanchored DC component or insufficient thermal boundary conditions can leave a nullspace rather than the assumed SPD problem.

Accelerate Sparse provides direct methods such as Cholesky/QR and iterative methods. Apple notes that iterative methods use less memory but generally need problem-specific preconditioning. The presence of these CPU APIs should not be confused with a native Metal FP64 sparse factorization library. [13]

### Capacity is manageable; conditioning is harder

The following is a **calculated storage example**, not an Apple allocation guarantee. Assume 50M rows, seven nonzeros per row, 32-bit column indices and row offsets, and six dense work vectors. Decimal GB are used; preconditioners, assembly storage, and extra copies are excluded.

| Storage | FP32 values/vectors | FP64 values/vectors |
|---|---:|---:|
| CSR matrix | 3.0 GB | 4.4 GB |
| Six vectors | 1.2 GB | 2.4 GB |
| Total | **4.2 GB** | **6.8 GB** |

This shows why 50M unknowns need not exceed a 24 GB machine's raw capacity. It does not show that a direct factorization, a large fill-producing preconditioner, or all application workspaces will fit comfortably. Individual buffers must also obey runtime limits.

### Proposed mixed-precision path

Keep most iterations on GPU: operator application, preconditioning, vector updates, and reductions. Periodically compute the residual in CPU FP64 against the original system, using shared storage with explicit handoff. Compare true residual, conservation, temperatures, and voltage drops, not just an internally maintained FP32 norm.

Use flexible or revised methods if the chosen preconditioner does not satisfy the assumptions of standard PCG. Severe conditioning can make FP32 iteration stagnate; the absence of native GPU FP64 is a substantive limitation, not a compiler setting. [4]

**Case study: numerical GPU acceleration that lost on M1.** The AppleNumericalComputing SpMV study reports that multithreaded C++ performed best on its Mac mini and that Metal offered little benefit at realistic tested sizes. Its CG study also reports a CPU vDSP advantage up to 4096 x 4096, but those CG tests use dense matrices and must not be extrapolated to 50M-row sparse systems. [38][41]

The mechanism is familiar: launch/synchronization costs and low arithmetic intensity can dominate. Faster M5 hardware does not remove the need to fuse operations, retain data on GPU, and select an effective preconditioner.

### Accelerate, AMX, And SME As CPU Partners

Accelerate supplies CPU BLAS/LAPACK, vector routines, Sparse Solvers, and BNNS; its dense libraries select suitable processor instructions at runtime. [32]

AMX should be described carefully: the cited MIT thesis calls its instruction interface undocumented and discusses reverse engineering. Separately, the original Hello SME research demonstrates Arm SME on M4, with source and microbenchmarks. These establish different programming interfaces; they do not justify assuming a particular AMX/SME hardware mapping across all M3-M5 variants. [30][37]

The sensible uses are dense coarse systems, block preconditioners, small frontal matrices, and batched dense work. Matrix units do not automatically accelerate irregular scalar SpMV.

Accelerate Sparse runs multithreaded by default and documents varying summation results; `VECLIB_MAXIMUM_THREADS=1` is its documented repeatability option. That is not a guarantee of identical results across vendors or library versions. [13]

**Published speedup:** none confirmed for 1-50M-unknown Apple PCB thermal/DC solves. **Decision:** benchmark complete solves to a CPU-checked residual, including preconditioning and correction, not isolated SpMV bandwidth.

## 8. Workload E: Analytical Placement Gradients And FFT/DCT Density

**Best fit:** custom Metal pin/net kernels for wirelength and binning; MPSGraph FFT operations for density transforms; Accelerate/vDSP as the CPU comparison. MPSGraph can build and compile graphs, and tensors can be backed by Metal resources. Apple provides an FFT image-filtering sample. [12][25]

Use the established **electrostatic placement** formulation where appropriate: smooth wirelength plus density potential/forces. That does not remove PCB-specific rotations, courtyards, keepouts, board-edge constraints, layer restrictions, or discrete component legality.

**Case study: DREAMPlace's successful but non-transferable speedup.** DREAMPlace uses weighted-average wirelength and electrostatic density, with DCT/IDCT-related routines implemented using FFT techniques. It reported **35x and 43x global-placement speedups** over RePlAce with 40 threads, with average solution-quality difference within 0.2%, using a Tesla V100. [44]

That supports the algorithmic opportunity, not an Apple or PCB speedup. Its large VLSI populations amortize global transforms and pin-parallel work; a PCB with much fewer movable objects may spend more time on constraint handling and launch overhead. Keep the analytical phase and final legalization separately measurable.

A repository-reported Apple FFT example provides narrower evidence: on M1, an N=4096 FFT implementation reports **1.78 microseconds** versus **2.29 microseconds** for vDSP, described as 29% faster. This is an author-reported kernel result, not a full 2D placement-density iteration or M5 result. [18]

For exact output, avoid floating atomics for bin accumulation where order matters. Use bounded integer/fixed-point contributions and deterministic reductions; define CPU handling of boundary bins and overflow. MPSGraph FFT output itself is not established as bit-identical across GPU vendors, so its influence on committed placement requires the same advice-versus-decision separation described earlier.

Annealing has a different parallelism profile: evaluate independent moves or replicas with a specified counter-based random stream and deterministic conflict resolution. Do not accept whichever move finishes first. The final CPU evaluation must preserve the reference-defined ordering, not merely find the move legal.

**Published speedup:** strong non-Apple VLSI evidence; limited Apple FFT evidence; no matched Apple PCB placement result. **Decision:** test full gradient iterations and complete placements at real PCB sizes before adopting a GPU numerical stack wholesale.

## 9. Workload F: MIS, Coloring, And Conflict-Graph Scoring

**Best fit:** compact CSR/bitset representations, integer Metal compute, subgroup reductions, and snapshot-based graph rounds. For small conflict graphs, CPU bitsets may remain the best choice; batch many independent tile graphs to create useful GPU work.

For a deterministic maximal independent set, assign a total priority order from stable IDs and any explicitly specified priority function. In each round, select vertices that dominate their active neighbors, then remove them and their neighbors in a separate phase. For coloring, compute proposals and conflicts from snapshots, resolving ties by the same total order. Ensure that the result is the required **maximal** independent set, not merely an independent subset.

Score construction is often simpler than graph selection: bounded integer neighbor counts, conflict weights, and candidate penalties can be reduced in parallel. Arithmetic must be associative within the proven range; saturation or overflow handling must be specified identically on every backend.

**Case study: the Metal graph library's split between throughput and canonical output.** The library demonstrates GPU graph operations, but also documents that BFS parents can vary. In contrast, its top-k API specifies deterministic ordering with user-index tie-breaking and a bit-identical CPU fallback for selection. [14]

This contrast is directly relevant: a conflict score can be correct while its tied winner differs. Specify the total ordering and CPU fallback before comparing throughput. Also avoid claiming that a general graph library's BFS or PageRank benchmark establishes MIS/coloring performance.

**Published speedup:** no Apple-specific MIS/coloring speedup matching this router was confirmed. The available M4 Max BFS measurement is evidence of feasible graph throughput, not a transferable multiplier. [14]

**What can go wrong:** skewed degree distributions, atomic hot spots, graph construction cost, launch overhead across many rounds, and nondeterministic insertion or traversal order. A globally synchronized phase should be a dispatch boundary, not a spin-wait between independently scheduled threadgroups.

**Decision:** Begin with batched scoring and deterministic graph rounds. Promote MIS/coloring to GPU only when its complete construction-plus-solution cost beats the CPU path.

## 10. Workload G: Learned Congestion And Routability Predictors

**Best fit depends on data location.** If congestion and geometry features already reside on GPU, use Metal 4's GPU-timeline ML encoder or TensorOps. If the predictor is independently scheduled and compatible with Core ML's partitioner, test the Neural Engine through Core ML.

Do not conflate three systems:

| System | Appropriate role | What not to assume |
|---|---|---|
| M5 GPU Neural Accelerators | Dense matrix/convolution operations inside GPU shader work | They do not accelerate arbitrary graph control flow. [31] |
| Neural Engine through Core ML | Compatible model operations scheduled with CPU/other units as configured | Selecting CPU-and-Neural-Engine does not force every operation onto ANE. [33] |
| BNNS/BNNSGraph | CPU neural execution and fallback | BNNSGraph is explicitly CPU-based, not an ANE command API. [9] |

Choose based on measured placement and end-to-end latency, not the label "AI accelerator."

**Case study: Core ML may decline an eligible accelerator.** Apple's performance-analysis documentation explains that device placement considers transfer and ramp-up costs, not only operation compatibility. Its compute plan exposes eligible devices, chosen devices, and estimated relative costs; timing reports provide separate prediction measurements. [33]

For a small congestion model, forcing a device combination can therefore lose to a CPU or GPU path. Inspect the compute plan and test `.cpuOnly`, `.cpuAndGPU`, `.cpuAndNeuralEngine`, and `.all` where applicable. Keep shapes stable when using compiled GPU inference; Apple's Metal sample requires separate pipeline states for different dynamic-dimension combinations. [33][15]

The late-2026 TensorOps session also describes cooperative tensors, quantized formats, and additional low-precision formats associated with macOS/iOS 27. Do not require those formats unless the deployed SDK/OS supports them; none is necessary for exact integer routing. [27]

**Published speedup:** Apple's greater-than-4x peak GPU AI-compute claim supports testing M5's dense path, not a fourfold routability-predictor or router speedup. No matched predictor result was confirmed. [22]

**Main risks:** partitioning overhead, unsupported operators, shape recompilation, model-domain shift, and platform-dependent scores. For strict final-board identity, use learned output to schedule reference-equivalent work, or recompute decisive priorities canonically. Merely rounding a floating output does not guarantee identical rounding outcomes near thresholds.

**Decision:** Prefer GPU-timeline inference when the features are already on GPU; prefer ANE only when measured whole-pipeline latency or energy justifies the handoff.

## 11. Five Ranked Apple-Specific Experiments

**All crossover ranges and thresholds in this section are proposed engineering hypotheses, not published measurements.** Measure against the current optimized multicore CPU path. Count submission, synchronization, preprocessing, rebuilding, CPU verification, and fallback costs.

| Rank | Experiment and APIs | Expected useful batch/crossover hypothesis | Pass/fail criterion | Main risk |
|---|---|---|---|---|
| **1** | **Shared-arena, Metal 4 batched routing.** Shared/no-copy `MTLBuffer`, `MTL4CommandAllocator`, argument tables, residency sets, integer compute. | Start with **128-512 independent windows** as the crossover hypothesis. Sweep 1, 8, 32, 64, 128, 256, 1,024 and the real large-wave population. | Pass at **>=2x end-to-end wave throughput** on a representative large-wave set, with identical committed routes and no material small-wave regression because CPU fallback remains available. | Extra relaxations and long-tail windows overwhelm concurrency. |
| **2** | **Tile-local copper masks and audits.** Render passes, tile shaders, imageblocks, raster order groups; sparse `MTLHeap`/textures where occupancy is sparse. | Hypothesize benefit around **4-16M active cells** per multi-layer operation, with enough geometry per tile to amortize setup. | Pass at **>=2x** complete mask/statistics time versus CPU, exact integer classifications where required, and zero missing conservative cells. Validate seams and thin features. | Raster coverage is not conservative; sparse mapping or tile scratch costs dominate. |
| **3** | **Native RT clearance broad phase.** Primitive/instance `MTLAccelerationStructure`, bounding-box descriptors, intersection queries/functions, refit. | Hypothesize **100k-1M queries** against at least **10k primitives**, with roughly **10 or more query batches per build/refit**. | Pass at **>=1.5x** total query-plus-exact-check throughput versus the tuned CPU spatial index, including amortized structure costs; no missed candidates in bounded-domain/adversarial tests and conservative fallback for unresolved cases. | Ray-query semantics, floating bounds, rebuild cost, or false-positive volume erase gains. |
| **4** | **Shared-memory mixed-precision thermal/DC iteration.** Metal compute, shared vectors, explicit events, CPU Accelerate Sparse/BLAS for correction/coarse work. | Hypothesize benefit from **1M unknowns upward** when a solve has enough iterations to retain data on GPU; test 1M, 5M, 10M, and 50M rather than assume monotonic wins. | Pass at **>=2x time-to-solution** at a chosen CPU-FP64-checked relative residual, initially **1e-8**, plus application conservation/error checks. Fail on stagnation or excessive memory pressure. | Conditioning, reduction synchronization, or preconditioning dominates. |
| **5** | **M5 GPU TensorOps versus Core ML ANE predictor.** `MTLTensor`, ML command encoder, TensorOps; Core ML compute-unit configurations and compute-plan inspection. | Hypothesize GPU wins at **8-32 fixed-shape 128 x 128 or 256 x 256 crops**; test ANE separately at **1-8 crops** for latency. | Pass at **>=1.5x feature-to-consumable-score latency** versus the CPU model, with no changed committed board under the deterministic protocol. Record energy as a separate objective. | Partitioning/handoffs dominate, or scores change committed choices across platforms. |

These hypotheses deliberately give the M4 Pro opportunities to win at smaller batches, while allowing the M5 Max to exploit larger resident populations. They do not imply that the M5 Max necessarily has the lower latency crossover.

The APIs underlying these experiments are documented in Apple's no-copy, Metal 4, tile-rendering, ray-tracing, sparse-mapping, and GPU-ML materials. [5][21][16][20][43][15]

Use fixed input snapshots and record SDK/OS, GPU family, pipeline thread limits, memory budgets, shader build flags, allocation failures, and fallback counts. Run cold and warm cases, and separate single-stage gains from complete-board time. Select batches by stable IDs; do not let runtime speed choose which work is omitted.

**Decision:** Fund experiments 1 and 2 first, because they target broad existing work without introducing a model or a new numerical convergence problem. Treat experiment 3 as an amortization-and-conservatism test, not an assumed RT-core victory.

## Synthesis

The best Apple implementation is neither a portable lowest-common-denominator compute backend nor a GPU replacement for the deterministic CPU router. It is a specialized execution layer around a shared, platform-independent decision contract.

| Dimension | Integer Metal compute | Native RT and tile rendering | GPU tensors / Core ML ANE | Accelerate CPU partner |
|---|---|---|---|---|
| Mechanism | Explicit bounded arithmetic and parallel rounds | Specialized spatial traversal or tile-local processing | Dense learned computation and device scheduling | Optimized sparse/dense/vector computation |
| Strongest scope | Batched paths, scoring, labeling | Repeated clearance broad phase, copper images | Congestion/routability advice | FP64 correction, coarse solves, small work |
| Exactness trade-off | Can match a specified integer contract | Requires conservative geometry/coverage treatment | Floating results are not a cross-device decision contract | Library repeatability is narrower than cross-platform identity |
| Amortization requirement | Enough independent states/windows | Enough queries or active image work per setup | Enough model work to repay dispatch/partitioning | Often preferable when tasks are small or irregular |
| Evidence limitation | No matched PCB wave benchmark | No matched exact PCB speedup | Peak AI throughput is not predictor latency | Older studies can favor CPU, but do not predict M5 |

This comparison exposes three important tensions.

First, **unified memory removes copies but not bandwidth competition**. Running CPU exact verification, GPU routing, and numerical analysis concurrently can compete for the same memory system. Shared storage is an integration advantage, not permission for uncontrolled overlap. Apple's own guidance requires safe timing and multi-buffering where updates would race. [36]

Second, **specialized hardware and exactness are complementary only with a sound boundary**. Native RT can prioritize likely obstacle candidates; tile shaders can accelerate conservative masks; ML can prioritize work. None alone defines the exact route that must be committed. The independent CPU audit remains necessary, but canonical decision semantics are the additional requirement for identical boards.

Third, **M5's densest compute advantage does not coincide with the router's most irregular work**. TensorOps can use new M5 matrix hardware, while the dominant first-pass routing opportunity is likely concurrency across independent windows. These should be separate kernels, separate benchmarks, and separate performance claims. [31]

**Bottom line:** implement shared arenas and Metal 4 batching first; add tile-local integer geometry and measured BVH broad phases next; keep sparse solves mixed-precision and predictors advisory. Preserve a single canonical output contract across Apple, other GPUs, CPU fallback, and thread counts.

## References

### Apple hardware and architecture

- Apple, **M5 announcement**, including GPU Neural Accelerators, bandwidth, and ray tracing. [24]
- Apple, **M5 Pro and M5 Max announcement**, including Fusion Architecture, Dynamic Caching, specifications, and qualified performance claims. [22]
- Apple Support, **M5 Pro/Max MacBook Pro specifications**. [17]
- Apple Support, **M4 Pro/Max MacBook Pro specifications**; Apple, **M4 Pro/Max chip announcement**. The latter establishes M4 Pro's chip-level 64 GB ceiling, which differs from particular product configurations. [28][45]
- Apple, **Metal Feature Set Tables**. [2]
- Apple Tech Talk, **Explore GPU advancements in M3 and A17 Pro**. [40]

### Metal APIs, WWDC sessions, and downloadable samples

- Apple, **No-copy buffers**, **storage modes**, **maximum buffer length**, and **recommended working-set size**. [5][7][6][34]
- Apple Tech Talk, **Metal Compute on MacBook Pro**. [36]
- Apple, **Metal Shading Language Specification**; **Calculating threadgroup and grid sizes**; **command-buffer timeout**. [4][46][23]
- WWDC25, **Discover Metal 4**; Apple, **Understanding the Metal 4 core API**. [29][21]
- Apple sample source, **Running a machine learning model on the GPU timeline**. [15]
- Apple, **Ray tracing with acceleration structures**; WWDC23, **Your guide to Metal ray tracing**, including curve and query material. [20][19]
- Apple downloadable samples, **Control the ray tracing process using intersection queries** and **Rendering a curve primitive in a ray tracing scene**. [11][3]
- Apple, **MPSRayIntersector** deprecation status. [26]
- Apple, **Tailor your apps for Apple GPUs and tile-based deferred rendering**. [16]
- Apple sample and documentation, **Streaming large images with sparse textures**, **Assigning memory to sparse textures**, and **Creating sparse heaps and sparse textures**. [8][43][47]
- Apple, **Metal-cpp**, header/source integration. [39]

### Numerical libraries and ML

- Apple, **Accelerate overview** and **Sparse Solvers**. [32][13]
- Apple, **MPSGraph**, and downloadable **Filtering images with MPSGraph FFT operations** sample. [12][25]
- Apple, **BNNS/BNNSGraph** and **Analyzing a Core ML model's performance in Xcode**. [9][33]
- Apple Tech Talk, **Accelerate your machine learning workloads with the M5 and A19 GPUs**. [31]
- WWDC26, **Optimize custom machine learning operations with Metal tensors**. [27]

### Papers and executable source evidence

- Rong and Tan, **Jump Flooding in GPU with Applications to Voronoi Diagram and Distance Transform**, original paper. [42]
- Lin et al., **DREAMPlace: Deep Learning Toolkit-Enabled GPU Acceleration for Modern VLSI Placement**, paper and linked source repository. [44]
- **AppleNumericalComputing**, SpMV and CG source/benchmark studies. [38][41]
- **AppleSiliconFFT**, author-reported M1 FFT source and benchmarks. [18]
- **metal-graph**, Metal graph source, M4 Max benchmarks, and determinism qualifications. [14]
- **Hello SME! Generating Fast Matrix Multiplication Kernels Using the Scalable Matrix Extension**, original research, source, and M4 microbenchmarks. [37][35]
- Zhou, **Performance Analysis of the Apple AMX Matrix Accelerator**, MIT thesis, for the documented distinction between Accelerate access and reverse-engineered AMX instructions. [30]

## References

1. *MLComputeUnits | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/mlcomputeunits
2. *Metal-Feature-Set-Tables*. https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf
3. *Rendering a curve primitive in a ray tracing scene | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/rendering-a-curve-primitive-in-a-ray-tracing-scene
4. *Metal Shading Language Specification*. https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf
5. *makeBuffer(bytesNoCopy:length:options:deallocator:) | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/mtldevice/makebuffer(bytesnocopy:length:options:deallocator:)
6. *maxBufferLength | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/mtldevice/maxbufferlength
7. *Choosing a resource storage mode for Apple GPUs | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/choosing-a-resource-storage-mode-for-apple-gpus
8. *Streaming large images with Metal sparse textures | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/streaming-large-images-with-metal-sparse-textures
9. *BNNS | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/bnns-library
10. *GitHub - ShoYamanishi/AppleNumericalComputing: Study and Implementations of Numerical Algorithms on Apple M1 and A* Devices · GitHub*. https://github.com/ShoYamanishi/AppleNumericalComputing
11. *Control the ray tracing process using intersection queries | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/control-the-ray-tracing-process-using-intersection-queries
12. *Metal Performance Shaders Graph | Apple Developer Documentation*. https://developer.apple.com/documentation/metalperformanceshadersgraph
13. *Sparse Solvers | Apple Developer Documentation*. https://developer.apple.com/documentation/accelerate/sparse-solvers-library
14. *GitHub - tabulai/metal-graph: Metal-native graph analytics for Apple Silicon · GitHub*. https://github.com/tabulai/metal-graph
15. *Running a machine learning model on the GPU timeline | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/running-a-machine-learning-model-on-the-gpu-timeline
16. *Tailor your apps for Apple GPUs and tile-based deferred rendering | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/tailor-your-apps-for-apple-gpus-and-tile-based-deferred-rendering
17. *MacBook Pro (16-inch, M5 Pro or M5 Max) - Tech Specs - Apple Support*. https://support.apple.com/en-us/126319
18. *GitHub - aminems/AppleSiliconFFT: High performance Apple Silicon GPU FFT paper · GitHub*. https://github.com/aminems/AppleSiliconFFT
19. *Your guide to Metal ray tracing - WWDC23 - Videos - Apple Developer*. https://developer.apple.com/videos/play/wwdc2023/10128
20. *Ray tracing with acceleration structures | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/ray-tracing-with-acceleration-structures
21. *Understanding the Metal 4 core API | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/understanding-the-metal-4-core-api
22. *Apple debuts M5 Pro and M5 Max to supercharge the most demanding pro workflows - Apple*. https://www.apple.com/newsroom/2026/03/apple-debuts-m5-pro-and-m5-max-to-supercharge-the-most-demanding-pro-workflows
23. *MTLCommandBufferError.Code.timeout | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/mtlcommandbuffererror-swift.struct/code/timeout
24. *Apple unleashes M5, the next big leap in AI performance for Apple silicon - Apple*. https://www.apple.com/newsroom/2025/10/apple-unleashes-m5-the-next-big-leap-in-ai-performance-for-apple-silicon/
25. *Filtering images with MPSGraph FFT operations | Apple Developer Documentation*. https://developer.apple.com/documentation/MetalPerformanceShadersGraph/filtering-images-with-mpsgraph-fft-operations
26. *MPSRayIntersector | Apple Developer Documentation*. https://developer.apple.com/documentation/metalperformanceshaders/mpsrayintersector
27. *Optimize custom machine learning operations with Metal tensors - WWDC26 - Videos - Apple Developer*. https://developer.apple.com/videos/play/wwdc2026/330?time=0
28. *MacBook Pro (14-inch, M4 Pro or M4 Max, 2024) - Tech Specs - Apple Support*. https://support.apple.com/en-us/121553
29. *Discover Metal 4 - WWDC25 - Videos - Apple Developer*. https://developer.apple.com/videos/play/wwdc2025/205
30. *Performance Analysis of the Apple AMX Matrix Accelerator*. https://commit.csail.mit.edu/papers/2025/Jonathan_Zhou_SB_Thesis.pdf
31. *Accelerate your machine learning workloads with the M5 and A19 GPUs - Tech Talks - Videos - Apple Developer*. https://developer.apple.com/videos/play/tech-talks/111432
32. *Accelerate Overview - Apple Developer*. https://developer.apple.com/accelerate
33. *Analyzing a Core ML model’s performance in Xcode | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/analyzing-a-core-ml-model-s-performance-in-xcode
34. *recommendedMaxWorkingSetSize | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/mtldevice/recommendedmaxworkingsetsize
35. *Microbenchmarks | Hello SME documentation*. https://scalable.uni-jena.de/opt/sme/micro.html
36. *Metal Compute on MacBook Pro - Tech Talks - Videos - Apple Developer*. https://developer.apple.com/videos/play/tech-talks/10580
37. *Overview | Hello SME documentation*. https://scalable.uni-jena.de/opt/sme/index.html
38. *AppleNumericalComputing/08_sparse_matrix_vector_mul at main · ShoYamanishi/AppleNumericalComputing · GitHub*. https://github.com/ShoYamanishi/AppleNumericalComputing/blob/main/08_sparse_matrix_vector_mul
39. *Get started with Metal-cpp - Metal - Apple Developer*. https://developer.apple.com/metal/cpp/
40. *Explore GPU advancements in M3 and A17 Pro - Tech Talks - Videos - Apple Developer*. https://developer.apple.com/videos/play/tech-talks/111375
41. *AppleNumericalComputing/15_conjugate_gradient at main · ShoYamanishi/AppleNumericalComputing · GitHub*. https://github.com/ShoYamanishi/AppleNumericalComputing/blob/main/15_conjugate_gradient
42. *Jump Flooding in GPU with Applications to Voronoi Diagram and Distance Transform*. https://www.comp.nus.edu.sg/~tants/jfa/i3d06.pdf
43. *Assigning memory to sparse textures | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/assigning-memory-to-sparse-textures
44. *DREAMPlace: Deep Learning Toolkit-Enabled GPU Acceleration for Modern VLSI Placement*. https://research.nvidia.com/sites/default/files/pubs/2019-06_DREAMPlace%3A-Deep-Learning/54_1_Lin_DREAMPLACE.pdf
45. *Apple introduces M4 Pro and M4 Max - Apple*. https://www.apple.com/newsroom/2024/10/apple-introduces-m4-pro-and-m4-max
46. *Calculating threadgroup and grid sizes | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/calculating-threadgroup-and-grid-sizes
47. *Creating sparse heaps and sparse textures | Apple Developer Documentation*. https://developer.apple.com/documentation/metal/creating-sparse-heaps-and-sparse-textures
