# GPU acceleration that uses the best features of each vendor

22 December 2026. Research against HyperRoute `84e38ae1`.

Five Parallel CLI `ultra` reports supplied the vendor facts and the papers:
[Apple Metal](research/parallel-deep-research-2026-12-22-gpu/REPORT-01-apple-metal.md),
[AMD Radeon](research/parallel-deep-research-2026-12-22-gpu/REPORT-02-amd-radeon.md),
[NVIDIA CUDA](research/parallel-deep-research-2026-12-22-gpu/REPORT-03-nvidia-cuda.md),
[Intel GPUs](research/parallel-deep-research-2026-12-22-gpu/REPORT-04-intel-gpu.md) and
[new workloads and backend selection](research/parallel-deep-research-2026-12-22-gpu/REPORT-05-novel-workloads-and-dispatch.md).
The reports are kept as received. They are not verified, apart from the checks in [section 11](#11-what-was-checked-and-what-was-not).
This page also gives counts from the current router on two large boards. It gives no speed measurement.
No GPU kernel was written for this page. Each proposal is a hypothesis with a stop rule.

## 1. Decisions from Lee (2026-12-22)

1. **The item 19 GPU no-go is withdrawn.** The router changed much after 28 November 2026.
   Measure each GPU method again on the current router before you accept or reject it.
2. **HyperRoute must use the best features of the hardware on which it runs.**
   It must not use only the features that all vendors share.
   The vendors are Apple (Metal), AMD Radeon (Vulkan and HIP), NVIDIA (CUDA) and Intel.

Lee read this page and gave four more answers on the same day:

3. **The search contract test is approved** ([section 5](#5-the-backend-can-change-the-time-but-not-the-board)). The routes and the baselines change one time.
4. **The steps of [section 9](#9-proposed-steps) are in the plan** as items 206 to 216, and the new text of item 202 is accepted.
5. **A GPU placement can be different on different devices.** Item 217 is the placement trial.
6. **The hosts for NVIDIA and Intel are not yet named.** [Section 12](#12-hosts-for-nvidia-intel-and-apple) gives what each possible host can show.

7. **The host for the speed of Metal is Lee's MacBook Pro M5 Max.** [Section 13](#13-first-metal-speed-run-on-the-macbook-pro-m5-max) gives the first run.

Decisions 44 to 47 of [PLAN.md](PLAN.md#3-decisions-for-lee) record answers 1, 2, 3 and 5. Decision 48 records answer 7.

## 2. Summary

- **The board must not change with the backend.** Each backend can use different features and different algorithms.
  All backends must give the same bytes as the CPU. [Section 5](#5-the-backend-can-change-the-time-but-not-the-board) gives four result classes that make this possible.
- **One device, one best variant.** A probe reads the capabilities of the device. Each workload has more than one variant.
  The router selects the variant by capability and by measured speed. The selection cannot change the result.
  [Section 6](#6-use-the-best-features-of-each-device) gives the table for the four vendors.
- **Waves are wide now.** A wave holds 38 to 481 nets on two large boards. The old record gave 1.00 to 1.82 nets in a batch.
- **But one worker sets the time of a pass.** One worker is busy for 81% to 100% of most negotiation phases. The other workers wait.
  More parallel searches do not help such a pass. A faster long search helps it.
- **The item 19 record already tested wave search on a GPU.** It lost to 24 CPU threads on `video`. The three causes are known.
  A new test must remove a cause. It must not repeat the old design.
- **Three targets are large and were not tested by item 19.** `--explain-unrouted` took 277.8 s of 631.0 s on one 12-layer board. It runs 1,099 searches in sequence.
  The static build took 34.4 s of 169.3 s on a second 12-layer board.
  The class occupancy cache missed 539 million times in one run of `polarfire-som`.
- **The first steps need no GPU.** They are a census on StudyPC, a search contract and two bound tests on the CPU.
  The contract makes the result of a search independent of the order of expansion.
  [Section 9](#9-proposed-steps) gives twelve steps with stop rules. They are plan items 206 to 216 and item 202.
- **No NVIDIA host and no Intel GPU host is named.** Lee has an Intel Arc B580. A cloud machine can check a CUDA module, but it cannot give a speed record.
  [Section 12](#12-hosts-for-nvidia-intel-and-apple) gives the details.

## 3. What the item 19 record still shows

The decision is withdrawn. The measurements in [GPU_SPIKE.md](GPU_SPIKE.md) stay true for the router and the boards of 28 November 2026.
They show what a new design must change.

| Test of November 2026 on `video` (4 layers, StudyPC) | Result | Cause in the record | What a new test must change |
|---|---|---|---|
| Exact A* on one GPU lane | About 300 times slower than one CPU core | The heap order allows 4.07 parallel expansions at most | The result of a search must not depend on the order of expansion ([section 5](#5-the-backend-can-change-the-time-but-not-the-board)) |
| Wavefront A* for a wave of 60 to 130 nets, GPU only | Negotiation 73.97 s against 15.43 s to 17.68 s for 24 CPU threads | 2.3 to 2.7 times more expansions for each connection. 55 to 63 of 64 compute units wait for one slow search | Put searches of equal size together. Give the long searches a different method |
| Sweeps (GAMER method), GPU only | 98.64 s to 109.72 s against 34.35 s. Byte-identical | A sweep updates about 10 times more cells than A* | Use a sweep only where each cell of the result is used, or where many searches use one result |
| 24 CPU threads with the GPU | 43.03 s against 34.35 s. Not deterministic with an expansion limit | A limit that counts expansions depends on the device | Use limits on cost, not on the number of expansions |
| Perfect congestion history at the start (bound test) | 1.07 times at most | Work moves to the endgame and to second chance | Do not build a predictor of congestion for speed |
| 160 windows in one submission | 43.4 times faster (991.0 ms to 22.8 ms) | The device is fast when it has much independent work | Submit a full wave in one batch |

The record also gives a cost of 0.5 s to 0.7 s to keep the board state in the memory of a discrete card.
A device with unified memory does not have this cost.

## 4. Counts from the current router

The counts come from [bench/sweeps/2026-12-22_gpu-wave-census/](../bench/sweeps/2026-12-22_gpu-wave-census/README.md).
The runs were made on a Mac that was in use, with 14 threads and a limit of 90 s. They are counts, not a speed record.

| Board | Phase | Share of run | Waves | Mean nets per wave | Searches | Worker use | Busiest worker |
|---|---|---:|---:|---:|---:|---:|---:|
| `polarfire-som` (14 layers, 15.05 M cells) | negotiation, pass 1 | 14.2% | 1 | 481.0 | 2,604 | 0.33 | 1.00 |
| | negotiation, passes 2 to 7 | 21.5% | 24 | 90.4 | 14,221 | 0.82 | 0.89 |
| | negotiation, passes 8 to 17 | 31.5% | 39 | 47.0 | 19,796 | 0.54 | 0.81 |
| | second chance | 26.6% | 11 | 13.5 | 2,360 | 0.31 | 0.48 |
| `lpddr4-test-board` (8 layers, 25.80 M cells) | negotiation, passes 1 to 6 | 20.3% | 21 | 52.0 | 11,246 | 0.39 | 0.96 |
| | negotiation, passes 7 to 20 | 36.0% | 92 | 2.4 | 16,732 | 0.10 | 0.91 |
| | layer-change reroute | 19.1% | 83 | 52.2 | 3,038 | 0.39 | 0.44 |
| | second chance | 13.0% | 5 | 3.2 | 187 | 0.09 | 0.96 |

"Worker use" is the busy time of all workers, divided by 14 times the phase time.
"Busiest worker" is the busy time of the worker with the most work, as a share of the phase time.

What the counts show:

1. **Cause 3 of the old record is gone.** A wave is a set of searches on one frozen state of the board. It holds tens to hundreds of nets.
2. **A different limit is there.** In pass 1 of `polarfire-som`, one worker is busy for 13.37 s of 13.40 s. The mean use of the 14 workers is 0.33.
   The cause is not measured. It can be one long search, one net with many connections, or serial work between waves.
3. **Some passes use all workers.** Passes 2 to 7 of `polarfire-som` have a worker use of 0.82. More throughput can help only these passes.
4. **Search is almost all of the time.** Search phases take more than 90% of the two runs. The static build takes 0.7% and 1.5%.
5. **A search is large.** The mean is 41,452 expansions for each negotiation search on `polarfire-som` and 8,585 on `lpddr4-test-board`.
6. **One cache misses often.** `polarfire-som` made 1,594 million class occupancy lookups, and 539 million of them missed.

The [record of 21 December 2026](../bench/history/lee-boards/0001_2026-12-21_mps-private-boards_d02ed31.json) for Lee's 12-layer boards adds two facts (StudyPC, 4 threads, PC in use):

- The controller board took 631.0 s. The `explain` phase took 277.8 s of that. It made 1,099 searches and 979 million expansions.
  `explain_unrouted_nets()` in `src/router.cpp` examines the nets in sequence.
- The cell board took 169.3 s. The static build took 34.4 s of that. Repair took 40.8 s and second chance took 30.5 s.

## 5. The backend can change the time, but not the board

HyperRoute gives byte-identical output on all platforms and with all thread counts. A GPU backend must keep this rule.
The vendors have different arithmetic, different atomics and different traversal hardware. Thus the same source on all devices is not the answer.
The answer is to give each GPU result one of four classes. The class says what the result can do.

| Class | What the device returns | What the CPU does | A device error becomes |
|---|---|---|---|
| **A. Exact** | Integers that are bit-identical to the CPU reference | Uses them directly. A test compares the two on each device | A test failure |
| **B. Filter** | A set that contains each true answer. It can contain false answers | Runs the exact test on each member of the set | A test failure, if the set misses a true answer |
| **C. Advice** | An order, a bound or a candidate | Makes the decision with its own exact rule. The result is the same with and without the advice | More CPU work, not a different board |
| **D. Analysis** | Numbers for a report, with a stated tolerance | Writes them to the report. They do not go into the board file | A report that is out of tolerance |

Floating-point results from a GPU are in class B, C or D only. Hardware ray traversal is in class B, because its results are in single precision.

### The search contract

A legal route is not sufficient. Two legal routes give two different boards. A check by `verify_routes()` cannot show which one the CPU finds.
The old record shows the problem: exact A* gives its result by the order of its heap, and a GPU cannot keep that order.

The proposal is a **search contract**. The result of a search is defined by the problem, not by the order of expansion:

- The result is the path of minimum cost. Costs are integers.
- If two paths have the same cost, one fixed rule selects the path. An example is the smallest sequence of cell indexes from the target.
- A search stops at a cost limit. It does not stop at a number of expansions.

With this contract, a parallel search and a serial search give the same path. A heuristic changes the work but not the path.
The contract changes the routes one time, so the baselines change one time. Lee approved this test on 22 December 2026 (decision 46).
Step GV1 in [section 9](#9-proposed-steps) is plan item 207. It tested the contract on 23 December 2026.
The contract routed fewer connections than `main` on the 29 boards, so the item is closed ([record](../bench/sweeps/2026-12-23_item207-search-contract/README.md)).

## 6. Use the best features of each device

### Capability tiers

1. **Probe.** Each module reads the capabilities of its device at start. [profile.hpp](../experiments/native_gpu/profile.hpp) has the start of this probe.
2. **Flags.** The probe sets flags: unified memory, largest buffer, hardware ray traversal, 64-bit integers, 64-bit atomics, native 64-bit floating point, conservative rasterisation, watchdog limit.
3. **Variants.** Each workload has more than one variant. For example, the geometry filter has a hardware BVH variant, a software BVH variant and a grid variant.
4. **Selection.** A variant is permitted if the flags allow it and its result class is proved on that device. Among the permitted variants, the router uses the fastest on a short calibration.
   Selection changes the time only. All variants of one workload give the same result to the router.
5. **Fallback.** If a variant fails at run time, the router uses the CPU for that call and gives the same result.
6. **Provenance.** `--report` records the device, the driver, the flags and the variant for each workload.

The probe on the Apple M5 Max returned these values ([metal_probe.txt](../bench/sweeps/2026-12-22_gpu-wave-census/metal_probe.txt)):
unified memory, one buffer up to 80.64 GiB and a working set of 107.52 GiB.
It also returned 1,024 threads in a thread group, ray tracing, function pointers, raster order groups and Metal 4.
One buffer holds about 90 copies of the search state of the largest board in the corpus (58.8 M cells, 16 bytes for each cell). A card with 16 GB holds fewer than 20.

### Best variant for each vendor

The marks are: **(checked)** = read in a primary source for this page, **(report)** = from a report and not checked.

| Workload | Apple Metal | AMD Radeon (HIP and Vulkan) | NVIDIA (CUDA) | Intel | CPU reference |
|---|---|---|---|---|---|
| Board state | The router and the GPU use the same pages. `makeBuffer(bytesNoCopy:)` needs page-aligned memory (report) | State stays in VRAM. `hipHostRegister` pins host memory (report). 16 GB is the limit | State stays in VRAM. CUDA Graphs keep a fixed launch sequence (report) | Integrated: shared USM without a copy. Discrete Arc: device USM (report) | The arrays of the router |
| Integer kernels for search and tables | Metal compute. `ulong` is 64-bit; there is no `double` (checked). Atomic functions are given for 32-bit types (checked) | HIP with rocPRIM for sort and scan (report). `shaderInt64` and 64-bit atomics in Vulkan (report) | CUDA with CUB. The determinism of CUB has limits (report) | SYCL with oneDPL (report) | Serial integer code |
| Geometry filter (class B) | Intersection queries in compute kernels, bounding-box primitives, curves, refit (checked). Hardware traversal from M3 (report) | HIP RT with custom primitives; hardware traversal on RDNA2 and later (checked). Or Vulkan `rayQuery` (report) | OptiX custom primitives; the redistribution terms are not confirmed (report) | Embree with SYCL: user geometry, but no point query and no collision call on the device (report) | The exact test of `verify_routes()` |
| Raster and coverage | A compute kernel. Tile shaders and raster order groups are available (report). Conservative rasterisation is not confirmed | Vulkan conservative rasterisation with fragment shader interlock (report) | A fixed-point compute kernel | A compute kernel | The stamp code of the router |
| Sparse solve (class D) | No `double` on the GPU. Inner iterations in single precision on Metal; the CPU calculates the residual in double precision. Accelerate Sparse on the CPU (report) | rocSPARSE and rocALUTION in double precision (report) | cuDSS for symmetric positive definite matrices, with a hybrid memory mode (checked). AmgX (report) | Xe2: native `double`, about 16 times slower than `float` (report). Arc A-series: no native `double` (report) | The CG and multigrid code in `src/thermal_dc.cpp` |
| Long kernels | No stated time limit (report) | Windows stops a kernel after 2 s by default (report). Divide the work | The same Windows limit applies | The same Windows limit applies (report) | No limit |
| Learned advice (class C) | Metal 4 machine-learning encoder on the GPU timeline (checked). Core ML and the Neural Engine (report) | Not examined | Not examined | OpenVINO on the NPU, for inference only (report) | None |

Three features have no equal on the other vendors:

- **Apple: one memory for the CPU and the GPU.** A kernel can write a table into the memory that the CPU search reads. There is no copy and no second state.
  A table can be much larger than the VRAM of a discrete card.
- **AMD on Windows: D3D12 work graphs.** A kernel can start more work on the device without the CPU. The report gives 1.64 times against `ExecuteIndirect` in an AMD demonstration.
  The Vulkan form (`VK_AMDX_shader_enqueue`) is provisional and is not for production (checked). This is an experiment only.
- **NVIDIA: libraries.** cuDSS, AmgX, cuGraph, cuOpt and OptiX are ready for sparse solves, graphs, linear programs and custom primitives (report).
  The other vendors need more of our own code for the same workload.

## 7. New uses, in order of fit

The order uses three questions. Is the target a large share of a run? Does the old record already show a loss? Can the result change the board?

### 7.1 Tables for a frozen wave (class A)

A wave has one frozen state of the board. Each search in the wave asks the same questions about that state.
The GPU can answer a question for all cells at one time, before the searches start. The CPU search then reads a table.

- **First target: class occupancy.** 539 million lookups missed the cache in one run of `polarfire-som`. A miss does the full calculation.
  A kernel can calculate the occupancy near each cell for each net class. This is an integer filter over the count array. Each cell of the table is used, so a sweep has no waste.
- **Difficulty.** A net subtracts its own copper in a wide-batch wave. The table must leave that correction to the CPU. Read `src/` before you write a kernel.
- **Best features.** Apple writes the table into shared pages. One wave of a 58.8 M-cell board needs 59 MB for each class at one byte for each cell.
  A discrete card must copy the table back, or keep only the tiles that the wave reads.
- **First test, without a GPU.** Give the CPU search a perfect table and count the time that the misses took. Stop if the bound is below 1.15 times on negotiation.

### 7.2 Exact distance tables as search guides (class C)

The static copper does not change between passes. One run of `polarfire-som` made 36,621 negotiation searches for 1,677 connections.
That is about 22 searches for each connection.
A table of the true cost to the target, with static copper only, is a lower bound for each of these searches.
A sweep on the GPU makes such a table. The old record says a sweep updates about 10 times more cells than A*. Here many searches use one sweep.

- **Result class.** With the search contract, a guide cannot change the path. Without the contract, a guide changes ties, and thus the board.
- **Best features.** Apple keeps the tables in shared pages; the working set is 107.52 GiB on the M5 Max. A 16 GB card must make coarse tables or tables for the long searches only.
- **First test, without a GPU.** Calculate perfect tables on the CPU, outside the timed work. Count the expansions. Stop if negotiation expansions do not fall by half.
  The router already has a backward heuristic on coarse squares. The test must compare against it.

### 7.3 The long search (class A with the contract)

One worker sets the time of most passes. If the cause is one long search, the answer is a parallel search inside one window.
The report gives 8.56 times (geometric mean) for a bucketed A* from the two ends against one CPU thread.
The authors used integer distances on an NVIDIA V100 (report).
The exact heap order of the old record prevents this. The search contract permits it.

- **First test, without a GPU.** Find the cause of the busiest worker (step GV0). If the cause is a net with many connections, divide that task on the CPU first.
  The router also has `--parallel-astar` on the CPU. Measure it on the large boards before GPU work.
- **Best features.** Apple: the state arrays stay in shared pages. AMD and NVIDIA: the state stays in VRAM, with rocPRIM or CUB for the frontier. Intel: SYCL with oneDPL.
- **Stop rule.** Stop if the kernel is not 3 times faster than one CPU thread on the 100 longest searches of a StudyPC run.

### 7.4 `--explain-unrouted` as one batch (class A or D)

The `explain` phase took 44% of the controller run: 1,099 searches, 891,000 expansions for each search, in sequence.
The board does not change in this phase. The searches are independent. The output goes to the report and not to the board.

- **First step is on the CPU.** Run the searches in the worker pool. The marks that `explain_net()` sets and restores must become private to a worker.
- **Then the GPU.** These searches are long and many. They are the same shape as the batch that ran 43.4 times faster in the old record.
  The result needs the search contract, because the report must be the same on each device.
- **Stop rule.** Stop the GPU part if the CPU pool already brings the phase below 10% of the run.

### 7.5 Static build and copper raster (class A)

The static build took 34.4 s on the 12-layer cell board. It took 0.64 s and 0.48 s on the two census boards. Find the cause first.
If the cause is the number of stamps, a raster kernel with integer coverage fits each vendor.

- **Best features.** AMD: Vulkan conservative rasterisation gives a filter (class B) for free; an integer compute kernel gives the exact cells.
  Apple: tile shaders keep a tile of the mask in fast memory. The exact cells still come from an integer kernel.
- The same kernel serves zone raster and island labels (`make_raster_grid`, `flood_fill_zone_raster` in `src/power_planes.cpp`).
- An exact Euclidean distance transform is a related table. The report gives up to 52 times for PR-EDT with pixel-exact results (report).
- **Stop rule.** Stop if the static build of the cell board does not fall by half with a bit-identical grid.

### 7.6 Pattern routes for pass 1 (class A)

Pass 1 routes each net on an empty board. Most connections need a simple path. FastGR reports 9.3 times for its pattern stage on a GPU (report).
The method for a fine grid: make prefix sums of blocked cells for each row and column of each layer. A segment is free if a difference of two sums is zero.
The kernel tests a fixed list of L and Z paths with via positions for each connection. It returns the path of minimum cost, with a fixed rule for ties.

- The result does not depend on the order of work. The CPU runs the same integer rule and gives the same bytes.
- Pass 1 is 14.2% of the `polarfire-som` run and 1.5% of the `lpddr4-test-board` run. The gain has a low limit.
- This is a new routing method. It changes routes, so it needs the same quality checks as any router change.
- **Stop rule.** Stop if pass 1 with patterns leaves more conflicts for pass 2 than the current pass 1.

### 7.7 More searches at one time in full passes (class A with the contract)

Passes 2 to 7 of `polarfire-som` use all 14 workers. A GPU can take the short searches of a wave while the CPU takes the long searches.
The old record tested this on `video` and lost by 8.68 s. Three things are different in this proposal:

- The contract removes the expansion limit that made the result different on each run.
- Searches of equal window size go into one launch. This reduces the wait for a slow search.
- On Apple, the wave state is not copied.

This use has the weakest evidence in this section. Do it after 7.1 to 7.3, and only on boards where step GV0 shows full passes.

### 7.8 Filters with hardware ray traversal (class B)

Each vendor has hardware for a bounding-volume hierarchy. A query returns the copper that can be near a segment. The exact CPU test then decides.
PDRC reports 51.2 times against an R-tree for PCB design rule checks (report). RT-DCD reports 0.07% missed pairs (report), so a proof of zero misses is necessary.

- **Do not use this for each edge in a search.** The Vulkan ray-query index of #133 made `video` 10.3% slower on 13 December 2026.
- **Use it for a batch.** Candidates are the final check of all routes, the fabrication audits and the proof of class B for 7.5.
- No measurement shows that these checks are slow now. Step GV0 must show a share of 10% or more before this work starts.

### 7.9 Thermal and DC solves (class D)

The solver is a conjugate gradient method with multigrid on a sparse symmetric matrix. Each vendor has a different best method (see the table in section 6).
The output goes to a report with a tolerance. Thus single precision on the GPU with a double-precision residual on the CPU is permitted.
No measurement shows that the solve is slow now. The AMD report gives a memory model: 50 million unknowns with seven entries in a row need about 6.8 GB.

### 7.10 Placement (class of its own)

The papers give large speedups for placement on a GPU: DREAMPlace 35 to 43 times, Cypress up to 492 times for PCB placement (report).
The placer of HyperRoute changes the board. Floating-point results are different on each vendor. Thus a GPU placer gives a different board on each machine.
Two answers were possible: fixed-point kernels (class A), or a placement that is not byte-identical between devices.
Lee selected the second answer on 22 December 2026 (decision 47). Plan item 217 is the trial.
Three rules keep the effect small. The CPU placer stays the default and stays byte-identical.
One device with one driver and one input gives one placement. The route of one placement is byte-identical on all backends.

### 7.11 Uses with low priority

- **Conflict graphs, independent sets and BGA escape.** Items 83 and 84 already cover these on HIP.
- **Learned predictors on an NPU or the Neural Engine.** The bound test of the old record gave 1.07 times at most for perfect congestion history.
- **D3D12 work graphs on AMD.** They fit irregular expansion, but they have no ordered queue. Keep this as one experiment after 7.3.
- **Polygon Booleans on the GPU.** The report gives a gain only above about 53,000 edges. PCB polygons are much smaller.

## 8. Notes for each vendor

**Apple Metal** ([report](research/parallel-deep-research-2026-12-22-gpu/REPORT-01-apple-metal.md)).
The M5 Max is the one device here with a measured probe. The current `metal` module passes `hr_gpu_check` bit for bit.
Metal has no `double`, `long long` or `long double` (checked). The atomic functions are given for `atomic_int` and `atomic_uint` (checked).
The M5 Max also has a 64-bit atomic minimum and maximum for `atomic_ulong`, without a return value
([probe of 23 December 2026](../bench/sweeps/2026-12-23_item210-metal-m5-max/README.md#the-flags)).
The compiler of macOS 27.3 refuses a 64-bit atomic add and compare-exchange, although Apple's feature tables list the full set from family Apple9.
Thus a kernel that needs those two operations needs a different design on Apple today. `MPSRayIntersector` is deprecated (report); use the Metal ray tracing API.
The report found a study in which sparse matrix products on Metal gave little gain on the M1. Do not start with the sparse solve on Apple.

**AMD Radeon** ([report](research/parallel-deep-research-2026-12-22-gpu/REPORT-02-amd-radeon.md)).
StudyPC has the RX 9070 XT (`gfx1201`). ROCm 10.2.0 lists this card on Windows 11 25H2 (checked).
HIP is the path for integer kernels. Vulkan is the path for ray queries and conservative rasterisation. The two can share memory through `hipImportExternalMemory` (report).
HIP RT 3.0 supports custom primitives and runs with hardware traversal on RDNA2 and later (checked). It gives one API for the filter in HIP.
rocGRAPH and hipGRAPH are not ready for production (report).

**NVIDIA CUDA** ([report](research/parallel-deep-research-2026-12-22-gpu/REPORT-03-nvidia-cuda.md)).
No host is available. All statements are from the report, apart from cuDSS.
OptiX 9.1 needs driver R590 (report). The licence for redistribution of OptiX is not confirmed (report). Check it before a module is planned.
cuDSS is deterministic only on the same architecture (report). It is permitted for class D only.
LibRTS (MIT licence) and RayJoin show spatial queries on hardware traversal with speedups of 3 to 94 times (report). RTScan has a non-commercial licence (report).

**Intel** ([report](research/parallel-deep-research-2026-12-22-gpu/REPORT-04-intel-gpu.md)).
No host is available. All statements are from the report. The current experiment has a Level Zero module that was never run on hardware here.
The report recommends SYCL as the main path, with Level Zero below it. Integrated graphics share memory with the CPU, as Apple does.
The Arc A-series has no native `double`. Xe2 has it, but slowly. Thus the sparse solve needs a mixed-precision variant on Intel.
Embree 4.5.0 runs user geometry on a SYCL device, but point queries and collision calls stay on the CPU (report).

## 9. Proposed steps

Lee accepted the steps on 22 December 2026. They are plan items now. [PLAN.md](PLAN.md#4-the-items) has the full text of each item in Phase AC.
Pull request #401 used the numbers 206 to 305 and decision 44 before this. It must take new numbers.
Each stop rule is a proposal. Speed is measured on StudyPC, against the multi-thread CPU router, with KiCad 10.0.9 DRC.
The speed of a Metal variant is measured on Lee's MacBook Pro M5 Max, against the CPU router on that Mac (decision 48).

| Step | Work | Needs | Stop rule |
|---|---|---|---|
| **GV0**, item 206 | Census on StudyPC for the six large boards and Lee's four boards. Record the size of each wave, the expansions of each search, the cause of the busiest worker and the time of each check and solve | CPU only | None. It sets the order of the other steps |
| **GV1**, item 207 | Search contract on the CPU: minimum cost, fixed tie rule, cost limits. Prove `1t == Nt` and identical bytes on Windows, Linux and macOS | CPU only. Lee approved it (decision 46) | Stop if the router is more than 5% slower or routes fewer connections |
| **GV2**, item 208 | Two bound tests on the CPU: a perfect occupancy table (7.1) and perfect distance tables (7.2) | CPU only | 7.1: below 1.15 times on negotiation. 7.2: expansions do not fall by half |
| **GV3**, item 209 | Wave replay: write the frozen state and the searches of a wave to a file. Replay it on a kernel and compare with the CPU result | CPU only. Use the harness of item 185 where it fits | Stop if a replay does not give the bytes of the live run |
| **GV4**, item 210 | Capability probe, flags and provenance in `--report` for Metal and HIP | Mac and StudyPC | Stop if a variant can change a result |
| **GV5**, item 211 | `--explain-unrouted` in the worker pool, then as a GPU batch (7.4) | GV1 for the GPU part | Stop the GPU part if the phase is below 10% of the run |
| **GV6**, item 212 | Static build and zone raster with exact integers (7.5) | Mac and StudyPC | Stop if the phase does not fall by half, or one cell is different |
| **GV7**, item 213 | Wave tables on Metal with shared pages and on HIP with VRAM (7.1, 7.2) | GV2 passes | Stop below 1.25 times end to end on the large boards |
| **GV8**, item 214 | Parallel long search on Metal and HIP (7.3) | GV0 shows long searches. GV1 | Stop below 3 times against one CPU thread on the 100 longest searches |
| **GV9**, item 215 | Pattern routes for pass 1 (7.6) | GV1 | Stop if pass 2 starts with more conflicts |
| **GV10**, item 216 | Hardware BVH filter for batch checks (7.8) and solver tiers (7.9) | GV0 shows a share of 10% or more | Stop on one missed pair, or below 2 times on the phase |
| **GV11**, item 202 | CUDA with OptiX, and Intel with SYCL and Embree | A host from Lee for each vendor. A check of the OptiX licence | Stop if `hr_gpu_check` does not match the CPU on the device |
| Item 217 | Placement on a GPU with a result for each device (7.10) | Item 210. Decision 47 | Stop if the routing score is not better than the CPU placer in equal time |

Steps GV0 to GV3 are the gate. They cost little and they need no GPU. If GV1 fails, only classes B, C and D stay open, and 7.3, 7.4 on the GPU, 7.6 and 7.7 stop.

**Result, 23 December 2026.** GV1 failed: 6,734 of 7,523 connections with the better tie rule, against 6,745 on `main`.
Items 207, 214 and 215 and the GPU part of item 211 are closed. The method of 7.7 stops too.
Open them again only if a changed contract meets the four conditions of decision 50 in the [plan](PLAN.md). Before, the bar was 6,745 connections on the 29 boards.

## 10. Proposed text for item 202

Item 202 said: make one integer kernel and compile it for each vendor. This is the design that Lee rejected on 22 December 2026.
Lee accepted this replacement for its **Do** list on the same day. [Item 202](PLAN.md#202-apple-metal-nvidia-cuda-and-intel-gpu-backends-for-surviving-scoped-gpu-kernels) has the full text now.

- Keep one module for each vendor. Load it at run time. The default build needs no GPU SDK.
- Give each workload a result class (A, B, C or D). Write the class in the code and in the test.
- Write more than one variant of a workload where the vendors are different. Do not make the variants equal.
- Probe the device. Permit a variant only if its class is proved on that device. Select the fastest permitted variant.
- Record the device, the driver and the variant in `--report`.
- Require identical `.ses` bytes for the CPU and each module on each board of the corpus.
- Use the CPU when a module, a driver or a device is missing or fails.

The gate of item 202 also changed. It waited for the results of items 83 and 84 only. It now also waits for items 206 to 210.

## 11. What was checked and what was not

**Checked on this Mac (Apple M5 Max, macOS 27.3):**

- Build of `84e38ae1` with `-DKR_NATIVE_GPU=ON`. `hr_gpu_check metal` matched the CPU bit for bit in six batches.
- The Metal probe. The two census runs, one time each.
- The phase times of Lee's 12-layer boards, read from the record of 21 December 2026.

**Checked in primary sources on 2026-12-22** (list in [NOTES.md](research/parallel-deep-research-2026-12-22-gpu/NOTES.md)):
the Metal Shading Language specification (data types, atomics, intersection queries), Apple's pages for ray tracing and the Metal 4 machine-learning encoder,
the Vulkan reference page of `VK_AMDX_shader_enqueue`, the HIP RT page of GPUOpen, the ROCm 10.2.0 release notes and the cuDSS documentation.

**Not checked and not done:**

- No GPU kernel was written. StudyPC was not used.
- Speed was measured one time only, for the Metal price module of item 19 ([section 13](#13-first-metal-speed-run-on-the-macbook-pro-m5-max)).
- The census routes were not imported into KiCad. No DRC was run on them.
- The census ran with the price module of item 19 active. A build without `KR_NATIVE_GPU` was not compared on the census boards.
  It was compared on the 29 benchmark boards, and the sessions are the same (section 13).
- No NVIDIA host and no Intel GPU host was available.
- The speedups from papers, the licences and most citations in the reports were not checked. The hardware in those papers is not our hardware.
- The Intel statements about `double` and about Embree 4.5.0 were not confirmed. The pages did not load in a form that could be read.
- The effect of the search contract on speed is not known. Item 207 measured its effect on completion only ([record](../bench/sweeps/2026-12-23_item207-search-contract/README.md)).
- Each stop rule is a proposal. Lee sets the final values.

## 12. Hosts for NVIDIA, Intel and Apple

Lee answered on 22 December 2026 that the hosts are not yet named. This section gives what each possible host can show.
Decision 24 of the plan is the rule: each timing and each benchmark record is made on StudyPC.
A different machine can show what does not depend on the machine: identical output, counts, determinism and tests.

### Intel

Lee has an Intel Arc B580 and can install it in one of his machines. The report puts this card in the Xe2 family.
It says that Xe2 has native 64-bit floating point at about one sixteenth of the single-precision speed (report).

The best position for the card is StudyPC, beside the RX 9070 XT. There are three reasons:

- A result from StudyPC is a speed result. A result from a different machine is not.
- The Intel results and the AMD results then use the same CPU for the comparison with the CPU router.
- Item 202 needs a test of adapter selection with two GPUs. This configuration gives that test.

Not checked: that StudyPC has a free slot, sufficient power and sufficient space for a second card.
The B580 is a discrete card. It cannot test the shared-memory variant for integrated Intel graphics.

### NVIDIA

Lee has no NVIDIA card. Lee has access to a Google compute node through his Gemini subscription.
The Google AI plans include Google Cloud credits each month: USD 10, USD 40 or USD 100, as a function of the plan.
This was read in the Google Developer Program FAQ on 2026-12-22. This section assumes that the node is a Compute Engine machine paid with these credits.

**The node is sufficient for correctness, if it has an NVIDIA GPU and permits a build with `nvcc`.** It can run:

- `hr_gpu_check cuda`, bit for bit against the CPU.
- The class tests of item 210 and the wave replay of item 209.
- A comparison of the `.ses` bytes from the CPU and from the CUDA module.
- OptiX, if the GPU has ray tracing hardware and the driver is sufficiently new. The report says that OptiX 9.1 needs driver R590.

**The node is not sufficient for speed.** It cannot give:

- A speed record. A cloud machine has a shared CPU and a GPU for data centres, and decision 24 does not permit it.
- The comparison with the multi-thread CPU router that the kill rule of item 202 needs.
- The Windows watchdog limit, and adapter selection with two GPUs.

Thus the node can show that a CUDA module is correct. It cannot show that the module is worth its code.
A speed result for NVIDIA needs an NVIDIA card in StudyPC, or a machine that Lee names for speed.

Use only public boards on the node. Do not copy the private boards of item 5 to it.
Not checked: the GPU quota of the Cloud project, the GPU models that the credits permit and the price for each hour.

### Apple

StudyPC cannot run Metal. Lee has a MacBook Pro M5 Max and a Mac mini M4 Pro.
The Metal modules can be built and checked on these machines now.

Lee named the MacBook Pro M5 Max for the speed of Metal variants on 22 December 2026 (decision 48 of the plan).
A Metal variant is compared with the CPU router on that Mac, in the same interleaved run.
Seconds from the Mac and seconds from StudyPC are not compared.
The Mac mini M4 Pro stays a machine for correctness checks only.

## 13. First Metal speed run on the MacBook Pro M5 Max

The run of 22 December 2026 compared the CPU path with the Metal price module of item 19 on the current router.
[The record](../bench/sweeps/2026-12-22_metal-price-m5-max/README.md) has the table for each board, the conditions and the scripts.

**Result: the Metal price module gives no gain on the current router.**

- The run used the 29 benchmark boards, the default thread count, one warm-up pass and three interleaved rounds.
- All 29 boards have the same session and the same expansion count in the two arms.
- The sum of the 29 medians is 271.862 s for the CPU and 272.175 s for Metal.
- On 13 boards the ranges overlap. On 16 boards of less than 1.2 s, Metal is slower by 34 ms to 61 ms. No board is faster.
- The module used 4,499,920 prices in 5,109,117,001 expansions. Each used price was equal to the CPU value, bit for bit.
- `video` used 511,180 prices. The record of November used 37.0 to 38.1 million, with one worker and an older router.

This agrees with [section 3](#3-what-the-item-19-record-still-shows). The price of one cell is too small a unit of work for a GPU.
The module gives prices to the first worker only, and the current router has 18 workers on this Mac.
The run does not test the uses of [section 7](#7-new-uses-in-order-of-fit). No kernel exists for them.

The run also gives two facts for the next steps:

- **The Mac gives the same bytes as StudyPC.** All 29 session files have the same SHA-256 as the sessions of the item 94 record.
  A build without `KR_NATIVE_GPU` gives the same sessions as a build with it.
- **The CPU baseline of this Mac is 271.9 s for the 29 boards** with the default options. Compare a Metal variant only with a CPU time from this Mac.
