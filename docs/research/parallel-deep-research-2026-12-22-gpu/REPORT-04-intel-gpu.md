# Intel GPU Acceleration Without Sacrificing Deterministic PCB Results

## Executive Summary

- **Determinism Requires More Than Legal Routes**: Your CPU verifier can reject an illegal GPU proposal, but two different legal proposals can still produce different boards. -> Make candidate selection, tie-breaking, reconstruction, and commit order canonical; otherwise keep GPU output advisory.
- **SYCL Is the Main Intel Compute Path**: DPC++ gives access to Level Zero, Intel-specific ESIMD programming, oneDPL, and the Intel math ecosystem. Direct Level Zero adds lower-level scheduling and instrumentation, rather than a different set of arithmetic units. -> Use SYCL as the main backend and selective native interoperability, not five independently maintained implementations. [34][39]
- **Arc Does Not Have One FP64 Story**: Intel's architecture table lists no native FP64 for Xe-HPG/Alchemist, but lists native FP64 for Xe-LPG, Xe2-HPG, and Xe2-LPG. A 2026 paper measures Arc Pro B60 DGEMM at **0.76 TFLOP/s**, versus **11.9 TFLOP/s** SGEMM. -> Distinguish A-series from Xe2 hardware and do not equate native FP64 with high FP64 throughput. [42][30]
- **Embree Has a Crucial GPU Boundary**: Embree **4.5.0**, dated November 2, 2026, supports GPU user geometry and curves, but `rtcPointQuery` and `rtcCollide` are not available in SYCL device code. -> Use Embree for batched intersection candidates, not as an assumed GPU nearest-clearance or exact collision oracle. [15]
- **Zero-Copy Can Matter More Than Kernel Speed**: An older Intel-integrated-GPU experiment found roughly **3.5x** end-to-end improvement for a copy/store workload when using host/shared rather than device USM. It did not establish a win over a multicore CPU. -> Test allocation strategy and CPU interference together, especially for copper masks, density, and repeated graph passes. [10]
- **Sparse BLAS Is Not a Complete Sparse Solver**: oneMKL supplies GPU sparse operations; Ginkgo supplies a DPC++ execution path for iterative methods. I could not confirm a supported oneMKL PARDISO-on-Arc GPU interface. -> Evaluate preconditioned iterative solves, including matrix-free alternatives, rather than planning around an unverified GPU direct solver. [1][38][39][24]
- **Windows Watchdogs Shape Kernel Design**: The default WDDM TDR threshold is **2 seconds** for the relevant completion/preemption timeout, not a universal promise that every kernel may run for exactly two seconds. -> Use bounded dispatch epochs and never require customers to disable TDR. [20][19]
- **No Current Router Crossover Is Established**: Your historical **160-window, 43x** result is useful evidence of batching potential, but not a current comparison against a tuned 8-24-core CPU. -> Treat the five crossover ranges below as explicitly labeled experimental hypotheses, not published or measured wins.

## 1. Freeze Canonical Decisions Before Offloading Work

The recommended architecture has three classes of GPU work:

| Class | Suitable operations | Requirement before affecting the board |
|---|---|---|
| Authoritative, reproducible computation | Integer occupancy, integer costs, canonical graph priorities, exact integer reductions | Same arithmetic semantics, algorithmic result, and tie rules on every backend |
| Conservative acceleration | Broad-phase bounds, candidate generation, certified lower bounds | No false negatives; CPU exact processing preserves the canonical answer |
| Non-authoritative advice | Learned congestion estimates, approximate distances, floating placement gradients | Advice must not change the final selected result unless a canonical computation independently establishes it |

The key distinction is **legality versus identity**. Suppose an Intel GPU proposes the north-side BGA escape and a different GPU proposes the south-side escape. Both can pass exact clearance checks and still change subsequent congestion, layer assignment, and length matching. CPU legality verification alone does not satisfy your hard rule.

For negotiated congestion, freeze the cost and occupancy snapshot for a wave, compute proposals against that snapshot, then commit in a fixed net/connection order. If your intended algorithm instead updates costs after every net, parallel execution must reproduce those semantics or be explicitly treated as a different, non-authoritative search strategy. Integer congestion counts help, but do not resolve algorithmic ordering differences.

For shortest paths, an atomic minimum can produce deterministic final distances without producing deterministic predecessors. A racing predecessor write is not a valid tie rule. Prefer canonical reconstruction from converged labels, using a specified neighbor ordering and handling zero-cost transitions without introducing cycles. Alternatively, define a complete ordered label that includes every tie-breaking field and implement updates consistently.

Specify the numerical contract explicitly:

- Coordinate and cost units, scaling, rounding, and division semantics.
- Overflow bounds and widening rules. Do not rely on signed C++ overflow.
- Canonical IDs and ordering for nets, objects, candidates, and graph vertices.
- Reduction order where arithmetic is not exact and associative.
- Identical behavior on GPU fallback, timeout, allocation failure, and changed thread counts.

This matters even with Intel numerical libraries. oneMKL documents floating-point non-associativity and conditional reproducibility; its documented GPU coverage is not a blanket cross-vendor guarantee for sparse operations, FFTs, or arbitrary reductions. [49]

**Design consequence:** establish the canonical CPU result and its arithmetic contract first. A GPU optimization passes only when it preserves that result, not merely when the resulting board remains legal.

## 2. Five Programming Paths: SYCL First, Native APIs Selectively

The useful distinction between these APIs is their programming model, library ecosystem, interoperability, and control. They generally do not expose mutually exclusive arithmetic hardware.

| Path | Windows support and requirements | Linux support and requirements | Distinctive value for this application | Principal limitation |
|---|---|---|---|---|
| **Level Zero** | Intel graphics compute driver exposing Level Zero; loader and compatible runtime | Intel compute-runtime/NEO, Level Zero loader, supported Intel kernel driver and firmware | Explicit command submission, memory allocation, engine discovery, native handles, metrics, RTAS extension access | Low-level Intel-oriented backend; substantial synchronization and lifetime responsibility |
| **SYCL with DPC++** | Supported DPC++ release plus its qualified graphics driver and OS | Supported DPC++ release, Intel compute runtime, compatible kernel/firmware | C++ host/device integration; ESIMD; oneDPL; oneMKL and Ginkgo integration; native Level Zero interoperability | Extension and library support vary by compiler, backend, device, and release |
| **OpenCL** | Intel OpenCL ICD/runtime supplied for supported hardware | Intel OpenCL runtime through an ICD loader | Mature C API; existing kernels; Intel USM extension; well-documented integrated-memory buffer paths | Less direct integration with the SYCL library ecosystem; optional features must be queried |
| **Vulkan compute and ray query** | Intel Vulkan graphics driver | Normally Mesa ANV plus the appropriate Intel kernel/firmware stack, rather than NEO as the Vulkan implementation | Compute/graphics interoperability, ray queries, rasterization, explicit resource management | No automatic oneMKL/Embree integration; extra shader and resource-management implementation |
| **Direct3D 12** | Native Windows graphics-driver path | No native Linux D3D12 path recommended here; translation layers are a different deployment proposition | Compute plus DXR/inline ray-query and raster integration in a Windows graphics application | Windows-specific; does not provide the SYCL USM/math ecosystem |

Intel's compute-runtime project identifies Level Zero and OpenCL as its compute APIs and lists production support spanning Alchemist, Battlemage, and several integrated generations. Intel's Arc A-series guide documents DXR 1.0/1.1 and Vulkan ray tracing, including `VK_KHR_ray_query`. [11]

### Driver versions: use release pairings, not a universal minimum

DPC++ 2026 release notes list Windows client driver **32.0.101.8826** for the 2026.1-2026.2 pairing. The same notes change supported client operating systems across releases: 2026.2 removes Windows 10 support for the relevant client GPU configuration even though individual graphics-driver packages can still support Windows 10. [55]

That distinction is concrete. Intel's Arc Pro driver package dated **September 25, 2026**, version **32.0.101.8976**, lists Windows 10 22H2 and Windows 11 configurations. That establishes a driver-package support claim, not qualification of every DPC++ release on those operating systems. [53]

On Linux, Intel recommends supported distribution kernels and packages. Its client installation guidance distinguishes GPUs needing kernel 6.8-era support from those needing 6.17-era support. The Xe kernel-driver baseline for Xe2 does not imply that the same old kernel supports every later SKU. The late-2026 support matrix separately lists Panther Lake Xe3 validation. [47][3]

**Deployment recommendation:** qualify a tuple of GPU PCI ID, OS, kernel/firmware, graphics/compute driver, compiler, and library versions. Do not publish one driver number as the minimum for all Arc A, Arc B, Arc Pro, Xe, Xe2, and Xe3 devices.

### Core APIs versus extensions

Use Level Zero core allocation, queues, events, and discovery normally. Enumerate extensions before using relaxed allocation limits, RTAS operations, or experimental metrics. Current RTAS documentation uses `Ext` entry points such as `zeRTASBuilderCreateExt` and `zeRTASBuilderBuildExt`; it should not be described indiscriminately as an old experimental-only interface. [35][43]

SYCL command graphs remain an extension whose support must be checked. The current Intel compiler design document describes Level Zero, CUDA, and HIP implementations and partial OpenCL mapping; older articles describing a narrower backend set are not a reliable late-2026 support matrix. [54]

Also note a narrow interoperability restriction: DPC++ 2026 notes say that the newer Level Zero adapter's `make_queue()` import accepts an **in-order native command list**; importing an out-of-order list has undefined behavior. This is not a prohibition on all out-of-order SYCL queues. [55]

**Choice:** implement the Intel compute backend in SYCL, add ESIMD kernels where profiling justifies them, and use native Level Zero for selected memory, submission, RTAS, and instrumentation needs. Add Vulkan or D3D12 when their graphics/ray-query integration provides a demonstrated advantage.

## 3. FP64 Depends on Architecture, Not the Arc Label

The blanket assertion that all consumer Arc GPUs emulate double precision is not supported by the sources reviewed.

| Architecture and representative products | Native FP64 status established by the cited sources | Practical interpretation |
|---|---|---|
| **Xe-LP**, such as Tiger Lake/Iris Xe | Intel table: **No** | Do not assume a native FP64 solver path |
| **Xe-HPG / Alchemist**, such as Arc A770 and Alchemist-based Pro A products | Intel table: **No** | Optional software emulation is not equivalent to native FP64 |
| **Xe-LPG / Meteor Lake Core Ultra graphics** | Intel architecture table: **Yes** | Still query the actual driver/device and measure throughput |
| **Xe2-HPG / Battlemage**, including Arc B580; Arc Pro B60 measured in the paper | Intel table: **Yes**; paper confirms Xe2 FP64 | Native support does not make this a high-throughput scientific GPU |
| **Xe2-LPG / Lunar Lake Core Ultra graphics** | Intel architecture table: **Yes** | Potential FP64 execution path, with integrated bandwidth and power constraints |
| **Xe3 / Panther Lake graphics and corresponding Pro configurations** | **Native FP64 and its rate not directly confirmed in the reviewed primary excerpts** | Probe capabilities; retain a CPU path; do not infer from the Pro name or preceding generation |

The architecture entries come from Intel's GPU architecture table. The 2026 Xe2 paper separately reports native FP64 at **1/16 of FP32** and measured Arc Pro B60 DGEMM/SGEMM throughput of **0.76/11.9 TFLOP/s**. These are architecture/paper findings, not a measured sparse-solver rate for your application. [42][30]

### Case study: Arc Pro B60 overturns the wrong procurement rule

A rule saying "Arc means emulated FP64" would unnecessarily exclude the B60. Conversely, a rule saying "native FP64 means an excellent thermal-solver GPU" would ignore its large throughput asymmetry and the importance of memory traffic and preconditioning. The published B60 result illustrates both errors: native double precision exists, but its measured dense throughput is far below single precision. [30]

For thermal and DC analysis, benchmark SpMV, dot products, preconditioner application, and full convergence. Dense DGEMM is useful evidence about arithmetic capability, not a substitute for those measurements.

### What FP64 emulation actually means

Intel compute-runtime's OpenCL FAQ says FP64 is enabled by default on platforms with native support. It also describes optional IGC-based emulation on other platforms, using `OverrideDefaultFP64Settings=1` and `IGC_EnableDPEmulation=1`. The documented emulation is **Linux-only**, carries no full-conformance commitment, and is expected to lose performance. [17]

Therefore:

- Do not make emulation a production requirement for Arc A-series users.
- Do not assume that enabling the extension creates a cross-vendor bit-identical arithmetic contract.
- Do not infer that a Xe2 card is emulating merely because a paper also studies an INT8-based emulated DGEMM algorithm.

### INT64: representation, instruction support, and throughput are different questions

Intel's architecture documentation lists INT64 among vector-engine arithmetic data types, but the reviewed primary material does not establish a complete per-generation throughput table for 64-bit add, compare, multiply, divide, and atomics. [42]

Use 64-bit types where required, but measure individual operations. A cost representation that is cheap for add/compare can still be expensive for multiplication or division. I could not confirm a defensible universal claim such as "64-bit integer operations run at half INT32 speed" across these generations.

**Choice:** prefer bounded 32-bit local costs and indices where mathematically safe, with explicit widening at accumulation boundaries. Preserve a 64-bit implementation for cases that need it; choose based on proven bounds, not silent truncation.

## 4. Query Atomic, Allocation, Watchdog, and Metric Limits

There is no single useful "Intel GPU limit" for this collection of devices. Query the deployed device and expose the results in diagnostics.

| Concern | Relevant interface or check | Router-specific consequence |
|---|---|---|
| FP64 and module capabilities | SYCL `aspect::fp64`; Level Zero module properties and FP64 flags | Reject unsupported numerical kernels before compilation/submission |
| 64-bit atomics | SYCL `aspect::atomic64`; Level Zero module flags; API-specific atomic capabilities | Do not infer atomic support from availability of a 64-bit scalar type |
| Vulkan integer atomics | `VK_KHR_shader_atomic_int64`, with buffer/shared feature checks | Separate global labels from workgroup-local labels if capabilities differ |
| Workgroup, subgroup, and local-memory limits | Device compute properties | Tune queue/frontier tiles per architecture; do not hard-code one subgroup width |
| Per-allocation maximum | Level Zero `maxMemAllocSize`; corresponding SYCL/OpenCL query | A large board may need chunked arrays even when total memory is sufficient |
| Larger allocations | `ZE_RELAXED_ALLOCATION_LIMITS_EXT_FLAG_MAX_SIZE` | Extension can relax a limit; it does not create physical memory |
| Subdevices and engines | `zeDeviceGetSubDevices`, queue-group properties | Discover actual partitions and engines; do not assume an Arc card can be arbitrarily split |
| Performance metrics | Level Zero Tools metric groups/streamers; experimental tracer where available | Measure bandwidth, occupancy-related behavior, and submission effects on the actual driver |

Level Zero documents allocation, module, compute, and queue-group properties. Its relaxed-allocation extension permits allocations above the reported maximum under extension rules, rather than promising unlimited allocations. [37][35]

Vulkan's baseline integer atomics and optional 64-bit extensions must be distinguished. Floating atomic support is also feature-specific. Even when an integer atomic operation is exact, a winner-takes-all protocol around it can remain order-dependent. [48]

For graph and congestion counters, aggregate within workgroups before issuing global atomics where possible. Intel's optimization guidance specifically discusses local aggregation to reduce global atomic traffic. This is a performance technique, not permission to change the deterministic update semantics. [46]

### TDR and bounded work

Microsoft describes WDDM timeout detection in terms of work completion/preemption, with a default **2-second** timeout. Recovery can reset the GPU and purge video-memory allocations. Registry controls are for driver development and testing; applications should not manipulate them. [20][19]

Use bounded routing epochs, bounded raster tiles, and interruptible solver iteration groups. An engineering target such as **10-50 ms per dispatch epoch** is a proposed responsiveness budget, not an Intel or Microsoft execution limit. Avoid a persistent kernel whose correctness depends on the watchdog never firing.

A host API's wait timeout is also not the same thing as a guaranteed device execution deadline. Linux is not governed by WDDM TDR, but that does not justify designing around unbounded kernels or assuming immunity to driver hang recovery.

### Metrics and subdevices

Level Zero's experimental metric tracer uses metric-group activation, tracer creation, enable/disable, raw-data reads, and decoding. Its availability is an extension/driver question, not a guaranteed capability of every Arc configuration.

I could not confirm one uniform Windows/Linux permissions and counter-availability matrix covering every requested device. Make instrumentation optional, and distinguish device execution timestamps from host wall time, queueing, packing, CPU verification, and fallback costs.

**Choice:** build a capability-driven backend, but do not let capability-driven algorithm selection change the canonical board. Different kernels may implement the same result; unsupported features must select an equivalent fallback.

## 5. USM and Hybrid Scheduling Decide the Integrated-GPU Case

### USM is not synonymous with zero-copy

| Allocation | Intel-documented behavior | Best initial use here |
|---|---|---|
| **Device USM** | Accessible by the specified device; remains device allocation | Repeated dGPU frontier arrays, CSR data, density grids, scratch storage |
| **Host USM** | Remains host memory; accessible by context devices, potentially over PCIe on a dGPU | Small control/result buffers; integrated-GPU shared-data experiments |
| **Shared USM** | Accessible by host and the specified device; may migrate; other devices do not automatically get equivalent access | Convenient iGPU experiments and irregular host/device collaboration, with migration measured |
| **Ordinary system allocation** | Direct device access depends on shared-system-USM capabilities and driver/kernel support | Only after explicit capability checks; not a universal `malloc`-is-GPU-memory assumption |

Intel documents those allocation distinctions and the cost of shared-memory migration or ping-pong. Its shared-system-USM documentation separately describes per-device read/write/atomic/concurrent-access capabilities. [22][21]

On integrated graphics, CPU and GPU use the same physical DRAM. True no-copy operation is therefore possible, but physical sharing does not eliminate mapping, synchronization, cache effects, page faults, or memory-bandwidth contention. The Intel OpenCL zero-copy guide documents a specific `CL_MEM_USE_HOST_PTR` path with **4096-byte alignment** and allocation size a multiple of **64 bytes**, and also recommends runtime-allocated buffers where appropriate. Those are conditions for that documented OpenCL buffer path, not universal alignment requirements for every SYCL allocation. [52]

The Intel OpenCL USM extension also exposes host/device/shared allocation distinctions and access-capability queries. It is useful when an existing OpenCL implementation needs Intel-specific memory behavior without a complete SYCL rewrite. [60]

### Case study: a measured allocation win, not a measured CPU win

Fumero's original Level Zero experiment used integrated graphics in an i9-10885H and i7-12700K, with copy/store sizes from **64 MB to 4 GB**. On the laptop, host/shared allocations produced approximately **3.5x** better end-to-end performance than the device-allocation version; matrix multiplication showed much less difference. The timing included movement and execution rather than isolating kernel arithmetic. [10]

The mechanism is directly relevant to your software: a cheap GPU pass can be dominated by avoidable staging, whereas a more compute-intensive pass can amortize it. But this experiment does **not** show that an iGPU beats a modern multicore CPU, and it is not a Xe2/Xe3 router benchmark.

| Published measurement | What it establishes | What it does not establish |
|---|---|---|
| Approximately **3.5x** allocation-strategy improvement in the older integrated-GPU copy/store experiment | Memory placement can reverse the attractiveness of an offload | GPU superiority over an 8-24-core CPU |
| **7.9 GCUPS** on UHD 630 and **14.79 GCUPS** on UHD 770 in a sequence-alignment paper | Integrated GPUs can sustain substantial throughput on suitably structured integer work | A shortest-path or PCB geometry crossover |
| **126.8 GCUPS** for Arc A770 plus UHD 770 in that paper | A heterogeneous implementation can use both devices | The incremental gain over A770 alone for your workloads |

The latter figures are application-specific published results, not directly comparable router measurements. [33]

### The CPU baseline must include P-cores and E-cores

Compare against a tuned whole-CPU implementation, not one P-core multiplied by a core count. Measure physical P-cores, P+E cores, and SMT where the processor actually provides it. Also measure GPU offload while CPU routing or verification remains active.

Intel's hybrid scheduling guide recommends allowing the OS to make topology-aware decisions and warns against indiscriminate hard affinity. oneTBB provides arena controls for concurrency and threads per core; a newer core-type selector is explicitly a preview facility in the cited documentation. [14][41][32]

For the GPU helper thread, compare normal scheduling, a P-core preference, and an E-core preference. A P-core can reduce submission latency but also removes a valuable CPU worker; an E-core may be adequate when command graphs and batched submission reduce host work. Prefer event-driven waits over a busy-spin design that quietly consumes a core.

### Systems with both integrated and discrete Intel graphics

Enumerate the iGPU and dGPU as separate devices. Do not treat them as arbitrary subdevices of one uniform-memory accelerator. Host/shared pointer accessibility and cross-device access need capability checks; shared USM associated with one device does not automatically provide efficient access from the other. [22][21]

A promising division is dGPU-resident batched search or sparse solves, iGPU shared-memory density/occupancy work, and CPU exact geometry and canonical commits. This is a proposed decomposition, not a measured win. CPU/iGPU contention and simultaneous-device overhead can make it slower than using the dGPU alone.

**Answer to the iGPU question:** it is worth testing for large, predictable, repeatedly reused integer/streaming workloads with little staging. It is a weak first choice for one irregular A* window, tiny repair searches, or work competing with an already bandwidth-saturated CPU. I could not establish a published current crossover against a tuned 8-24-core CPU for these exact router workloads.

## 6. Batched Searches and Conflict Graphs Need Integer-First Kernels

The recommended initial mapping is:

| Workload | Best initial Intel path | Published foundation | Main risk |
|---|---|---|---|
| **(a) Thousands of small grid searches** | SYCL/Level Zero, then ESIMD specialization; resident windows and bounded epochs | Intel ESIMD and command-graph implementation documentation | Divergence, extra expansions, local-memory pressure, inconsistent tie-breaking |
| **(b) Clearance candidates** | Embree 4 SYCL and RT hardware; compare Vulkan ray query for suitable representations | Embree GPU support and Level Zero RTAS documentation | Floating broad-phase misses; rebuild cost; no GPU point-query API |
| **(c) Copper raster and connected regions** | Integer SYCL/ESIMD compute; optional conservative Vulkan/D3D raster prepass | Intel integer programming facilities; Khronos conservative-raster rules | Grid topology differs from continuous copper topology |
| **(d) Thermal/DC SPD solves** | Ginkgo DPC++ or composed oneMKL sparse operations; matrix-free alternative | Ginkgo DPC++ and oneMKL sparse interfaces | Preconditioner quality, FP64 rate, memory footprint, reproducibility |
| **(e) Placement gradients** | SYCL reductions and oneMKL DFT for advice; integer density/HPWL where authoritative | oneMKL DFT and reproducibility documentation | Floating reductions and transcendental/FFT differences alter moves |
| **(f) MIS, coloring, conflict scoring** | Integer SYCL plus oneDPL scans/key sorting; deterministic priorities | oneDPL algorithm specifications | Atomic winner order, unstable ties, irregular memory access |

These are architectural recommendations, not published PCB-router speedups. [34][54][15][43][59][39][49]

### Batched grid searches: exploit the outer parallelism first

Your historical measurements point toward independent windows, not toward parallelizing a single radix heap. The earlier wavefront method's **2.3-2.7x** expansion inflation and roughly **10x** full-window update count are reminders that faster updates do not necessarily compensate for doing much more work. Those are your older measurements on smaller boards, not current Intel performance claims.

For the current **5,900-net first pass**, group windows by state count, layer count, expected frontier size, and estimated difficulty. Pack structure-of-arrays data and keep static obstacles/cost fields resident. Compare one workgroup per small window with subgroup-cooperative and multi-workgroup variants for larger windows. Avoid letting one pathological window hold an entire oversized batch hostage.

Intel-specific optimization should be selective. ESIMD provides explicit vector types, block operations, gathers/scatters, and masked access, making it worth testing on neighbor evaluation and packed occupancy/cost updates. It is Intel-GPU-specific and has programming restrictions; it should not replace ordinary SYCL everywhere by assumption. [34]

Keep single-net repair and difficult endgame searches on the CPU unless current profiling disproves that choice. The optimization target is full wave completion, including canonical commit and CPU verification, rather than a favorable cell-update benchmark.

### Command graphs help repeated pipelines, not bad search algorithms

An older Intel command-graph example reports roughly **140-142 microseconds** without a graph versus **117-119 microseconds** with it. That illustrates a real reduction in repeated submission overhead, but the absolute saving is small compared with milliseconds of extra search work. [36]

Capture recurring reset, expand, compact, reduce, and completion-check sequences when the supported graph API makes this practical. Maintain a normal submission fallback with identical semantics. Do not extrapolate that small example into a router-wide speedup.

### MIS, coloring, and conflict scoring

Use immutable per-round state and a total priority such as `(priority_score, stable_vertex_id)`. Compute tentative winners, resolve against the snapshot, and commit deterministically. A maximal independent set is not a maximum independent set; make sure the chosen heuristic and its tie rules match your intended placer/router behavior.

oneDPL supplies segmented reductions/scans and key-sorting operations. Its specification explicitly distinguishes unstable `sort_by_key` from stable `stable_sort_by_key`. Stability alone is insufficient if the input order is already nondeterministic; a complete key containing the stable ID is safer.

**Choice:** prioritize integer scoring, scans, compaction, and large independent search batches. Do not begin by translating the CPU's single-window priority queue literally or by replacing it with unconditional full-window sweeps.

## 7. Embree 4.5 Accelerates Candidates, Not Exact PCB Legality

### What the GPU implementation actually supports

Embree 4.5's manual lists GPU support for curves, point geometry, user geometry, filter callbacks, and other scene features. However, there are important API distinctions:

| Feature | GPU status in the cited Embree manual | PCB implication |
|---|---|---|
| Curve primitives | Supported, including the documented curve types/bases | Potential representation for track-like geometry; not an automatic exact circular-arc representation |
| Custom user geometry | Supported | Procedural segment/capsule candidates are possible |
| Filters/intersection callbacks | Supported through the documented argument mechanism | Design for device-callable callbacks and their restrictions |
| Callbacks stored on geometry objects | Not supported in the same GPU manner | Pass callbacks through `RTCIntersectArguments` / `RTCOccludedArguments` |
| `rtcPointQuery` in SYCL device code | **Not supported** | No assumed GPU nearest-point/clearance API |
| `rtcCollide` in SYCL device code | **Not supported** | No assumed general GPU collision-pair service |

These distinctions are explicit in the manual. Point primitives being supported does not imply point-query traversal is supported. [15]

### Case study: custom geometry is available, but the desired query may not be

A capsule around a track segment is a natural PCB clearance object. Embree GPU user geometry makes a specialized procedural intersection implementation plausible. But if the desired operation is "find every object closer than clearance to this arbitrary point or segment," the absence of device-side `rtcPointQuery` means that the API cannot simply be used as a drop-in GPU replacement for a CPU distance-query engine. [15]

The engineering response is to choose a conservative query representation and explicitly enumerate candidates, or to keep a CPU distance/BVH path. This avoids a common failure mode: writing fast GPU ray queries that answer a different geometric question from the clearance audit.

### Level Zero's RTAS builder is host-side

The Level Zero extension documents **host construction** of acceleration structures for GPU use. It supports triangles, quads, procedural AABBs, and instances, with device-format queries and a special copy operation where required. It is not evidence of a general GPU-side BVH construction service. [12]

The current entry points include `zeRTASBuilderCreateExt`, `zeRTASBuilderGetBuildPropertiesExt`, `zeRTASBuilderBuildExt`, and the extension copy operation. Do not assume its acceleration-structure binary is interchangeable with Vulkan or DXR structures. [43]

For mostly static pads, drills, outlines, and keepouts, amortized RTAS construction can be attractive. For rapidly changing rip-up/reroute copper, rebuilding and synchronization may dominate. Measure static and dynamic geometry separately.

### Hardware ray tracing remains floating-point candidate machinery

Arc A-series documentation confirms hardware ray-tracing use through DXR and Vulkan RT. But Khronos specifies traversal behavior that matters here: numerical inaccuracies are expected, candidate order is unspecified, and an AABB candidate may require application-side intersection validation. [26]

For clearance checking:

1. Represent each relevant object's conservative bounds, including clearance inflation.
2. Ensure the query covers the required finite segment/capsule region, not merely an infinitely thin ray.
3. Enumerate every candidate needed by the exact decision; do not stop at the first arbitrary hit.
4. Sort by canonical object ID if processing order affects output.
5. Perform exact CPU segment/arc/pad/drill/polygon tests, including holes and layer relationships.

A zero-miss test corpus is necessary but is not a mathematical proof that floating traversal is conservative for every legal coordinate. If a no-false-negative envelope cannot be established, retain a CPU broad phase or use the GPU only to prioritize checks.

**Choice:** Embree is the strongest first Intel-specific geometry experiment, but its deliverable should be faster candidate processing with unchanged exact answers, not "GPU-exact clearance."

## 8. Copper Rasterization Needs a Platform-Independent Integer Contract

For zone fill, island detection, copper density, and distance fields, start with integer compute rather than vendor rasterization as the authoritative representation.

Define grid origin, cell size, sample/coverage meaning, boundary inclusion, hole/winding rules, and overflow bounds. For arcs, use exact grid predicates where practical or a tessellation whose error bound is incorporated conservatively. A fixed-point implementation is reproducible only after its rounding and range semantics are fixed.

### Case study: conservative rasterization solves coverage, not identity

Khronos conservative rasterization specifies overestimated coverage and exposes implementation-dependent overestimation properties. Coverage can include any pixel touched by a primitive, including boundary cases. That makes the feature useful for conservative candidate masks, but not a promise of identical raster bits across GPU vendors. [59]

For your copper model, a Vulkan or D3D12 conservative-raster prepass can identify tiles that need work. An integer SYCL kernel should then produce the canonical cell result, or the CPU should refine all ambiguous cells. This uses the graphics hardware without allowing its implementation-specific edge behavior to change the board.

The individual audits need different semantics:

| Operation | Useful GPU formulation | What must not be inferred |
|---|---|---|
| Zone occupancy | Integer cell/primitive tests and tiled compaction | Occupied cells exactly reproduce continuous polygon topology |
| Island detection | Deterministic connected components with canonical minimum labels | Raster connectivity proves a continuous copper bridge exists |
| Copper density | Integer counts or explicitly defined covered-area accumulation | Pixel count is exact continuous polygon area |
| Distance fields | Exact integer grid-distance algorithm or conservatively bounded field | Grid distance automatically equals continuous segment/arc clearance |
| Creepage and return paths | Candidate masks and auxiliary fields | Euclidean distance proves surface creepage or reference-plane continuity |
| Antipad slivers | Fine-grid candidate detection plus exact refinement | A sliver smaller than the pitch cannot exist |

These are proposed formulations and correctness boundaries, not measured Intel implementations.

On Intel, test ESIMD block access and bit operations for packed masks, ordinary SYCL for irregular boundary cells, and oneDPL scans/segmented operations for tile compaction and component bookkeeping. The documented ESIMD operations include masked memory access and bit-manipulation facilities; oneDPL supplies the relevant segmented primitives. [34]

Zero-copy is especially relevant when the CPU constructs geometry descriptors, the iGPU processes large masks, and the CPU consumes compact audit results. It is less compelling when both CPU and iGPU stream the same large arrays simultaneously and compete for memory bandwidth.

**Choice:** make the grid representation deterministic and use graphics rasterization only as an optional conservative accelerator. Keep continuous topology and final copper legality in the exact geometry model.

## 9. Sparse Solves: Native FP64 Helps, Preconditioning Still Dominates

For **1-50 million unknowns**, solver architecture and memory planning are more consequential than the presence of a library name.

### What oneMKL and Ginkgo establish

oneMKL documents GPU sparse operations including sparse matrix-vector multiplication and sparse triangular operations. Its 2026 notes describe additional sparse functionality and DFT support, but these do not establish a complete GPU direct-solver interface on Arc. [1][9]

Ginkgo provides a DPC++ executor for Intel GPUs and an iterative-solver/preconditioner framework. The Intel article discusses Arc A770 in its testing history, while its highlighted SpMV comparison uses Data Center GPU Max, not consumer Arc. Those results must not be transferred to B580 or an integrated GPU. [38][39]

I could not confirm a supported **oneMKL PARDISO GPU path on Arc**. Intel's cited 2026 PARDISO performance article uses a dual-Xeon platform, so it is not Arc GPU evidence. [24]

### Case study: a useful library operation is not a useful full solve

A fast SpMV can lose overall if the preconditioner is weak, expensive to construct, unavailable on the selected backend, or causes too many iterations. Ginkgo's DPC++ path is therefore a useful implementation starting point, but each required solver and preconditioner needs backend-specific confirmation and measurement. [38][39]

oneMKL's 2026 release notes also contain device/API-specific sparse known issues, including a Linux buffer-interface diagonal-update crash and a Windows buffer-interface matrix-matrix issue on particular integrated generations. These are release-specific cautions, not claims that all sparse operations are unreliable. They argue for pinning a tested library version and maintaining residual checks. [9]

### Memory model for your problem size

The following is an **analytical storage estimate**, not a benchmark or a library requirement. Assume seven nonzeros per row, CSR with 32-bit column indices and row pointers, and six dense solver vectors. Values are decimal GB and exclude preconditioners, temporary buffers, boundary metadata, and allocator overhead.

| Unknowns | FP32 CSR | Six FP32 vectors | FP32 subtotal | FP64 CSR | Six FP64 vectors | FP64 subtotal |
|---|---:|---:|---:|---:|---:|---:|
| **1 million** | 0.060 GB | 0.024 GB | **0.084 GB** | 0.088 GB | 0.048 GB | **0.136 GB** |
| **50 million** | 3.0 GB | 1.2 GB | **4.2 GB** | 4.4 GB | 2.4 GB | **6.8 GB** |

These subtotals show why the top end is plausible for some devices but not automatically comfortable. AMG hierarchies, additional vectors, or direct-factorization fill can substantially increase storage; per-allocation limits can matter independently of total capacity.

### Recommended solver comparison

Evaluate three implementations:

1. **Matrix-free preconditioned CG** for sufficiently regular finite-volume stencils. Avoid storing coefficients/indices that can be generated cheaply and identically.
2. **CSR-based preconditioned CG**, using Ginkgo DPC++ or composed oneMKL operations, for irregular connectivity.
3. **Mixed-precision GPU work with higher-precision residual/refinement**, only where convergence and error bounds are demonstrated.

Ensure the model really is SPD: floating electrical islands and all-Neumann thermal configurations require appropriate reference constraints or nullspace treatment. Do not diagnose such modeling problems as GPU solver failures.

Native Xe2 FP64 removes one obstacle but not the limited FP64 rate. Conversely, a memory-bound operation can be less sensitive to the dense arithmetic ratio than DGEMM. Only full-solve timing settles the trade-off. [30]

If thermal/DC values only annotate a completed board, a tolerance-based numerical contract may suffice. If they change placement or routing decisions, a residual tolerance alone does not ensure identical boards. Use a prescribed canonical numerical decision path or rigorously certified bounds around discrete decisions.

**Choice:** prototype the solver independently of routing, measure setup plus convergence, and keep direct CPU solving as a reference/fallback where appropriate. Do not make GPU FP64 emulation the foundation of the design.

## 10. Placement and NPU Prediction Must Respect Canonical Decisions

### Analytical placement: split exact accounting from floating optimization

Integer bounding boxes, HPWL-style accounting, bin counts, overlap scores, and discrete conflict costs are promising authoritative GPU work. Use bounded integer accumulation and canonical ordering. Floating analytical gradients, smooth wirelength approximations, and FFT-based field solves are different: their reduction and rounding differences can alter annealing or optimization trajectories.

oneMKL supplies DFT functionality, but its numerical-reproducibility documentation does not promise universal cross-vendor bit identity for this pipeline. The 2026 notes also document DFT restrictions and known issues, including restrictions involving negative strides/distances. [9][49]

For a repeated density-gradient pipeline, keep grid data resident, batch transforms, and test command-graph replay. Treat any floating result as advisory unless the authoritative optimizer has an independently specified reproducible numerical contract. Merely moving the final acceptance test to the CPU does not make a floating proposal sequence canonical.

For annealing, index random values by immutable move identifiers rather than thread execution order. Evaluate move batches against a frozen state, select nonconflicting moves with deterministic priorities, and apply them in a canonical order. This also makes oneDPL key sorting and segmented operations useful without depending on an accidental scheduling order.

### OpenVINO and the NPU: useful for learned models, not general kernels

OpenVINO's NPU plugin targets neural inference on Core Ultra NPUs and requires a separate NPU driver on Windows or Linux. It is not a general-purpose route to execute your A*, geometry, or sparse solver kernels. The documented flow includes `compile_model(model, "NPU")`. [7]

The documentation describes FP16 and quantized/INT8-related model support, along with restrictions that depend on compiler, driver, model, and NPU generation. It also documents bounded experimental dynamic-shape support for certain newer NPU configurations, rather than unrestricted model support. [7]

### Case study: heterogeneous inference is not heterogeneous autorouting

OpenVINO HETERO partitions a neural model into subgraphs for supported inference devices. Its documentation describes affinity and topology constraints; it is not a scheduler for arbitrary C++ routing stages. Consequently, an integrated GPU plus NPU plus discrete GPU system does not automatically become a unified autorouting accelerator through HETERO. [6]

Reasonable learned-model candidates include congestion prediction, likely repair difficulty, candidate prefetching, or estimating which regions merit early analysis. Under your hard rule, the prediction must not silently eliminate candidates or select a different legal board. It may prioritize speculative work while the canonical decision process remains independent of completion order.

I could not confirm bit-identical inference across OpenVINO CPU, GPU, and NPU plugins. INT8 quantization alone is not sufficient evidence of that property. Also, OpenVINO documents compatibility restrictions for precompiled NPU blobs, so model deployment must be versioned rather than assuming indefinite blob portability. [7]

**Choice:** start with GPU acceleration of exact placement accounting. Introduce FFT gradients or learned predictors only where their effect on authoritative decisions is explicitly controlled. The NPU is an optional predictor engine, not a required dependency for core routing.

## 11. Five Ranked Experiments With Explicitly Estimated Crossovers

**No batch size below is an observed crossover for your current code.** The ranges are engineering hypotheses to guide a sweep. The actual answer may be "never wins" on a particular iGPU, CPU, board family, or driver.

Measure end-to-end time against a tuned whole-CPU baseline, including packing, allocation amortization, transfers or migration, submission, CPU refinement, canonical selection, and commits. Report isolated-GPU and concurrent-CPU results separately.

| Rank and experiment | Intel-specific implementation | Batch sweep and estimated region worth testing | Pass criterion, chosen for this project | Main risk |
|---|---|---|---|---|
| **1. Batched independent grid searches** | SYCL/Level Zero; compare ordinary kernels with ESIMD neighbor evaluation and command-graph replay | Sweep **1, 8, 32, 64, 128, 256, 512, 1,024, and 5,900 windows**, grouped by size. Planning hypothesis: useful crossover may lie around **128-1,024 windows**, not one window | At least **1.5x** full-wave speedup over the tuned CPU, identical canonical paths/board hashes, and bounded dispatch epochs | Expansion inflation, divergence, scratch-memory footprint, and predecessor races |
| **2. Embree clearance-candidate pipeline** | Embree 4.5 SYCL, custom geometry where appropriate, hardware RT; compare static and changing RTAS | Sweep **1,000 to 1 million queries per build/update**. Planning hypothesis: strongest chance around **100,000-1 million** amortized queries | At least **2x** full candidate-plus-exact-check pipeline speedup; unchanged exact answers; conservative coverage argument plus adversarial tests | Floating false negatives, query mismatch, callback overhead, rebuild cost |
| **3. Integrated-GPU zero-copy copper pipeline** | Compare host/shared/device USM; controlled OpenCL no-copy buffer variant; integer ESIMD/SYCL raster, scans, components | Sweep active cells and repeated passes. Planning hypothesis: **0.5-4 million active cells** for iGPU trials; larger batches for dGPU comparison | At least **1.5x** complete fill/audit-stage improvement with the CPU workload active and identical canonical masks/components | Shared bandwidth/power contention, page behavior, and topology errors |
| **4. Native-FP64 Xe2 sparse solve** | B580 or Pro B60; Ginkgo DPC++, oneMKL sparse primitives, matrix-free comparison; FP32 mixed precision versus FP64 | Test **1, 5, 10, and 50 million unknowns**, subject to capacity. Planning hypothesis: dGPU benefit may begin around **1-5 million**; iGPU crossover remains especially uncertain | At least **1.5x** full solve including setup and residual checks, required convergence, and unchanged board decisions | Preconditioning dominates; FP64 throughput; workspace/memory limits |
| **5. Placement/conflict pipeline with hybrid CPU partner** | oneDPL scans/key sorts, integer SYCL scoring, graph replay, oneTBB P/E scheduling; optional iGPU+dGPU split | Sweep **50,000-250,000 move scores** and repeated passes; test helper-thread placement and ordinary versus graph submission | At least **1.25x** complete placement-iteration speedup and identical accepted moves/board hashes | Small launch savings overwhelmed by CPU interference or noncanonical floating gradients |

These targets are acceptance criteria, not published performance claims. The APIs themselves are grounded in Intel/oneAPI documentation: ESIMD and graph support, Embree device features, USM allocation semantics, Ginkgo DPC++, and oneDPL segmented/sorting operations. [34][54][15][22][39]

For each experiment, retain these controls:

- The same board corpus and algorithmic work accounting: expansions, relaxations, candidates, iterations, and bytes processed.
- Multiple window-size and difficulty classes rather than only an aggregate average.
- CPU-only, GPU-only, and concurrent CPU/GPU operation.
- Cold setup, warm steady state, and rebuild/migration-heavy cases.
- Every supported thread count and GPU fallback path in the board-hash test.

For experiment 2, "no misses in testing" is not enough to authorize candidate rejection without a conservative argument. For experiments 4 and 5, tolerance agreement is not enough if numerical differences can change routing or move selection.

**Decision rule:** ship only the device/workload combinations that pass the whole-pipeline criterion. A permanently CPU-only single-net endgame is a successful outcome if batching accelerates the throughput stages.

## 12. Synthesis

Intel offers several genuinely differentiated opportunities, but they operate at different layers of the system.

| Strategy | Mechanism | Best scope and amortization | Main trade-off | Determinism burden |
|---|---|---|---|---|
| **Discrete Arc integer compute** | Many independent windows, tiled memory access, ESIMD specialization, replayed command sequences | Large route waves, graph scoring, resident masks | Setup/transfer costs and irregular-search inefficiency | Specify arithmetic and canonical search/commit semantics |
| **Integrated Intel GPU** | Shared physical memory and no-copy data paths where supported | Repeated density, raster, scan, and graph passes over CPU-adjacent data | Competes with CPU for memory and power; zero-copy does not establish a speedup | Same integer contract plus explicit ownership/synchronization |
| **Arc RT hardware through Embree/Vulkan/DXR** | Acceleration-structure traversal and procedural candidate processing | Large geometry-query batches with reusable scene data | Floating traversal, limited query forms, rebuild cost | Prove conservative candidate coverage and retain exact CPU geometry |
| **Xe2 native-FP64 math** | Native double arithmetic plus sparse-library building blocks | Large, convergent iterative solves with suitable preconditioning | Modest FP64 rate and substantial workspace requirements | Canonical consumption of numerical results; tolerance alone may not suffice |
| **OpenVINO/NPU prediction** | Specialized neural inference | Repeated learned predictions with suitable supported models | Model/driver restrictions and uncertain end-to-end value | Advice must not change authoritative candidate selection without independent justification |
| **Hybrid CPU plus oneTBB** | Latency-sensitive P-core work and throughput-oriented parallel CPU execution | Exact geometry, single-window/endgame work, commits, fallback | Scheduling and resource contention with GPU submission | Deterministic partitions, reductions, and commit order |

The documented foundations differ: ESIMD is Intel-specific vector programming; USM describes allocation/access behavior; RTAS and Embree provide geometric acceleration; Ginkgo supplies a SYCL iterative-solver route; OpenVINO's NPU plugin is an inference interface. None alone establishes a router-wide speedup. [34][22][15][12][39][7]

Three tensions should guide the implementation.

First, **zero-copy and maximum CPU throughput can conflict**. Avoiding a copy is valuable, but an iGPU can still slow the exact CPU work that determines overall completion time. Test the system under the intended simultaneous load, not only with the CPU idle.

Second, **native support and useful performance are different**. Xe2 FP64 is real, but the B60 paper's measured arithmetic asymmetry makes it essential to test the actual solver. Similarly, supported GPU user geometry does not provide the missing device-side point-query interface. [30][15]

Third, **faster advice can be architecturally unusable if it changes the answer**. This is the central constraint connecting learned predictors, floating gradients, approximate fields, and racing search proposals. The best Intel backend is therefore not the one that offloads the most stages. It is the one that accelerates the largest amount of provably equivalent work.

**Recommended implementation order:** canonical integer batched routing and scoring; static-geometry Embree candidates; iGPU copper/density passes; standalone sparse-solver evaluation; then placement graphs and learned prediction. Keep exact continuous verification, canonical commits, and latency-sensitive endgame searches on the CPU unless a measured, reproducible replacement wins.

## References

1. *oneMKL Usage*. https://www.intel.com/content/www/us/en/docs/oneapi/programming-guide/2025-1/onemkl-usage.html
2. *Intel® oneAPI DPC++ Library*. https://www.intel.com/content/www/us/en/developer/tools/oneapi/dpc-library.html
3. *Support Matrix — Intel Xe GPU Software documentation*. https://dgpu-docs.intel.com/overview/support-matrix.html
4. *System Requirements — OpenVINO™ documentation*. https://docs.openvino.ai/2026/about-openvino/release-notes-openvino/system-requirements.html
5. *Intel® Arc™ Graphics Developer Guide for Real-Time Ray Tracing in...*. https://www.intel.com/content/www/us/en/developer/articles/guide/real-time-ray-tracing-in-games.html
6. *Heterogeneous Execution — OpenVINO™ documentation*. https://docs.openvino.ai/2026/openvino-workflow/running-inference/inference-devices-and-modes/hetero-execution.html
7. *NPU Device — OpenVINO™ documentation*. https://docs.openvino.ai/2026/openvino-workflow/running-inference/inference-devices-and-modes/npu-device.html
8. *Intel® oneAPI Base Toolkit System Requirements 2025*. https://www.intel.com/content/www/us/en/developer/articles/system-requirements/oneapi-base-toolkit/2025.html
9. *Intel®oneAPI Math Kernel Library (oneMKL) Release Notes and System...*. https://www.intel.com/content/www/us/en/developer/articles/release-notes/onemkl/2026.html
10. *Overall Performance of Unified Shared Memory Types with Level Zero on Intel Integrated GPUs - Juan Fumero*. https://jfumero.dev/posts/2022/05/overall-performance-of-unified-shared-memory-level-zero
11. *GitHub - intel/compute-runtime: Intel® Graphics Compute Runtime for oneAPI Level Zero and OpenCL™ Driver · GitHub*. https://github.com/intel/compute-runtime
12. *Ray Tracing Acceleration Structure Extension — Level Zero Specification v1.21.26*. https://oneapi-src.github.io/level-zero-spec/level-zero/latest/core/EXT_RTAS.html
13. *Exploring the Benefits of OpenCL Shared Virtual Memory: A Comparative Analysis on Integrated and External GPUs*. http://www.scs-europe.net/dlib/2023/ecms2023acceptedpapers/0117_fdem_ecms2023_0012.pdf
14. *Game Dev Guide for 12th Gen Intel Core Processor Hybrid Architecture*. https://www.intel.com/content/www/us/en/developer/articles/guide/12th-gen-intel-core-processor-gamedev-guide.html
15. *Embree: High Performance Ray Tracing Kernels 4.5.0*. https://raw.githubusercontent.com/RenderKit/embree/7031f47fd6c3dc00c51870a9b096e43fa71cb6bb/readme.pdf
16. *Intel® Core™ Ultra Processors (Series 3) and Intel® Arc™ G3 Processors Datasheet, Volume 1 of 2*. https://cdrdv2-public.intel.com/872188/872188-002.pdf
17. *compute-runtime/opencl/doc/FAQ.md at master · intel/compute-runtime · GitHub*. https://github.com/intel/compute-runtime/blob/master/opencl/doc/FAQ.md
18. *Intel® oneMKL PARDISO - Parallel Direct Sparse Solver Interface*. https://www.intel.com/content/www/us/en/docs/onemkl/developer-reference-fortran/2026-0/onemkl-pardiso-parallel-direct-sparse-solver-iface.html
19. *Testing and Debugging TDR During Driver Development - Windows drivers | Microsoft Learn*. https://learn.microsoft.com/en-us/windows-hardware/drivers/display/tdr-registry-keys
20. *WDDM Support for Timeout Detection and Recovery (TDR) - Windows drivers | Microsoft Learn*. https://learn.microsoft.com/EN-US/WINDOWS-HARDWARE/DRIVERS/display/timeout-detection-and-recovery
21. *compute-runtime/programmers-guide/SHARED_SYSTEM_USM.md at master · intel/compute-runtime · GitHub*. https://github.com/intel/compute-runtime/blob/master/programmers-guide/SHARED_SYSTEM_USM.md
22. *Unified Shared Memory Allocations*. https://www.intel.com/content/www/us/en/docs/oneapi/optimization-guide-gpu/2025-2/unified-shared-memory-allocations.html
23. *CPU-GPU co-execution through the exploitation of hybrid technologies via SYCL | The Journal of Supercomputing | Springer Nature Link*. https://link.springer.com/article/10.1007/s11227-025-06963-y
24. *Intel® oneMKL PARDISO 2026 Performance Breakthrough*. https://www.intel.com/content/www/us/en/developer/articles/technical/pardiso-2026-performance-breakthrough.html
25. *Exploring data flow design and vectorization with oneAPI for streaming applications on CPU+GPU | The Journal of Supercomputing | Springer Nature Link*. https://link.springer.com/article/10.1007/s11227-024-06891-3
26. *Ray Traversal :: Vulkan Documentation Project*. https://github.khronos.org/Vulkan-Site/spec/latest/chapters/raytraversal.html
27. *Intel® Arc™ A-series Graphics Gaming API Guide*. https://www.intel.com/content/www/us/en/developer/articles/guide/arc-a-series-gaming-api-developer-optimization.html
28. *Move Heterogeneous Workload from CUDA Math Library Calls to oneMKL*. https://www.intel.com/content/www/us/en/developer/articles/technical/how-to-move-from-cuda-math-library-calls-to-onemkl.html
29. *Solved: Double precison on ARC GPU? - Intel Community*. https://community.intel.com/t5/Intel-Fortran-Compiler/Double-precison-on-ARC-GPU/td-p/1450217
30. *Emulating DGEMM and ZGEMM with INT8 Matrix Engines on Intel Arc GPUs:Ozaki Scheme II on the Xe2 Architecture*. https://arxiv.org/html/2610.26945v1
31. *Comparing the Performance of Heterogeneous Conjugate Gradient and Cholesky Solvers on Various Hardware Using SYCL*. https://www.iwocl.org/wp-content/uploads/IWOCL-2026-Thuering-Comparing_performance.x40215.pdf
32. *Core Type Selector for Task Arena Constraints — oneTBB 2023.3.0 documentation*. https://uxlfoundation.github.io/oneTBB/main/reference/source/task_scheduler/task_arena/core_type_selector.html
33. *Analyzing the Performance Portability of SYCL across CPUs, GPUs, and Hybrid Systems with SW Sequence Alignment*. https://arxiv.org/html/2412.08308v3
34. *intel/llvm/sycl/doc/extensions/supported/sycl_ext_intel_esimd/sycl_ext_intel_esimd.md*. https://github.com/intel/llvm/blob/sycl/sycl/doc/extensions/supported/sycl_ext_intel_esimd/sycl_ext_intel_esimd.md
35. *Mem - Extensions — Level Zero Specification v1.22.20*. https://oneapi-src.github.io/level-zero-spec/level-zero/latest/core/api/extensions/mem.html
36. *Accelerate Offload of Many Kernels with SYCL Graph*. https://www.intel.com/content/www/us/en/developer/articles/technical/accelerate-offload-many-kernels-sycl-graph.html
37. *Device — Level Zero Specification v1.22.20*. https://oneapi-src.github.io/level-zero-spec/level-zero/latest/core/api/apis/device.html
38. *Ginkgo and oneAPI Accelerate Numerical Simulations on Intel® GPUs*. https://www.intel.com/content/www/us/en/developer/articles/technical/ginkgo-and-oneapi-accelerate-numerical-simulations.html
39. *DPC++ executor — Ginkgo*. https://gko-project.org/user-guide/concepts/executors/dpcpp.html
40. *Untitled*. https://annals-csis.org/Volume_32/drp/pdf/132.pdf
41. *task_arena — oneTBB 2023.3.0 documentation*. https://uxlfoundation.github.io/oneTBB/main/reference/source/task_scheduler/task_arena/task_arena_cls.html
42. *Intel® Xe GPU Architecture*. https://www.intel.com/content/www/us/en/docs/oneapi/optimization-guide-gpu/2025-2/intel-xe-gpu-architecture.html
43. *RTAS Builder - Extensions — Level Zero Specification v1.21.26*. https://oneapi-src.github.io/level-zero-spec/level-zero/latest/core/api/extensions/rtas_builder.html
44. *Metric Tracer Experimental Extension — Level Zero Specification v1.21.26*. https://oneapi-src.github.io/level-zero-spec/level-zero/latest/tools/EXT_Exp_MetricTracer.html
45. *Experience Deploying Graph Applications on GPUs with SYCL*. https://www.osti.gov/servlets/purl/2000370
46. *Atomic Operations*. https://www.intel.com/content/www/us/en/docs/oneapi/optimization-guide-gpu/2024-1/atomic-datatypes.html
47. *Installation Guides — Intel Xe GPU Software documentation*. https://dgpu-docs.intel.com/driver/client/overview.html
48. *Atomics :: Vulkan Documentation Project*. https://docs.vulkan.org/guide/latest/atomics.html
49. *Numerical Reproducibility*. https://www.intel.com/content/www/us/en/docs/onemkl/developer-reference-dpcpp/2025-1/numerical-reproducibility.html
50. *Intel Xe2 Brings Native 64-bit Integer Arithmetic*. https://www.phoronix.com/news/Intel-Xe2-Native-64-bit-Int
51. *Conservative Rasterization :: Vulkan Documentation Project*. https://docs.vulkan.org/samples/latest/samples/extensions/conservative_rasterization/README.html
52. *Getting the Most from OpenCL™ 1.2: How to Increase Performance by...*. https://www.intel.com/content/www/us/en/developer/articles/training/getting-the-most-from-opencl-12-how-to-increase-performance-by-minimizing-buffer-copies-on-intel-processor-graphics.html
53. *Intel® Arc™ Pro Graphics - Windows**. https://www.intel.com/content/www/us/en/download/741626/intel-arc-pro-graphics-windows.html
54. *intel/llvm/sycl/doc/design/CommandGraph.md*. https://github.com/intel/llvm/blob/sycl/sycl/doc/design/CommandGraph.md
55. *Intel® oneAPI DPC++/C++ Compiler Release Notes*. https://www.intel.com/content/www/us/en/developer/articles/release-notes/oneapi-dpcpp/2026.html
56. *Additional Algorithms — oneDPL Documentation 2022.9.0 documentation*. https://uxlfoundation.github.io/oneDPL/parallel_api/additional_algorithms.html
57. *GitHub - Oaklight/openvino-meteor-lake-ai-inference: AI inference benchmarks on Intel Meteor Lake (Core Ultra 7 155H) iGPU — OpenVINO embeddings, OpenVINO GenAI LLM, and llama.cpp SYCL · GitHub*. https://github.com/Oaklight/openvino-meteor-lake-ai-inference
58. *Parallel Algorithms — oneDPL Documentation 2022.13.0 documentation*. https://uxlfoundation.github.io/oneDPL/specification/parallel_api/algorithms.html
59. *Rasterization :: Vulkan Documentation Project*. https://github.khronos.org/Vulkan-Site/spec/latest/chapters/primsrast.html
60. *cl_intel_unified_shared_memory*. https://registry.khronos.org/OpenCL/extensions/intel/cl_intel_unified_shared_memory.html
61. *Verification Required*. https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/29148
