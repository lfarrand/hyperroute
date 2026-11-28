# GPU acceleration for HyperRoute: change the conflict problem, not the maze-search kernel

## Executive verdict

**There is no demonstrated, ready-to-port GPU algorithm in the examined literature that establishes a win over your measured 34.35 s, 24-thread CPU baseline on `video`, while preserving routing completion, deterministic output, and zero new KiCad 10 DRC violations.** The strongest published results generally concern a narrower subproblem, much larger VLSI instances, NVIDIA hardware, or substantially weaker CPU baselines.

Your experiments have already eliminated the obvious GPU strategies unusually thoroughly. In particular:

- More efficient GPU expansion is insufficient when it performs more expansions.
- More concurrent nets are insufficient when a few large searches determine wave completion.
- Dense, coalesced computation is insufficient when it replaces a sparse, strongly guided CPU search.
- Better initial congestion prices are insufficient when unresolved work merely migrates into sequential settlement.

**The remaining credible opportunity is to eliminate expensive routing decisions or replace sequential conflict settlement—not accelerate the same fine-grid decisions again.**

### Ranked investigation priorities

These rankings concern realistic engineering opportunities, not demonstrated HyperRoute speedups.

| Rank | Mechanism worth testing | Main target | Chance on today's corpus | Larger-board outlook |
|---|---|---|---|---|
| **1** | Bounded alternative-route pools plus joint conflict-set optimization/LNS; GPU evaluates many discrete repair choices | `endgame`; corpus-wide `repair` | Best remaining hypothesis, but CPU optimization may capture most of the benefit | Plausible when thousands of connections participate in simultaneous conflicts |
| **2** | Sparse geometric conflict joins feeding transactional, independent multi-net repairs | Geometry inside `endgame`/`repair`, **not final verification** | Conditional on finding several seconds of embedded geometric work | Plausible for large segment sets and substantial batches of independent queries |
| **3** | Sparse corridor/topological routing plus track/layer/escape assignment, replacing the fine-grid representation | Potentially `negotiate` and settlement together | High rewrite cost; no demonstrated current-board win | More credible for larger BGA/channel-routing workloads |
| **4** | GPU primal optimization of actual path/corridor allocations, followed by integral legalization | Replacement for part of negotiation and settlement | Low confidence; rounding can recreate the original bottleneck | Worth considering only for genuinely large sparse optimization models |
| **5** | Learned complete repair/ejection-chain proposals, accepted by the exact router | Avoiding repeated failed repair attempts | Research-grade; no evidence at your scale | No defensible crossover established |

**Do not fund another GPU fine-grid router first. Fund a one-day, zero-GPU-cost oracle for joint endgame/repair decisions.** If that oracle cannot save meaningful time at equal quality, a GPU implementation cannot rescue the idea.

---

## 1. What the measured baseline permits

All StudyPC measurements below are supplied by you. Calculations are derived from those measurements; they are not published GPU results. Phase counters are rounded, so their sums need not exactly match the measured total.

### Amdahl bounds

The following assumes unchanged completion and unchanged work outside the accelerated phase. Real replacements can shift work between phases, so these are bounds—not forecasts.

| Work accelerated | Current time | Fraction of relevant total | Total if that work were free | Maximum speedup | Total with a 4× acceleration of that work |
|---|---:|---:|---:|---:|---:|
| `video` negotiation | 15.43 s | 44.9% | 18.92 s | 1.82× | 22.78 s |
| `video` endgame | 11.97 s | 34.8% | 22.38 s | 1.53× | 25.37 s |
| `video` negotiation + endgame | 27.40 s | 79.8% | 6.95 s | 4.94× | 13.80 s |
| All-board repair | ≈51 s | 30.9% | 114.14 s | 1.45× | 126.89 s |
| All-board endgame + repair | ≈71.3 s | 43.2% | 93.84 s | 1.76× | 111.66 s |

Two useful reality checks:

- Accelerating **half** the `video` endgame by 4×, with no overhead, yields **29.86 s**, or approximately **1.15× overall**. That would be worthwhile, but it is not a multi-fold router speedup.
- If embedded geometric checking occupies 10% of total runtime, making it 10× faster yields **31.26 s**, approximately **1.10× overall**. A spectacular geometry-kernel benchmark can therefore produce a modest router improvement.

For any replacement, the comparison must be:

\[
T_{new}=T_{untouched}+T_{candidate\ generation}+T_{model\ build}+T_{transfer}+T_{GPU}+T_{legalize/commit}+T_{fallback}.
\]

It must beat the original total, not merely its selected kernel.

### Why scheduling alone is not the missing breakthrough

At your measured aggregate throughput ceiling, the GPU's approximately 2.5× raw expansion advantage divided by 2.3–2.7× expansion inflation leaves only **0.93–1.09×** effective throughput, even before transfers, synchronization, and remaining tails.

Eliminating CU idleness might improve the observed implementation, but **it does not by itself establish enough algorithmic headroom**. A new approach must reduce work as well as improve scheduling.

### Why a full fine-grid multi-commodity formulation is not attractive

`video` contains:

\[
3445\times1181\times4=16,274,180\text{ cells}.
\]

One FP32 scalar per cell per connection would require:

\[
16,274,180\times1458\times4=94.91\text{ GB},
\]

before arcs, solver vectors, constraints, or geometry. That already exceeds 16 GB VRAM substantially. A viable optimization formulation must use **sparse corridors, candidate paths, or local conflict components**, not commodity-by-fine-cell state.

---

## 2. Rank 1 — Joint alternative-route selection and conflict-set LNS

### The actual mechanism

Retain the CPU router as the efficient generator of geometrically meaningful alternatives. Replace a sequence of single-net settlement decisions with a small joint decision:

1. Capture a conflict component and generate a bounded pool of complete route alternatives, including the current legal choice and, where appropriate, an unrouted choice.
2. Build sparse incompatibility relations between alternatives using exact geometry and dynamic via rules.
3. Select a compatible combination maximizing a lexicographic objective: completion first, then the agreed routing costs.
4. Explore many bounded local changes, ejection chains, or independent restart states in parallel.
5. Validate and commit the selected multi-net patch transactionally.

The GPU handles **discrete choice among already generated paths**, not fine-grid expansion. This is materially different from both the existing Jacobi hash batches and congestion-history warm-starting.

### Published evidence—and its limitations

**Route-based detailed routing:** [*High-Performance Detailed Routing With Route-Based ILP and Adaptive Global Guides*, TCAD 2026](https://www.cse.cuhk.edu.hk/~byu/papers/J193-TCAD2026-DRoute.pdf) uses actual candidate routes as ILP choices, CPLEX, and adaptive rerouting.

- Evaluation: 20 ISPD 2018/2019 designs, covering 65/45/32 nm technologies.
- Hardware: Intel six-core CPU at 3.1 GHz, 64 GB RAM; routers configured for six threads.
- Against TritonRoute-WXL on ISPD 2018: **8.5% fewer vias and 3.6% shorter runtime**, with similar wirelength.
- On ISPD 2019: DRC-clean results on **9 of 10** designs, not a universal zero-DRC guarantee.
- Crucially, **ILP solving consumed only 0.4–2.3% of total runtime**. Candidate-route generation dominated; design-rule checking consumed **5.2–24.1%**.
- Exact net/grid counts are not available in the extracted benchmark evidence; they should not be inferred from the contest names.

This supports route-based joint optimization as an algorithmic direction. It also warns that **offloading only the ILP solver may accelerate the wrong fraction of runtime**. Its soft different-net DRC relaxation variables must not be copied into HyperRoute's acceptance policy.

**GPU local search:** [*Massively Parallel Continuous Local Search for Hybrid SAT Solving on GPUs / FastFourierSAT*, AAAI 2025](https://ojs.aaai.org/index.php/AAAI/article/download/33211/35366) demonstrates massively parallel restarts and constraint-gradient evaluation.

- CPU experiments used dual EPYC 7773X hardware with **32 solver threads**; GPU experiments used an **RTX 3080 Ti** workstation with an i9-12900F.
- On its cardinality benchmark, GPU execution provided an additional **1.92×** over its parallel CPU method—not hundreds of times over a mature industrial SAT solver.
- On 500 parity-learning instances: CPU-32 solved **486**, GPU-32 solved **412**, and GPU-4096 solved **495**. More GPU restarts mattered, but also required substantially more parallel search.
- One hybrid graph-coloring encoding had approximately **2,500 variables, 60,000 clauses, 100 exact-one constraints, and 2,500 XOR constraints**. That structure is not equivalent to sparse pairwise PCB incompatibilities.
- The authors explicitly identify limitations against mature industrial CDCL solvers.

**GPU QUBO search:** [*Diverse Adaptive Bulk Search*, IPDPSW 2023](https://arxiv.org/pdf/2207.03069) reports:

- **Eight NVIDIA A100 40 GB GPUs**, not one consumer AMD GPU.
- A Gurobi 9.5.1 comparison on dual EPYC 7702 CPUs, configured with **256 threads** and a 3,600 s budget.
- For MaxCut K2000 and target objective −33,337, DABS reached the target in **1,000/1,000 trials**, average time-to-solution **0.694 s**; Gurobi's reported best after 3,600 s was −33,241.
- A QASP Ising instance contained **5,627 nodes and 40,279 edges**.

These are genuine GPU optimization results, but not evidence of an RX 9070 XT PCB speedup. Dense MaxCut, target-hitting local search, and a sparse hard-feasibility PCB master have different computational behavior.

### Why it can avoid your three failure modes

- **Expansion bloat:** no grid search occurs inside the GPU selector; the candidate pool bounds its search domain.
- **CU tails:** use fixed-budget replicas and bounded move-evaluation batches. Do not assign one unbounded conflict component to one CU and wait indefinitely.
- **Dense fine-grid sweeps:** work scales with candidates, incompatibility edges, and evaluated moves—not board cells.

This does **not** remove combinatorial hardness. A single tightly coupled component can still dominate. GPU restarts can also do much more total work than an effective CPU solver.

### Target, legality, and likely payoff

Primary targets are the **11.97 s `video` endgame** and the **≈51 s corpus repair phase**. Joint selection is useful only if it eliminates sequential reroutes or failed undo/retry cycles.

A compatibility graph is a useful acceleration structure, not a complete KiCad legality proof. It must account for variable-width geometry and candidate via combinations; whole-patch connectivity and rule checks remain mandatory. QUBO penalties or a solver's low objective are never sufficient acceptance criteria.

**Current-board assessment:** approximately 209 active conflict nets with eight alternatives each gives only **1,672 candidates**. That is a very reasonable CPU-sized problem. A better CPU conflict-set algorithm may win before GPU execution is justified.

**Conditional crossover hypothesis, not a published threshold:** investigate GPU execution around **1,000–3,000 simultaneously active conflicting connections**, with 8–16 alternatives each: roughly **8,000–48,000 candidates**. With 128 fixed replicas, that exposes approximately one to six million candidate evaluations per round. If only 10% of connections are active, this corresponds to roughly **10,000–30,000 total connections**. Conflict density and move complexity matter more than total board size; 5,000–20,000-connection boards may or may not qualify.

### Less-than-one-day falsification test

Use saved CPU route attempts to build pools of 4–16 alternatives for the hottest endgame/repair components. Solve the restricted master with a deterministic CPU ILP/CP-SAT or local-search implementation.

Run two measurements:

1. **Optimistic oracle:** charge zero time for obtaining the alternatives and solving the master; charge actual exact validation, commit, fallback, and downstream routing.
2. **Realistic CPU prototype:** charge candidate generation and optimization too.

A reasonable engineering stop rule is: **if even the optimistic oracle cannot save approximately three seconds on `video`, or a meaningful fraction of corpus repair at equal completion, stop the GPU investigation.** Three seconds is a proposed investment threshold, not a literature result.

---

## 3. Rank 2 — Sparse geometric conflict joins inside repair

### The actual mechanism

Batch the geometry work arising from repair proposals:

- Candidate segment versus obstacle intersections.
- Candidate segment versus candidate segment spacing.
- Via versus via, track, pad, and hole interactions.
- Identification of independent multi-net repair patches using expanded geometric read/write regions.

Use GPU spatial binning, interval joins, sorting, and bounded pair-testing tasks to accelerate those batches. The CPU retains exact narrow-phase checking and deterministic transactional commits.

**This is not a proposal to offload final DRC or obstacle rasterization.** Your measurements have already ruled those out. It is worthwhile only if repeated geometry operations **inside** expensive routing decisions occupy substantial time.

### Published evidence

[*PDRC: Package Design Rule Checking via GPU-Accelerated Geometric Intersection Algorithms for Non-Manhattan Geometry*, DAC 2024](http://www.cse.cuhk.edu.hk/~byu/papers/C219-DAC2024-PDRC.pdf) is unusually relevant geometrically.

- CUDA/C++; Xeon Silver 4210R at 2.40 GHz and RTX 3090.
- Reported industrial PCB cases include **383–998 nets**, **1,390–3,529 pads**, and base segment counts of **18,014–68,604**.
- Replicated tests reach **1,097,664 segments**.
- Average speedup: **51.2× over a Boost R-tree baseline**.
- Against an **eight-thread KLayout** tiled baseline: **20.9–66.2×**.
- The method uses hierarchical interval lists and parallel geometric intersection processing.

Important restrictions: this is not full native KiCad 10 DRC. The evaluated checks concern spacing and angle-related pad-entry rules; curved geometry is simplified into segments. The Boost comparison must not be treated as a 16-core Zen 5 baseline.

[*RayJoin*, ICS 2024](https://gengl.me/public/publications/ics24.pdf) provides related spatial-join evidence:

- RTX 3090, CUDA 12.3, OptiX 8; reported CPU platform includes an AWS r5.4xlarge with 16 vCPUs and 128 GB RAM.
- End-to-end line-segment-intersection speedups are approximately **1.5–2.4×**; processing-only gains are larger.
- Polygon-overlay results reach **3–28.3×**, but those numbers must not be generalized to every intersection workload.

RayJoin is useful architectural evidence for broad-phase acceleration. **OptiX is not an AMD HIP implementation.**

### Why it can avoid your three failure modes

- It evaluates geometric relationships, not relaxed maze frontiers: **no expansion inflation**.
- Spatial buckets and intersection pairs can be split into bounded jobs: a long net need not monopolize a CU.
- It touches relevant segments and spatial candidates, not all fine-grid cells.

However, highly nonuniform spatial buckets can recreate stragglers. Oversized buckets need deterministic subdivision or fallback. Broad-phase false positives are acceptable; false negatives are not.

### Target, legality, and crossover

The relevant phases are `endgame` and `repair`, possibly candidate generation during negotiation. There is **no evidence yet that embedded geometry occupies enough of HyperRoute's runtime**.

A rough screening condition would be batches of at least **100,000 independent pair tests** and several seconds of aggregate eligible CPU work. This is an engineering test tier, not an established hardware crossover or a net-count threshold.

If only 10% of total `video` time is eligible, even a 10× geometric acceleration produces approximately **31.26 s overall**. That is the correct scale of expectation—not a 51× router speedup.

### Less-than-one-day falsification test

Instrument counters and timings for geometry performed during routing, excluding the already tiny setup and final verification phases. Capture and replay the queries from the slowest repair components.

First measure a **zero-cost broad-phase/intersection oracle**, retaining unavoidable exact checks, commits, and fallbacks. If removing the eligible work does not leave meaningful whole-router headroom, stop.

Only then compare a batched CPU implementation against a small HIP prototype. The comparison must include candidate-list construction, transfers, exact CPU filtering, and rebuilding after committed repairs.

---

## 4. Rank 3 — Replace the fine grid with sparse corridors and assignment

### The actual mechanism

Represent routing choices using geometry-induced corridors, portals, channel tracks, and layer transitions. Then perform bounded assignment or dynamic-programming work over that representation.

For HyperRoute, a plausible architecture would be:

1. Construct a sparse, width-aware corridor/portal representation.
2. Enumerate a small number of topological route families.
3. Assign tracks, layers, and escape resources jointly or in bounded conflict components.
4. Materialize exact octilinear tracks and vias.
5. Validate the complete result and repair only the residual difficult cases.

This changes the number of routing states. Merely calling a coarse global grid a “topological graph,” then returning to unrestricted fine-grid routing for everything, does not provide the intended benefit.

### Published evidence

[*GTA: GPU-Accelerated Track Assignment with Lightweight Lookup Table for Conflict Detection*, ICCAD 2025](https://yibolin.com/publications/papers/ROUTE_ICCAD2025_Zhao.pdf):

- C++/CUDA/OpenMP, EPYC 7542 platform, **eight CPU threads**, RTX 3090.
- ISPD 2018/2019 benchmark suites.
- Approximately **20× acceleration of track assignment**, but only **3.7% improvement in combined track assignment plus detailed routing**.
- Example `18-10`: track assignment **70.36 → 2.88 s**; combined runtime **1,098.66 → 1,085.88 s**; both reported zero final routing violations.
- Uses a lightweight lookup structure and **maximal-independent-set batching**.
- Exact net/iroute counts were not available in the extracted benchmark evidence.

This is perhaps the clearest warning against confusing a large stage speedup with a large router speedup.

[*GAP-LA: GPU-Accelerated Performance-Driven Layer Assignment*, 2025 preprint with a 2026 revision](https://arxiv.org/pdf/2507.13375):

- Bottom-up/top-down tree dynamic programming on a GPU.
- Xeon Platinum 8358, 32-core CPU platform, NVIDIA A800.
- **2.18× average speedup**, reaching approximately **2.6×** on larger cases, against its multithreaded CPU implementation.
- Twelve cases spanning **105,924–12,168,735 nets**.
- The precise thread count of the CPU layer-assignment baseline is not established in the available evidence. The paper's eight-thread OpenROAD evaluation setting should not be substituted for it.

[*GPU-Accelerated Rectilinear Steiner Tree Generation*, ICCAD 2022](https://dl.acm.org/doi/abs/10.1145/3508352.3549434) reports **up to 10.47× over FLUTE using 40 CPU cores**. The accessible evidence does not establish the GPU model or full pin/net-scale table. More importantly, rectilinear Steiner construction is neither obstacle-aware octilinear PCB routing nor an identified HyperRoute bottleneck.

For PCB-specific representation evidence, [*Two-stage PCB Routing Using Polygon-based Dynamic Partitioning and MCTS*, DATE 2023](https://past.date-conference.com/proceedings-archive/2023/DATA/603.pdf) partitions pad-induced polygon regions, chooses global polygon sequences, and grounds them with detailed A* routing. It reports successful routing of all **10 real double-layer boards**, whereas FreeRouting and DeepPCB each failed on two. This is **CPU/algorithmic evidence**, not a GPU speedup or a KiCad 10 legality result; complete hardware, thread, and net-count comparisons are not available in the extracted evidence.

### Why it can avoid your three failure modes

- **Bloat:** search over a much smaller set of meaningful corridors/segments rather than bands of fine-grid states.
- **Tails:** bounded track-assignment and DP tasks can be subdivided by tree level, corridor, or resource block.
- **Dense sweeps:** work follows sparse geometry and assignments, not board area times layers.

The residual risks are significant: long channels, high-degree trees, and hard coupled assignment components can still create critical paths. Most importantly, geometric materialization may fail and send substantial work back to detailed routing.

### Strict-geometry implications

A Euclidean rubber band cannot simply be snapped to 45° segments and declared legal. Snapping changes clearances, corners, path length, and via feasibility.

The representation must admit only realizable octilinear geometry, with width-specific offsets and layer-spanning via constraints. A narrow Delaunay edge or a globally available corridor does not itself prove that a finite-width trace can traverse it.

I did not identify an examined GPU topological/rubber-band/push-and-shove system that demonstrates all of your KiCad 10 requirements together. Treat that combination as a new routing architecture, not a library integration.

### Current-board assessment and crossover

This is the strongest long-term way to avoid fine-grid work, but also the largest rewrite. A CPU implementation of the sparse representation may already capture most of the gain.

A useful **screening hypothesis** is at least **100,000 segment/track-assignment candidates** in substantial independent batches. A 5,000–20,000-connection board with 10–20 route segments per connection could expose roughly 50,000–400,000 segments, but that does not establish a GPU crossover. GAP-LA's demonstrated net counts start much higher, and its net unit is not interchangeable with your connection count.

### Less-than-one-day falsification test

Select the 20 hottest conflict windows. Use existing obstacle geometry and saved route alternatives to construct a small octilinear portal/segment representation; do not attempt a complete new triangulation router.

Measure on the CPU:

- Reduction in states and candidate choices.
- Cost of geometric materialization and exact validation.
- Fraction of cases that fall back to fine-grid routing.

A complementary optimistic test supplies correct corridor/topology information from saved successful routes at zero cost. Unlike the falsified `hist_` oracle, this must **remove or restrict routing states**, not merely change congestion prices. If even this optimistic structural restriction leaves little end-to-end headroom, stop the GPU architecture work. Success only justifies a fuller prototype; it does not prove that the topology can be discovered cheaply.

---

## 5. Rank 4 — GPU primal optimization of actual allocations

### What is different from the rejected warm-start

The output must directly choose or constrain actual routing resources:

- Which route alternative is selected.
- Which corridor or channel capacity a connection receives.
- Which layer/track resources are reserved.
- Which connections enter a joint repair component.

A dual congestion map that merely initializes `hist_` is explicitly excluded by your oracle result.

A plausible formulation uses path variables and sparse resource/incidence constraints. Fractional solutions then require integral selection and exact legalization. This overlaps with ranks 1 and 3; its savings must not be counted as an independent additive benefit.

### Published evidence

[*cuPDLP.jl: A GPU Implementation of Restarted Primal-Dual Hybrid Gradient for Linear Programming in Julia*](https://arxiv.org/html/2311.12180v4) evaluates 383 MIPLIB root LP relaxations:

- **269** instances with 100,000–1 million nonzeros.
- **94** with 1–10 million nonzeros.
- **20** above 10 million nonzeros.
- NVIDIA **H100 PCIe 80 GB**; CPU **Xeon Gold 6248R at 3 GHz**, with Gurobi configured for **16 threads**.

At tolerance \(10^{-4}\), with Gurobi presolve, the reported table gives:

| Solver | Instances solved | SGM10 runtime |
|---|---:|---:|
| GPU cuPDLP.jl | 381 | 7.37 s |
| CPU Gurobi barrier | 383 | 4.65 s |

SGM10 is a shifted geometric mean with a ten-second shift—not a typical PCB solve time. The GPU method is competitive and can strongly outperform CPU first-order implementations, but **it does not universally beat the strongest CPU LP method**.

[*cuPDLP+*, 2025](https://arxiv.org/html/2507.14051v1) improves the GPU solver further. One with-presolve, \(10^{-4}\) comparison reduces SGM10 from **6.75 to 2.71 s**, approximately **2.49×**. That is a **GPU-versus-GPU solver improvement**, not a new CPU speedup and not a routing benchmark.

### Why it can avoid your three failure modes

- Sparse matrix operations do not inflate maze expansions.
- Work is distributed over nonzeros/vector entries rather than one long search per CU; unusually heavy rows still require load balancing.
- A sparse path/corridor model avoids dense fine-grid sweeps.

But iteration count is a global convergence tail, and fractional allocations introduce a new bottleneck: integral recovery. The GPU can solve the relaxation quickly while the legalizer remains sequential and expensive.

### Legality and crossover

LP feasibility, residual tolerances, and low duality gaps do not prove finite-width PCB feasibility. Hard incompatibilities, connectivity, octilinear materialization, dynamic via spacing, and native KiCad rules still require integral decisions and exact validation.

For your current boards, the model-building and legalization costs are likely to be more important than the GPU solve. A reasonable first performance tier is **at least one million sparse nonzeros**, but this is a test size informed by the published LP workloads—not a sufficient condition for winning. There is no defensible fixed net-count crossover.

### Less-than-one-day falsification test

Build a restricted path/corridor LP from saved alternatives and solve it on the CPU. Then:

1. Set the LP solve time to zero.
2. Perform actual integral recovery, exact validation, and downstream routing.
3. Charge candidate generation and model construction separately.

If fractional choices repeatedly collapse during legalization, or the resulting repair work removes the gain, stop. No GPU PDHG implementation is needed to discover that failure.

---

## 6. Rank 5 — Learned complete repair proposals

### The only version worth considering

Do not learn another initial congestion map. Do not generate a fine-grid prefix that the CPU could obtain cheaply.

The potentially valuable action is larger: propose a **complete local route bundle, ejection chain, escape pattern, or repair ordering decision** that avoids multiple failed exact attempts. The exact router decides whether the proposal is acceptable.

### Published evidence

[*GPCB Routing: Generative Pre-Trained Transformers Based Printed Circuit Board Routing Method*, TCAD, DOI 10.1109/TCAD.2024.3486241](http://umji.sjtu.edu.cn/~wkqian/papers/Chen_Tu_Wang_Zheng_Liu_Bai_He_Qian_GPCB_Routing_Generative_Pre-Trained_Transformers_Based_Printed_Circuit_Board_Routing_Method.pdf):

- Training: **4,000 scenarios on 30×30 grids**, approximately **3.6 million tokens**, about **10 hours**.
- Hardware description: a 16-core CPU and a 16 GB GPU with 9,728 cores; the model name is not established in the available evidence and should not be guessed.
- One reported case has **32 nets, 1,008 pins**, **4.94 s** routing time, and 100% routability under the paper's evaluation.
- Reported overall acceleration over FreeRouting: **6.67×**.
- The FreeRouting CPU/thread configuration is not established in the extracted evidence.
- Masking/DRC handling and A* post-routing are part of the method; this is not proof of complete KiCad 10 rule coverage.

[*PCBWorld*, 2026 preprint](https://arxiv.org/html/2607.05915v4), is more engine-grounded but still much smaller than your target:

- Engine: **KiCad 9.0.8**, not KiCad 10.
- Synthetic D2: **4–6 nets, 8–21 pads, two layers**.
- D3-A: **2–13 nets, 6–31 pads, two to four layers**.
- D3-B: **5–42 nets, 31–100 pads, two to four layers**.
- On D2, a PPO result reports **0.43 s versus FreeRouting's 2.69 s**, with both achieving the paper's perfect-completion metric.
- On D3-B, PPO's CP metric is **0.45 versus FreeRouting's 0.78**.
- **CP means a fully connected, zero-DRV board**, not the fraction of connections routed.
- Training uses an L40 GPU; evaluation remains substantially constrained by the CPU routing engine.

These results establish that learned policies can make useful decisions on small boards. They do not establish a GPU inference advantage over your router, or generalization to 1,458 connections and complex via rules.

### Failure modes and legality

A fixed-shape inference batch avoids maze expansion inflation, per-net search tails, and fine-grid sweeps. But sequential action selection, exact engine execution, and rejected proposals can remain dominant. The CPU fallback still performs its original search work.

A neural output is only a proposal. The common exact acceptance gate below is mandatory. Determinism also requires deterministic inference and deterministic candidate selection; a fixed random seed alone is insufficient.

### Crossover and first test

**No defensible board-size crossover is established.** Larger boards may provide more inference batching, but also harder constraints and distribution shift.

Before training anything, replay difficult repair snapshots with an oracle that chooses the best complete action from logged alternatives at zero inference cost. Execute and validate the chosen actions normally. If perfect choices do not eliminate several seconds of failed work, a learned approximation cannot create that upside.

If the oracle succeeds, benchmark a small fixed top-k policy against a CPU policy on StudyPC, including serialization and exact-engine costs. Do not infer a GPU win from training throughput.

---

## 7. Attractive papers that do not justify another GPU router

### GPU CBS: relevant high-level idea, wrong direct transplant

[*GPU-accelerated Conflict-based Search for Multi-agent Embodied Intelligence*, 2025](https://link.springer.com/content/pdf/10.1007/s11633-025-1568-y.pdf) reports **over 46× acceleration** on a **28-agent `Paris_1_256`** case.

- RTX 4080 16 GB; i7-12700F host.
- Comparison is against **sequential CPU CBS**, not a 24-thread Zen 5 router.
- Benchmarks include `maze-32-32-2`, `Paris_1_256`, and `w_woundedcoast`.
- The GPU low-level search is GPU A*-style constrained search, with search work assigned to thread blocks.

The key semantic mismatch is that MAPF normally prohibits two agents occupying the same vertex or traversing a conflicting edge **at the same time**. Waiting can resolve a robot conflict. Waiting cannot make two permanent copper traces cross legally on the same layer.

A static geometric conflict-set search could still help rank 1. However, that requires changed constraints, finite-width geometry, via interactions, and multi-net connectivity. It is not a direct application of the reported 46× result.

**Kill test:** use CPU exact searches on a few small static conflict components and compare joint branching against current sequential settlement. If the high-level algorithm does not reduce work with free low-level scheduling, do not port its low-level A* to the GPU again.

### Persistent threads/work stealing: an implementation tool, not a new routing paradigm

[*Atos: A Task-Parallel GPU Scheduler for Graph Analytics*, ICPP 2022](https://par.nsf.gov/servlets/purl/10397862) reports geometric-mean improvements of **3.44× for BFS, 2.1× for PageRank, and 2.77× for graph coloring** over other bulk-synchronous **GPU** implementations.

- V100 32 GB; Xeon E5-2698 v4 host.
- Workloads include road and social/web graphs, not PCB route instances.
- These are GPU-versus-GPU scheduling results, not CPU speedups.

The useful feature is adjustable thread/warp/CTA task granularity. It can support sparse move evaluation or geometry processing in ranks 1–3.

It cannot steal an inherently sequential search state simply by placing another net in a queue, and it does not remove expansion inflation. Reopening the rejected GPU A* solely because a scheduler is persistent is not justified.

**Kill test:** replay a fixed sparse workload from a promising new mechanism, split oversized tasks into bounded chunks, and measure tail utilization and complete runtime against the 24-thread CPU. Do not develop the scheduler before the workload has demonstrated algorithmic headroom.

### Standalone GPU Steiner, SAT, SA, or ILP labels are insufficient

The published Steiner speedup concerns tree construction; your profile does not identify that as a significant cost. SAT/QUBO results establish optimization throughput, not the quality of a PCB encoding. Route-based ILP evidence explicitly shows that solver time can be tiny compared with route generation.

For any such proposal, first set the proposed subproblem's runtime to zero in a replay. **If that does not save material end-to-end time, the accelerator's headline speedup is irrelevant.**

---

## 8. Mandatory zero-new-DRC and determinism architecture

None of the cited GPU papers supplies HyperRoute's complete correctness guarantee. The following is an engineering acceptance architecture shared by every candidate above.

### Geometry must remain exact and rule-aware

1. **Canonical geometry:** retain KiCad-coordinate geometry, exact pads/polygons/keepouts, finite-width tracks, and the relevant rule context. A single binary occupancy mask cannot represent all width/clearance combinations.
2. **Pair-specific clearance:** for simple track centerlines, the required separation includes both half-widths and the applicable clearance. Pads, corners, diagonal endcaps, and custom shapes require their actual shape predicates—not only centerline tests.
3. **Through-hole vias:** validate annuli, holes, and interactions on every affected layer. Evaluate dynamic via-to-via rules against the final selected configuration, including same-net interactions where the rules require them.
4. **Conservative GPU broad phase:** false positives are acceptable; false negatives are forbidden. Floating-point or ray-tracing results may propose candidate pairs but must not be the sole basis for accepting geometry.
5. **Exact narrow phase:** use audited integer predicates with overflow analysis and widened/fallback arithmetic where necessary. Unsupported custom rules remain on the exact CPU path.
6. **Whole-patch constraints:** pairwise compatibility alone does not prove multi-pin connectivity, valid shared trees, aggregate rules, or correctness after zone refill.

### Repairs must be transactions

Each proposed patch needs a snapshot version and read/write sets expanded by the relevant clearance halos. Through-hole via footprints affect all relevant layers. Revalidate stale proposals and commit patches in a stable order; failed patches roll back completely.

Independent-set scheduling is useful only if independence includes those expanded geometric effects. Merely reusing the existing hash batches is not a new safety argument or a new source of GPU speedup.

### Native KiCad 10 remains the release gate

The [KiCad 10 CLI documentation](https://docs.kicad.org/10.0/en/cli/cli.html) provides native DRC, JSON output, zone refill, and severity controls. A suitable audit invocation is:

```sh
kicad-cli pcb drc --refill-zones --all-track-errors \
  --severity-all --format json --output final-drc.json routed.kicad_pcb
```

Preserve project/custom-rule files and compare normalized violation identities and rule context against the input baseline. Do not merely compare total counts: removing one existing violation must not conceal a new one.

**Completion and DRC are separate:** the current result is 1,352/1,458 connections, not complete routing. Report unconnected items separately and preserve the agreed zero-new-violation scope. Do not silently weaken severity settings or exclusions to obtain a clean report.

The final gate guarantees that invalid output is rejected. It does not guarantee that a proposal succeeds or runs faster. All fallback costs belong in the benchmark.

### Determinism requires more than fixed seeds

Use fixed iteration/move budgets, stable identifiers and tie-breaking, deterministic reductions, and canonical commit order. Avoid wall-clock stopping rules.

For GPU local search, bounded synchronous integer-cost updates are easier to make reproducible than asynchronous floating-point updates. For LP or neural proposals, either certify deterministic execution or deterministically recompute the decisions that can change accepted output. **Rounding floating-point outputs or setting a seed does not by itself prove deterministic routing.**

---

## 9. RX 9070 XT / Windows portability is a separate risk

AMD's [Windows HIP SDK system requirements](https://rocm.docs.amd.com/projects/install-on-windows/en/latest/reference/system-requirements.html) list the **RX 9070 XT, RDNA 4, gfx1201** as supported. It would be incorrect to dismiss your hardware as unsupported.

However, [Windows component support](https://rocm.docs.amd.com/projects/install-on-windows/en/latest/conceptual/component-support.html) is not identical to the full Linux ROCm ecosystem. CUDA, OptiX, CUDA.jl, and NVIDIA-specific sparse/optimization implementations are not automatically available as equivalent HIP packages.

Before committing to a paper implementation, pin the installed SDK and verify the exact required primitives on StudyPC:

- Integer atomics, scans, sorting, and compaction.
- Required sparse operations and their supported data types.
- Launch and pinned-transfer overhead at the intended batch sizes.
- Reproducibility under the required execution mode.

Do not scale an H100, A800, RTX 3090, or eight-A100 result to the RX 9070 XT using TFLOPS ratios.

---

## 10. Recommended first-day decision sequence

1. **Instrument the expensive decisions.** Split endgame/repair time into route generation, geometric tests, conflict-set bookkeeping, failed attempts, and commit/undo. Log conflict-component sizes and saved alternatives.
2. **Run the free joint-choice oracle.** Prioritize rank 1 on `video` and the boards responsible for the ≈51 s repair total. Preserve at least the baseline per-board completion and zero-new-DRC result.
3. **Run the free embedded-geometry oracle.** This establishes whether rank 2 has any worthwhile ceiling without repeating the already rejected final-verification offload.
4. **Try a CPU restricted-master implementation.** If it wins, keep the win. Do not attribute algorithmic improvement to the GPU.
5. **Only then benchmark GPU work sizes.** Use actual sparse conflict graphs and query batches, including model construction, transfers, validation, and fallbacks. Replicated snapshots can measure throughput but cannot establish routing-quality scaling.
6. **Evaluate the full quality vector.** Compare every board's completion, new violations, deterministic output, and total wall time. Aggregate connection counts must not hide a regression on an individual board.

For an equal-work CPU/GPU microbenchmark, a simple crossover model is:

\[
W>\frac{L}{1/R_{CPU}-1/R_{GPU}},
\]

where \(L\) includes fixed construction/transfer/launch costs. This is meaningful only if \(R_{GPU}>R_{CPU}\), both rates are measured on StudyPC, and the GPU has not quietly increased algorithmic work.

## Brutally honest bottom line

**For today's two-to-six-layer, approximately 1,500-connection boards, another GPU implementation is not presently justified by published evidence alone.** Your CPU baseline is strong, your GPU failures have already exposed the central work-efficiency and tail-latency problems, and the remaining large costs are increasingly decision-dependent rather than throughput-friendly.

A GPU win is still possible, but the most plausible route is narrow: **jointly resolve conflict sets or avoid repeated failed repairs, then accelerate the resulting bounded sparse workload.** A useful CPU algorithmic improvement is more likely to appear before a compelling GPU advantage.

For future 5,000–20,000-connection BGA boards, sparse assignment, joint repair, and primal path allocation become more credible. More layers and more cells alone do not guarantee a crossover. The decisive quantities are active conflict-set size, candidate count, sparse constraint work, useful independent proposals, and the cost of exact legalization.

**The next experiment should be a free, perfect joint-repair oracle—not another maze-search kernel. If the oracle cannot beat 34.35 s at equal completion and legality, stop. If it can, first determine how much of that benefit a deterministic CPU implementation already captures.**