# New CPU Acceleration Paths for HyperRoute's Next Scale

*Research assessment dated 21 November 2026. Published results below are not HyperRoute speedup predictions. Implementation costs and transfer judgments are engineering estimates.*

## Executive Summary

- **Prioritize Work Elimination Over More Routing Threads**: Your **1.1 billion A* expansions**, mean negotiation batch of **1.43 nets**, and **420 s to 338 s** improvement from one to eight threads point toward reducing repeated search and memory traffic before adding another parallel negotiation scheme. Start with selective incremental search, connection-local repair, and a smaller search working set.
- **Separate Search-State Reuse From Route-Tree Reuse**: The FPGA literature examined here explicitly supports partially ripping up source-sink connections and sharing their surviving routing tree; that is not evidence of retaining A* labels across congestion passes. Zhou, Vercruyce, and Stroobandt describe the former mechanism. [16] -> Prototype true LPA*-style reuse separately, and measure invalidation rather than assuming it is cheap.
- **Exploit Fixed Geometry Without Freezing Costs**: Customizable contraction hierarchies separate metric-independent structure from metric customization and support turn costs. [5] -> Consider exact local overlays on much larger boards, but account for arrival-direction states, net-specific metrics, and expensive recustomization.
- **Do Not Mistake A Theory Breakthrough For A Router Upgrade**: Duan et al. give deterministic directed SSSP in **O(m log^(2/3) n)** for nonnegative real weights. The paper does not supply a hardware benchmark demonstrating a practical routing speedup. [17] -> Do not replace target-directed A* with it on the current board size.
- **Recover The Useful Part Of Old Line Routing**: Soukup's router first directs a line search toward the target, particularly exploiting open space. [9] -> Test deterministic straight, dogleg, and limited-via candidates before maze search; do not apply their uniform-cost optimality assumptions to negotiated costs.
- **Use Determinism As An Architecture, Not A Heap Property**: A node-index tie break does not define floating-point evaluation, equal-cost predecessor selection, speculative rollback, or serialization. -> Establish a canonical numerical and commit contract before introducing parallel validation, reservations, SIMD, or a new queue.
- **Parallelize Independent Late-Phase Work First**: Your endgame, repair, and cleanup are currently single-threaded. -> Parallelize immutable-snapshot candidate generation and exact validation with deterministic selection; this is distinct from the already-covered parallel negotiation schemes.
- **Keep Geometry And Pours In Scope, But Rank Them Honestly**: BVH distance-query research, navigation-mesh shortest paths, and KiCad's zone-filler source offer relevant mechanisms. Their HyperRoute benefit is unquantified. -> Profile exact validation and refill separately; retain exact checks and do not infer a PCB speedup from robotics or game-pathfinding results.

## 1. Define Which Results An Optimization Must Preserve

There are two different requirements hidden inside "exact results":

| Contract | What it preserves | Suitable examples | Important limitation |
|---|---|---|---|
| **Behavior-preserving acceleration** | The existing algorithm's decisions and output, as well as cross-platform reproducibility | A different physical array layout; a heap with exactly the same total comparator; parallel execution of independent exact checks | Expansion-count budgets, stale-entry handling, and equal-cost predecessor updates must also remain unchanged |
| **Deterministic algorithm change** | A new, reproducible result, with no new DRC violations | LPA*, partial rerouting, pattern-first routing, a different Steiner decomposition, a new negotiation update | It may legitimately produce a different SES file from today's implementation |
| **Constraint-breaking experiment** | Neither contract is guaranteed | Unvalidated approximate collision tests; schedule-dependent first-writer wins; unrestricted floating-point reassociation | Keep outside the production path unless the violated constraint is explicitly relaxed |

The useful distinction is not "exact versus approximate algorithm." An exact shortest-path algorithm can select a different equal-cost route, and a perfectly deterministic algorithm can still violate DRC. Conversely, a conservative acceleration can preserve legality while changing route selection.

**HyperRoute case study.** Suppose a replacement queue returns the same minimum `(f, node_id)` as the current heap, but discards stale entries differently. If stale pops count toward the budget, the new queue can change which searches finish. If they do not, changing equal-cost predecessor updates can still change the final path. The queue experiment therefore needs an explicit definition of an expansion, not just identical optimal costs.

Similarly, changing physical cell order to improve locality must not change the node index used for tie-breaking. Keep a **canonical logical state ID** separate from its storage address. This permits layout experiments without accidentally introducing a new route-ordering policy.

For all recommendations below, maintain a total order for candidates, geometric objects, predecessors, commits, and output records. Specify floating-point evaluation and contraction behavior, or use a reproducible numerical implementation where needed. Reusing the previously considered fixed-point/bucket-queue proposal is not necessary to make these distinctions.

**Decision:** Establish the deterministic execution contract once. Otherwise every promising acceleration becomes an ambiguous mixture of speed improvement and algorithm change.

## 2. Reuse Computation Across Passes, Not Just Copper

### 2.1 Selective LPA* Is More Promising Than A Universal Persistent Search Cache

**Primary source:** Sven Koenig, Maxim Likhachev, and David Furcy, *Lifelong Planning A\**, Artificial Intelligence, 2004. Related source: Koenig and Likhachev, *D* Lite*, AAAI, 2002. URLs are in References.

**Source mechanism:** LPA* maintains both a shortest-path estimate and a one-step lookahead value, repairing inconsistent states after edge-cost changes rather than restarting every search. D* Lite applies related incremental machinery to replanning. These are dynamic shortest-path methods, not a claim that cached paths remain valid after congestion changes.

**HyperRoute application - inference:** Retain a sparse LPA* instance for a small number of expensive, repeatedly rerouted connections. Its graph must be the actual `(cell, layer, arrival_direction)` graph. A bend-cost change affects transitions, not merely the destination cell. A changed clearance region can invalidate more transitions than the occupied center cells suggest.

The best initial case is a difficult connection retried against a mostly unchanged board during repair or "second chance." The worst initial case is every connection across an early negotiation pass in which the present-cost multiplier changes much of the effective metric.

**Benchmark and evidence:** These are peer-reviewed incremental-search sources, but no trustworthy numeric PCB-routing gain or router-specific retained-A*-state benchmark was established here. Do not assign them a borrowed robotics speedup.

**Preservation:** Can preserve exact shortest-path costs for correctly reported increases and decreases. Canonical predecessor rules are still needed for reproducible routes. Treat this as a deterministic algorithm change, particularly under expansion budgets.

**Cost and likely failure:** **Medium-high.** The main risk is that finding and processing changed transitions costs as much as a fresh A*. Persistent labels for every connection can also overwhelm the current **1.3 GB** working set.

**Practical experiment:** Record, for each retry, the fraction of previously touched transitions whose effective costs changed, repaired states, fresh-A* expansions, cache bytes, and total update-plus-query time. Use a deterministic threshold to abandon repair and restart. Do not use elapsed time to choose the algorithm.

### 2.2 Connection-Local Rip-Up Has More Direct Routing Evidence

**Primary source:** Yun Zhou, Dries Vercruyce, and Dirk Stroobandt, *Accelerating FPGA Routing Through Algorithmic Enhancements and Connection-aware Parallelization*, ACM TRETS, 2020.

The paper describes a connection-based router that routes individual source-sink connections and partially rips up congested connections instead of entire congested nets. Same-source connections can share routing nodes, and the surviving tree affects later costs. [16]

**HyperRoute case study.** A multi-pin net may have one bad branch and several legal branches. Destroying the complete tree turns one local congestion problem into several new searches. Preserve unaffected branches and reconnect only the damaged component to the surviving tree, using a deterministic target set and tie order.

This is not the already-covered idea of decomposing nets to create parallel tasks. Its value is **avoiding destruction and reconstruction of useful routing**. Nor is it evidence of LPA* label reuse: retaining routed branches and retaining the explored search graph are different optimizations.

**Benchmark and evidence:** The source is peer-reviewed FPGA routing research. A sufficiently established numerical speedup and hardware configuration for this particular mechanism are not available in this report; no PCB figure is implied.

**Preservation:** Exact geometry can remain unchanged. The route topology and subsequent negotiation trajectory will change, so use the deterministic-algorithm-change contract. Shared same-net segments need correct ownership/reference counts.

**Cost and likely failure:** **Medium.** Keeping a locally valid branch can preserve a globally bad topology. Permit deterministic escalation from branch repair to whole-net rip-up after an expansion- or pass-count threshold.

**Decision:** Test connection-local rip-up first if HyperRoute currently destroys more of a net than the actual conflict requires. Test LPA* on a narrow late-stage workload, not as a board-wide rewrite.

## 3. Changing-Metric Route Planning: Exact Overlays, With A Serious Amortization Test

### 3.1 Customizable Hierarchies Are Not Merely HPA* Under Another Name

**Primary sources:** Daniel Delling, Andrew V. Goldberg, Thomas Pajor, and Renato F. Werneck, *Customizable Route Planning*, SEA, 2011; and Valentin Buchhold, Dorothea Wagner, Tim Zeitz, and Michael Zündorf, *Customizable Contraction Hierarchies with Turn Costs*, ATMOS, 2020.

The turn-aware CCH paper separates metric-independent preprocessing from customization, using separator-based structure and triangle processing. Its turn treatment introduces ordinary and phantom shortcuts and computes their costs through customization. [5] It is road-network research, not a PCB benchmark.

**HyperRoute application - inference:** Partition the fixed routing graph into small regions. For each region, expose boundary states and maintain exact internal boundary-to-boundary distances under the current metric. A search crosses a region through these shortcuts and unpacks the chosen internal paths before validation.

The genuinely new element relative to the previously considered HPA* is **exact metric customization over a fixed topology**, not a coarse approximation that hopes the omitted entrances are harmless. Boundary states must include arrival direction whenever that affects future cost. All relevant entrances must remain represented for a lossless overlay.

**Road-network case study.** Turn costs make even road routing substantially less compact: the paper reports hierarchy growth from at least fourfold to more than an order of magnitude in its edge-based treatment, with substantial effects across preprocessing, customization, and queries. [5] HyperRoute already has eight arrival directions, vias, multiple layers, and many local alternatives. It should not expect the compactness of a simple road intersection graph.

**Benchmark and hardware:** The paper evaluates Chicago, London, Stuttgart, and Europe road networks. [5] A reliable hardware specification and directly comparable uniform-grid PCB result are not established here. The large numerical road-network tables should not be converted into a HyperRoute prediction.

**Preservation:** Exact shortest-path distances are possible if the customized graph represents every legal directional transition and is current. Canonical shortcut unpacking is necessary for reproducible paths. Exact geometric validation remains mandatory.

**Cost and likely failure:** **High.** The hidden problem is metric multiplicity: clearance classes, widths, net-specific exclusions, bend penalties, and congestion can prevent sharing a single customization. Per-net changes during a pass can invalidate the very shortcuts intended to amortize work.

A more realistic first use is a **small exact overlay inside stable regions**, not a whole-board road-routing stack.

### 3.2 Why Arc Flags, Hub Labels, And Compressed Paths Are Lower Priority

These are useful research directions, but this report does not establish a transferable measured result for HyperRoute. Their principal transfer risk is straightforward: an index that encodes shortest paths or destination reachability under one metric may become invalid or weak when the metric changes.

A static geometry-only index can still be useful as a lower bound or connectivity certificate. But that would need to deliver something beyond the already-covered landmark and distance-field ideas. It is not automatically a new accelerator merely because it originates in road routing.

**Decision:** Put exact customized overlays in the **larger-board** category. Require measured customization amortization across actual HyperRoute metrics before committing to a substantial implementation.

## 4. Cheaper Search: Queue Engineering Before Exotic SSSP

### 4.1 Cache-Oriented Heaps And Lazy Duplicate Entries

**Primary lead:** Mo Chen, Rezaul Alam Chowdhury, Vijaya Ramachandran, David Lan Roche, and Lingling Tong, *Priority Queues and Dijkstra's Algorithm*, University of Texas at Austin technical report, 2007.

The relevant experiment is not another bucket queue. Compare a compact binary heap against modest-arity array heaps, and separately compare indexed decrease-key against insert-only updates with stale-entry rejection. The source is a practical priority-queue/Dijkstra study; no numeric HyperRoute or comparable PCB gain is established here.

**HyperRoute application - inference:** Larger heap arity shortens the parent chain and places sibling keys contiguously. Insert-only updates remove position-map maintenance but increase queue size and stale pops. Either can win or lose depending on the fraction of successful relaxations, queue size, and cache pressure.

Keep queue entries compact, with the canonical comparison keys adjacent. Preserve the exact current total order rather than allowing a new heap's incidental layout to select ties.

**Preservation:** Potentially behavior-preserving if pop order, stale-entry semantics, and budget accounting match. Changing decrease-key policy is not automatically behavior-preserving under finite budgets.

**Cost and likely failure:** **Low.** The failure mode is excessive duplicate entries or more child comparisons than the saved cache misses justify. Benchmark on recorded real search traces as well as end-to-end routing.

### 4.2 Fringe Search Trades Heap Traffic For Repeated Scanning

**Primary source:** Yngvi Bjornsson, Markus Enzenberger, Robert C. Holte, and Jonathan Schaeffer, *Fringe Search: Beating A* at Pathfinding on Game Maps*, CIG, 2005.

**Mechanism:** Threshold-based fringe processing avoids maintaining a fully ordered heap. The trade is less queue machinery versus revisiting or deferring states. Its published application is game-map pathfinding, not direction-dependent negotiated PCB routing. A trustworthy numerical benchmark/hardware figure is not supplied here.

**HyperRoute application - inference:** Test a deterministic threshold/list implementation only after profiling confirms the heap is expensive. Advance to the minimum deferred threshold rather than introducing arbitrary floating-point bands. Use the full directional state and retain reopen behavior required by the heuristic.

**Preservation:** Can be an exact search method under appropriate conditions, but its expansion order differs from binary-heap A*. Therefore its budget-limited results can differ even when completed searches have the same optimal cost.

**Cost and likely failure:** **Medium.** Nonuniform congestion and many distinct floating-point priorities can create repeated scans without enough savings. This is an experimental alternative, not an obvious upgrade.

### 4.3 Duan's Sorting-Barrier Result Does Not Answer HyperRoute's Question

**Primary source:** Ran Duan, Jiayi Mao, Xiao Mao, Xinkai Shu, and Longhui Yin, *Breaking the Sorting Barrier for Directed Single-Source Shortest Paths*, 2025 preprint.

The result is a deterministic **O(m log^(2/3) n)** algorithm for directed graphs with nonnegative real weights in the comparison-addition model. It combines Dijkstra-like and Bellman-Ford-like ideas through recursive partitioning and frontier reduction. [17]

The examined paper supplies an asymptotic result, not benchmark instances, expansion measurements, memory measurements, or hardware timings. Its stated problem is one fixed-weight SSSP computation; it does not demonstrate reuse across rip-up passes. [17]

**Why it probably fails here - inference:** HyperRoute wants one target or a relatively small target set, has a useful geometric heuristic, generates neighbors implicitly, and changes metrics repeatedly. An algorithm that improves full SSSP asymptotics can still do far more work than an early-terminating A*.

A 2025 implementation/experimental-analysis preprint was also located, but its measurements are not sufficiently established in this report to quote. That is a gap, not evidence of either practical success or failure.

**Decision:** Queue/layout experiments are usable now. Fringe Search is a controlled experiment. The sorting-barrier algorithm belongs in the speculative column, not the implementation queue.

## 5. Old Routing's Useful Lesson: Avoid Entering The Maze

### 5.1 Soukup-Style Directed Probes As A Cheap Front End

**Primary source:** J. Soukup, *Fast Maze Router*, DAC, 1978.

Soukup begins with a target-directed line search, particularly exploiting boards with open space. [9] The useful transfer is a **hybrid fast path**, not replacing weighted A* with a uniform-cost line router.

**HyperRoute case study.** Before launching a full search, enumerate a fixed, small catalogue of straight, dogleg, octilinear, and limited-via candidates. Evaluate their actual congestion, bends, vias, and clearance. On an open connection, this can replace thousands of state expansions with a handful of segment checks. On a dense connection, abandon the catalogue after a deterministic amount of work and use A*.

There are two versions. A first-feasible version changes routing policy but can remain deterministic and DRC-safe. An exact-shortest-path version may return immediately only when the candidate attains a valid lower bound; otherwise it must continue searching.

**Important negative result - inference:** Supplying an incumbent upper bound does not automatically reduce expansions in ordinary admissible A*. States whose lower bound exceeds the incumbent would generally not precede an optimal goal anyway. The larger opportunity is avoiding the search entirely, reducing generated entries, or helping bounded/failed searches - not a guaranteed branch-and-bound miracle.

**Benchmark and evidence:** This is primary historical routing literature. No defensible numerical speedup or hardware comparison for HyperRoute's weighted directional graph is established here.

**Preservation:** Pattern-first routing normally changes routes. Exact checks preserve DRC; a fixed candidate order preserves reproducibility. Do not call the result equivalent to the existing A* under finite budgets.

**Cost and likely failure:** **Low-medium.** A cheap but locally attractive route may create later congestion and increase total passes. Measure end-to-end completion, not just first-pass time.

### 5.2 Rubin-Inspired State Economy, Without Uniform-Cost Coding Assumptions

**Primary source:** Frank Rubin, *The Lee Path Connection Algorithm*, IEEE Transactions on Computers, September 1974. [15]

The actionable engineering proposal is to reconsider how much per-search state must exist and be cleared. This is an inference inspired by the older maze-routing emphasis on state economy, not a claim that Rubin's implementation directly supports modern directional congestion costs.

Use generation-stamped validity instead of clearing a whole board-sized state array per connection; allocate detailed labels for touched tiles; separate hot search fields from cold reconstruction data; and encode predecessors as local move codes where the move alphabet permits. Preserve float costs if that is the current numerical contract.

**HyperRoute case study.** At **1.3 GB resident**, an optimization that reduces the bytes touched per relaxation can help even when it removes no expansions. Conversely, a compact representation that requires expensive decoding on every neighbor can lose. Keep canonical node IDs independent of any tiling or physical reordering.

**Benchmark and evidence:** These are implementation hypotheses, not a measured result extracted from Rubin. Their value depends on HyperRoute's current representation, which was not provided in sufficient detail to claim an existing inefficiency.

**Preservation:** Usually behavior-preserving if initialization, wraparound, predecessor ties, and logical IDs remain identical.

**Cost and likely failure:** **Low-medium.** Sparse structures can add indirection, and a generation field can enlarge a tightly packed state. Profile bytes per expansion rather than assuming compression wins.

**Decision:** Recover the old strategy of doing less work and storing less state, not the old assumptions of unit-cost four-neighbor routing.

## 6. Sparse Detailed Routing And Better Multi-Pin Preparation

The strongest architectural alternative is not necessarily a new search algorithm. It is a graph with fewer irrelevant states.

| Candidate | Primary source and evidence | HyperRoute mechanism | Preservation and main failure | Estimated cost |
|---|---|---|---|---|
| **Sparse detailed-routing graph** | *Detailed Routing by Sparse Grid Graph and Minimum-Area-Captured Path Search*, ASP-DAC 2019; Dr. CU journal extension, 2020. VLSI detailed routing, not PCB | Represent useful tracks, obstacle events, pin accesses, and transitions rather than every uniform-grid cell | Changes route choices unless the graph is lossless. Sparse graph construction can miss a narrow legal route | High |
| **Pin-access precomputation** | *The Tao of PAO: Anatomy of a Pin Access Oracle for Detailed Routing*. Primary VLSI pin-access paper | Precompute static legal escape alternatives near pads and reuse them across connection searches | Must not freeze dynamic occupancy or assume IC pin rules equal PCB rules | Medium |
| **Steiner topology instead of Prim alone** | Chris Chu and Yiu-Chung Wong, *FLUTE: Fast Lookup Table Based Rectilinear Steiner Minimal Tree Algorithm for VLSI Design*, IEEE TCAD, 2008 | Reduce redundant total tree length and potentially the number/length of detailed searches | Rectilinear, obstacle-free topology is not an optimal octilinear multilayer PCB solution | Medium |

These are credible primary-source leads, but no trustworthy uniform-grid-versus-sparse-grid PCB timing, hardware result, or transferable percentage is established here. Their structural relevance is stronger than the available quantitative transfer evidence.

### Dr. CU's Sparse Graph Is An Architectural Candidate, Not A Drop-In Patch

**Proposed application - inference:** Preserve a dense local graph around pads, obstacles, and congestion hotspots; use longer connections through uncomplicated regions. Any long edge must carry the actual accumulated metric, account for bends and vias correctly, and expand into legal geometry before commit.

This differs from rejected Jump Point Search: it does not assume equal-cost symmetry. It also differs from merely choosing a coarser grid. The representation must preserve important cost changes and legal access opportunities.

The hard part is that congestion creates new relevant events. An initially sparse geometric graph may need refinement around occupied traces and changing prices. If most of the board becomes an event, the construction cost remains while the state reduction disappears.

### Pin Access May Be The Smaller, Better First Experiment

**Proposed application - inference:** Cache a deterministic set of pad escape templates indexed by pad geometry, layer, width, and clearance class. Revalidate them against dynamic traces. This avoids rediscovering identical local geometry without claiming that one escape is always globally best.

For multi-pin nets, compare Prim with a small set of deterministic alternative topologies, including a Steiner-inspired one. Score topology generation and detailed routing together. A shorter geometric tree is not useful if its junctions repeatedly force expensive maze searches.

**Decision:** Pin-access templates are a medium-sized CPU experiment. A sparse graph is a major scaling project. FLUTE is worth testing as a topology generator, not treating as a proof of fewer negotiation passes.

## 7. Deterministic Parallelism Beyond Negotiation

### 7.1 Reservations Offer A Different Conflict Model

**Primary sources:** Guy E. Blelloch, Jeremy T. Fineman, Phillip B. Gibbons, and Julian Shun, *Internally Deterministic Parallel Algorithms Can Be Fast*, PPoPP, 2012; and the *Deterministic Galois* work, ASPLOS, 2014. The former explicitly studies internally deterministic parallel algorithms. [18]

**HyperRoute application - inference:** Run a fixed batch of repair proposals against an immutable board snapshot. Each proposal identifies resources it intends to modify. Resolve conflicts using a canonical priority, then commit a deterministic compatible subset. The number of physical worker threads must not affect the batch contents, priorities, or winner set.

This is not another buffered negotiation commit scheme. The new target is the currently serial late-stage pipeline, and the useful primitive is **deterministic conflict resolution**, not opportunistic scheduling.

**Case study.** Two cleanup candidates shorten different nets but their clearance envelopes overlap. Allowing the faster worker to commit first violates the required contract. A reservation rule based on stable candidate IDs selects the same winner at one or sixteen cores. Losing candidates can be recomputed against the next snapshot in a fixed round.

**Benchmark and evidence:** The sources are peer-reviewed general parallel-algorithm research. No PCB result or transferable speedup for HyperRoute's repair phase is established here.

**Preservation:** Reproducibility is achievable by construction. Reproducing the exact current serial outcome is harder: a later candidate may depend on an earlier edit that was absent from its snapshot. It must be revalidated or recomputed in the canonical serial dependency order.

**Cost and likely failure:** **Medium-high.** Oversized resource footprints create false conflicts; undersized footprints create missed dependencies. A deterministic schedule can also waste substantial speculative work.

### 7.2 Parallel Exact Validation Is The Lower-Risk Entry Point

**Proposed application - inference:** Generate a fixed candidate set serially, then parallelize exact checks that read the same immutable geometry. Store results by candidate ID and select the winner in canonical order. No worker commits geometry.

This can preserve current behavior if the serial implementation would evaluate the same candidates and choose the first legal one. It is especially attractive when each validation consists of many independent segment-to-shape tests.

Do not parallelize floating-point accumulation in a way that changes reduction order. Boolean legality can often be reduced deterministically, but the exact checker may also return a witness, penalty, or nearest object; those outputs need defined ties.

**Cost and likely failure:** **Low-medium.** If validation is a small fraction of runtime, the gain is small. Creating tiny tasks may cost more than the checks themselves.

**Decision:** Parallel immutable exact validation is the best first late-phase parallelization. Reservations are worthwhile only after identifying substantial independent repair work and explicitly modeling its read/write dependencies.

## 8. Geometry And Hardware: Reduce Traffic Without Weakening Clearance

### 8.1 Use A Distance-Query Broad Phase, Not Merely Any Spatial Index

**Primary source:** *BVH Split Strategies for Fast Distance Queries*, Journal of Computer Graphics Techniques, volume 4, issue 1. The primary publication page is listed in References. Authorship, benchmark hardware, and a transferable numerical gain are not established here.

**HyperRoute application - inference:** Separate immutable board shapes from dynamic routed copper. Build a high-quality static hierarchy once, and use a cheaper updateable structure for changing traces. Query conservative segment bounding volumes first, then invoke the existing exact segment-to-shape checker only on surviving candidates.

A distance-query workload is not identical to ray tracing. Benchmark hierarchy quality using HyperRoute's short segments, diagonal moves, vias, clearance classes, and near-contact cases. Sort surviving object IDs before any order-sensitive decision.

**Preservation:** Potentially behavior-preserving if the broad phase has no false negatives and the authoritative checker remains unchanged. False positives cost time; false negatives violate the hard DRC constraint.

**Cost and likely failure:** **Medium.** Dynamic updates, long thin shapes, and many overlapping clearance envelopes may destroy selectivity. A general-purpose R-tree or BVH is not automatically better than a well-tuned local structure.

### 8.2 Filtered Exact Geometry Is Useful, But Shewchuk Is Not A Distance Routine

**Primary source:** Jonathan Richard Shewchuk, *Adaptive Precision Floating-Point Arithmetic and Fast Robust Geometric Predicates*, Discrete & Computational Geometry, 1997.

**Proposed application - inference:** Use cheap conservative bounds to certify clearly separated cases. Escalate uncertain cases to the authoritative exact check. For squared segment distance, the filter must bound the actual distance expression; an orientation predicate alone does not certify clearance.

This distinction matters. Robust orientation and incircle predicates solve important geometric subproblems, but they are not drop-in replacements for segment-to-capsule, segment-to-polygon, or via-to-shape distance comparisons. Nor does using integer coordinates by itself prevent overflow or make every derived rational comparison exact.

**Benchmark and evidence:** Peer-reviewed numerical-geometry foundation; no HyperRoute runtime or filter-hit-rate measurement is established here.

**Preservation:** DRC-safe only with conservative bounds and exact fallback. If replacing the existing checker changes decisions on boundary cases, it is a deterministic numerical-policy change rather than behavior-preserving acceleration.

**Cost and likely failure:** **Medium-high.** Dense routing can put many tests near the clearance threshold, precisely where filters do the least work reduction.

### 8.3 Windows-Specific Experiments Should Be Cheap And Isolated

| Experiment | Primary source | What to measure | Constraint and failure risk |
|---|---|---|---|
| **MSVC PGO and link-time optimization** | Microsoft, *Profile-guided optimizations* | End-to-end routing on held-out boards, not only training boards | Preserve numerical semantics; profile specialization may not generalize |
| **Windows large pages** | Microsoft, *Large-Page Support* and `VirtualAlloc` documentation | Translation misses, allocation success, resident working set, total runtime | Requires the documented privilege and allocation constraints; Linux's already-measured 1.14x is not a Windows prediction |
| **Hot/cold state separation and compact queue entries** | Engineering proposal, related to the queue and state-economy work above | Bytes touched per expansion, cache misses, successful relaxations | More indirection or decoding can erase the benefit |
| **Explicit SIMD on independent checks** | Engineering proposal | Exact-check throughput and total routing time | Lane-dependent early exits, reassociation, and changed numerical behavior can break equivalence |

None has a sourced HyperRoute speedup on the **9950X3D**. In particular, the already-observed failure of AVX2 auto-vectorization does not prove that explicit SIMD over independent geometry checks is useless; it also does not justify expecting a gain.

Treat CCD affinity, SMT, and cache placement as performance controls only. They must not alter logical batching or algorithm selection. No Windows BOLT/Propeller production recommendation is made here because support and benefit were not established.

**Decision:** Run PGO, layout, and Windows-large-page experiments as low-cost isolated branches. Prioritize a geometry broad phase only if exact-check profiling shows a material bottleneck.

## 9. Negotiation, Topology, Cleanup, And Pours

### 9.1 Resource Sharing Offers A Better Question Than Another History Multiplier

**Primary source leads:** *BonnRoute: Algorithms and Data Structures for Fast and Good VLSI Routing*, ACM TODAES, 2013; and *Fast Resource Sharing in VLSI Routing*, available from the University of Bonn repository.

The relevant established framework is **resource sharing / multicommodity-flow pricing**. The proposed HyperRoute transfer is to make congestion prices correspond more closely to scarce physical resources, rather than merely retuning an iteration counter. This report does not establish a defensible numerical iteration reduction or hardware benchmark from those sources.

**HyperRoute application - inference:** Investigate whether one geometric obstruction is being represented as many unrelated congested grid cells. Price a consistently defined bottleneck resource, account for a trace's actual footprint, and update prices using a deterministic schedule. This may discourage repeated rediscovery of the same impossible corridor.

The important negative result is conceptual: guarantees for fractional resource-sharing formulations do not automatically guarantee a legal integral PCB routing. Width, vias, indivisible connections, and exact clearance remain downstream constraints. Multiplicative updates also require reproducible numerical evaluation; arbitrary library exponentials are not a cross-platform contract.

**Cost and likely failure:** **High.** Resource definition can be harder than the price update. Aggressive pricing can simply move congestion or over-penalize reusable space.

### 9.2 Use Navigation-Mesh Ideas For Local Pull-Tight, Not A Wholesale Router Replacement

**Primary source:** Michael L. Cui, Daniel D. Harabor, and Alban Grastien, *Compromise-free Pathfinding on a Navigation Mesh*, IJCAI, 2017. The paper studies geometric shortest paths through convex traversable polygons. [7]

**HyperRoute case study.** A routed connection already identifies a corridor around obstacles. Hold its layer sequence and obstacle side choices fixed, then attempt to straighten or shorten the path inside that corridor. Recheck the proposed geometry exactly before commit. This can make cleanup scale with route and corridor complexity instead of launching another full-board maze search.

The source's geometric shortest-path setting is not HyperRoute's weighted directional objective. A Euclidean-shortest path may have more bends, use a more expensive congestion region, or violate an octilinear output policy. If only eight directions are legal, arbitrary-angle output must be constrained or rejected.

**Benchmark and evidence:** Peer-reviewed navigation-mesh pathfinding, not PCB routing. No transferable timing, expansion ratio, or hardware result is established here.

**Preservation:** Usually changes geometry, but can remain deterministic and DRC-safe. A fixed corridor also excludes alternative homotopy classes; it cannot prove a global optimum under the full routing objective.

**Cost and likely failure:** **Medium-high.** Maintaining valid corridors around moving copper can cost more than local grid cleanup, particularly in narrow channels.

A separate deterministic local via-removal pass is also worth considering: propose replacing a small multilayer subpath with a legal same-layer alternative, validate exactly, and accept only according to a fixed lexicographic objective. This is an engineering proposal, not a measured result attributed to the navigation-mesh paper.

### 9.3 Copper Refill Is A Separate Incremental-Geometry Problem

**Primary source:** KiCad's `zone_filler.cpp` and associated zone-filler interfaces and tests. Source URLs are listed below. No reliable refill speedup or benchmark hardware is established here.

**Proposed application - inference:** Track which changed copper and board objects can affect each zone. Refill only affected zones or conservatively affected subregions, while preserving zone-priority, connectivity, island-removal, and thermal-relief dependencies. Cache immutable obstacle geometry separately from dynamic routing changes.

The dependency caveat is substantial. A local copper edit can change connectivity or island status beyond its immediate bounding box. A thermal relief is not merely a local disk subtraction. Invalidating only the visibly edited area can leave an incorrect pour even when all new traces themselves pass DRC.

First determine whether HyperRoute actually performs refill, delegates it to KiCad, or merely exports SES. If refill is outside the measured **338-420 s** routing path, it cannot explain that runtime. It may still dominate the user's complete route-import-refill workflow.

**Preservation:** Incremental refill must match a canonical full refill, including polygon normalization and output ordering. Exact trace checks alone do not prove equivalent zones.

**Cost and likely failure:** **High** for a new incremental filler; **low** for avoiding unnecessary full refill invocations when nothing relevant changed.

**Decision:** Start cleanup research with local deterministic proposals and exact validation. Treat incremental pouring as a separate subsystem with its own full-rebuild oracle, not a free extension of the router's clearance masks.

## 10. Synthesis: What Actually Transfers To HyperRoute?

The candidates divide along three important dimensions: whether they exploit temporal repetition, geometric simplicity, or machine locality; how much preprocessing they require; and whether they preserve the current route policy.

| Strategy | Main mechanism | Best workload | Main trade-off | Evidence available here | Likely route-policy effect |
|---|---|---|---|---|---|
| **Selective LPA*** | Repair prior labels after changes | Repeated difficult connections with localized metric changes | Invalidation work and retained memory | Strong algorithmic foundation; router gain unquantified | Changes budget-limited search behavior |
| **Connection-local rip-up** | Preserve useful routed branches | Multi-pin nets with localized conflicts | Can preserve a bad topology | Direct FPGA routing mechanism [16] | Changes negotiation trajectory |
| **Exact customized overlays** | Amortize internal shortest paths | Much larger boards with reusable metrics | Customization and directional-state growth | Measured road-network research, not PCB [5] | Can preserve costs; tie policy still matters |
| **Queue/layout engineering** | Reduce traffic per expansion | Present CPU backend | Gains may be small or workload-specific | Practical source leads; HyperRoute measurement needed | Potentially behavior-preserving |
| **Pattern-first routing** | Avoid maze search on easy connections | Open regions and simple endpoints | Cheap routes can worsen later congestion | Historical routing mechanism [9] | Usually changes route selection |
| **Sparse graph/pin access** | Remove irrelevant states and repeated local geometry | Fine grids and complex pad access | Graph completeness and refinement | VLSI detailed-routing sources; PCB transfer unquantified | Usually changes available paths |
| **Deterministic late-phase parallelism** | Execute independent work concurrently | Expensive validation and repair | Conflict modeling and discarded speculation | General deterministic-parallel sources | Can preserve behavior for independent checks |
| **Local geometric cleanup** | Optimize within an existing corridor | Long zigzag routes and redundant vias | Restricted topology and objective mismatch | Navigation-mesh foundation [7] | Intentionally changes geometry |

The non-obvious tension is that the most attractive forms of reuse compete with each other. A smaller sparse graph may make fresh A* cheap enough that persistent incremental state is unnecessary. Conversely, an incremental method that keeps large directional label sets can undo the memory-locality gains of compressed state. Test them independently before combining them.

A second tension is between fewer searches and fewer negotiation passes. Pattern-first routing and branch preservation can reduce immediate work while preserving a poor global topology. Their acceptance criterion must include final completion, DRC, vias, wire length, and total expansions across all phases - not just time to the first route.

A third tension is between hardware utilization and reproducibility. A sixteen-core machine does not imply sixteen useful routing tasks. Parallel exact validation exposes genuine independent work; speculative repair manufactures work that may later be discarded. Prefer the former until measurements justify the latter.

### Ranked Shortlist: Usable Now On The CPU Backend

*Ranking is expected benefit per implementation effort, not a measured speedup forecast.*

| Rank | Experiment | Why it ranks here | Effort estimate | Most likely reason it fails |
|---|---|---|---|---|
| **1** | **Compact hot search state plus deterministic heap variants** | Low-risk way to reduce cost across the existing expansion volume; can preserve behavior | Low-medium | The dominant cost is elsewhere, or compression adds indirection |
| **2** | **Connection-local rip-up with whole-net escalation** | Directly avoids rebuilding useful routing; supported by a real FPGA routing mechanism | Medium | Preserved branches lock in poor topology |
| **3** | **Parallel exact validation in serial late phases** | Exposes independent work without changing negotiation | Low-medium | Insufficient validation work or task granularity too small |
| **4** | **Deterministic pattern/escape-template fast path** | Can eliminate searches for easy connections; inexpensive to falsify | Low-medium | More congestion later outweighs saved first-pass work |
| **5** | **Selective LPA* for expensive late-stage retries** | Targets temporal repetition without caching every connection | Medium-high | Too many effective edge costs change |
| **6** | **PGO/LTO and Windows large-page experiments** | Small implementation burden and clean isolation | Low | No meaningful instruction- or translation-side bottleneck |
| **7** | **Distance-query broad phase with unchanged exact fallback** | Potentially reduces expensive geometric checks | Medium | Exact checking is not a large runtime component, or dynamic update costs dominate |

Start ranks 1, 3, and 6 as behavior-preserving branches. Evaluate ranks 2, 4, and 5 as deterministic algorithm changes with full end-to-end quality comparisons.

### Ranked Shortlist: Worth It Mainly On Much Larger Boards

| Rank | Experiment | Scaling opportunity | Required go/no-go evidence |
|---|---|---|---|
| **1** | **Hybrid sparse detailed-routing graph** | Prevent uniform-grid state growth from dominating memory and expansions | Large reduction in visited directional states without lost routability |
| **2** | **Exact local overlays / CCH-inspired customization** | Amortize regional searches across many connections | Customization plus queries beats fresh A* under actual metric multiplicity |
| **3** | **Deterministic reservation-based repair rounds** | Expose more independent work in a large late-stage backlog | Useful committed work substantially exceeds discarded speculative work |
| **4** | **Broader persistent incremental-search cache** | Reuse repeatedly expensive searches | Changed-transition fraction and retained bytes remain controlled |
| **5** | **Incremental pour refill** | Avoid repeated large polygon operations in the complete workflow | Refill is a material cost and incremental output matches full refill |

These are architectural projects. Their additional state and preprocessing are harder to amortize on the present **1,458-connection** workload.

### Ranked Shortlist: Speculative Or Not Yet Justified

| Rank | Candidate | Why it remains speculative |
|---|---|---|
| **1** | **Fringe Search** | Plausible queue savings, but nonuniform floating-point priorities may cause excessive rescanning |
| **2** | **Resource-sharing redesign of congestion prices** | Strong conceptual fit, but resource definition and integral legality are unresolved |
| **3** | **Navigation-mesh / homotopy-corridor cleanup** | Promising for local shortening, but weighted octilinear multilayer routing is a different objective |
| **4** | **Duan et al. SSSP as the main search engine** | Full-SSSP asymptotics do not establish an advantage over implicit, target-directed A* |
| **5** | **Hub labels, compressed path databases, learned admissible components** | No verified runtime benefit under HyperRoute's changing directional metrics is established here |

**Bottom line:** The best next work is not another broad parallel router. It is a sequence of small CPU experiments that attack repeated construction, repeated local geometry, and bytes touched per expansion, followed by a selective incremental-search prototype. Sparse graphs and exact overlays are the larger-board strategy. The famous theoretical and game-pathfinding techniques should earn their place through workload-specific measurements rather than reputation.

## References

Primary sources and implementation references used above are listed below. Where a benchmark or hardware configuration is marked unquantified in the report, the URL is a research lead rather than support for a numerical gain.

### Incremental Search And FPGA Routing

- Sven Koenig, Maxim Likhachev, and David Furcy. *Lifelong Planning A\**. Artificial Intelligence, 2004. https://www.cs.cmu.edu/~maxim/files/aij04.pdf
- Sven Koenig and Maxim Likhachev. *D* Lite*. AAAI, 2002. https://cdn.aaai.org/AAAI/2002/AAAI02-072.pdf
- Yun Zhou, Dries Vercruyce, and Dirk Stroobandt. *Accelerating FPGA Routing Through Algorithmic Enhancements and Connection-aware Parallelization*. ACM TRETS, 2020. https://dl.acm.org/doi/fullHtml/10.1145/3406959

### Changing-Metric Planning And Search Engineering

- Daniel Delling, Andrew V. Goldberg, Thomas Pajor, and Renato F. Werneck. *Customizable Route Planning*. SEA, 2011. https://link.springer.com/chapter/10.1007/978-3-642-20662-7_32
- Valentin Buchhold, Dorothea Wagner, Tim Zeitz, and Michael Zündorf. *Customizable Contraction Hierarchies with Turn Costs*. ATMOS, 2020. https://drops.dagstuhl.de/storage/01oasics/oasics-vol085-atmos2020/OASIcs.ATMOS.2020.9/OASIcs.ATMOS.2020.9.pdf
- Mo Chen, Rezaul Alam Chowdhury, Vijaya Ramachandran, David Lan Roche, and Lingling Tong. *Priority Queues and Dijkstra's Algorithm*. Technical report, 2007. https://www3.cs.stonybrook.edu/~rezaul/papers/TR-07-54.html
- Yngvi Bjornsson, Markus Enzenberger, Robert C. Holte, and Jonathan Schaeffer. *Fringe Search: Beating A* at Pathfinding on Game Maps*. CIG, 2005. https://webdocs.cs.ualberta.ca/~games/pathfind/publications/cig2005.pdf
- Ran Duan, Jiayi Mao, Xiao Mao, Xinkai Shu, and Longhui Yin. *Breaking the Sorting Barrier for Directed Single-Source Shortest Paths*. 2025. https://arxiv.org/pdf/2504.17033
- *Implementation and Brief Experimental Analysis of the Duan et al. (2025) Algorithm for Single-Source Shortest Paths*. 2025 preprint; measurements not relied upon here. https://arxiv.org/abs/2511.03007

### Historical Routing And VLSI Structure

- J. Soukup. *Fast Maze Router*. DAC, 1978. https://janders.eecg.utoronto.ca/1387/readings/soukup.pdf
- Frank Rubin. *The Lee Path Connection Algorithm*. IEEE Transactions on Computers, 1974. http://www.itseng.org/research/papers/topics/VLSI_Physical_Design_Automation/Routing/Global_Routing/A-star_Search/%5BRubin-1974%5D-IEEE_T_Comp.pdf
- *Detailed Routing by Sparse Grid Graph and Minimum-Area-Captured Path Search*. ASP-DAC, 2019. https://dl.acm.org/doi/10.1145/3287624.3287678
- *Dr. CU: Detailed Routing by Sparse Grid Graph and Minimum-Area-Captured Path Search*. Journal extension, 2020. https://chengengjie.github.io/papers/J3-TCAD20-DrCU.pdf
- *The Tao of PAO: Anatomy of a Pin Access Oracle for Detailed Routing*. https://vlsicad.ucsd.edu/Publications/Conferences/377/c377.pdf
- Chris Chu and Yiu-Chung Wong. *FLUTE: Fast Lookup Table Based Rectilinear Steiner Minimal Tree Algorithm for VLSI Design*. IEEE TCAD, 2008. https://vlsicad.eecs.umich.edu/BK/Slots/cache/home.eng.iastate.edu/~cnchu/pubs/j29.pdf
- *BonnRoute: Algorithms and Data Structures for Fast and Good VLSI Routing*. ACM TODAES, 2013. https://dl.acm.org/doi/10.1145/2442087.2442103
- *Fast Resource Sharing in VLSI Routing*. University of Bonn repository. https://bonndoc.ulb.uni-bonn.de/xmlui/handle/20.500.11811/4503?locale-attribute=en

### Determinism, Geometry, And Post-Route Work

- Guy E. Blelloch, Jeremy T. Fineman, Phillip B. Gibbons, and Julian Shun. *Internally Deterministic Parallel Algorithms Can Be Fast*. PPoPP, 2012. https://people.csail.mit.edu/jshun/determ.pdf
- *Deterministic Galois*. ASPLOS, 2014. https://dl.acm.org/doi/10.1145/2541940.2541964
- *BVH Split Strategies for Fast Distance Queries*. Journal of Computer Graphics Techniques, 4(1). https://jcgt.org/published/0004/01/01/
- Jonathan Richard Shewchuk. *Adaptive Precision Floating-Point Arithmetic and Fast Robust Geometric Predicates*. Discrete & Computational Geometry, 1997. https://link.springer.com/article/10.1007/PL00009321
- Michael L. Cui, Daniel D. Harabor, and Alban Grastien. *Compromise-free Pathfinding on a Navigation Mesh*. IJCAI, 2017. https://ijcai.org/proceedings/2017/0070.pdf
- KiCad. *Zone filler source*. https://docs.kicad.org/doxygen/zone__filler_8cpp_source.html
- KiCad. *Zone filler interfaces*. https://docs.kicad.org/doxygen/zone__filler_8h_source.html

### Windows Toolchain And Memory

- Microsoft. *Profile-guided optimizations*. https://learn.microsoft.com/en-us/cpp/build/profile-guided-optimizations?view=msvc-170
- Microsoft. *Large-Page Support*. https://learn.microsoft.com/en-us/windows/win32/memory/large-page-support
- Microsoft. *VirtualAlloc*. https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc
- Microsoft. *Specify floating-point behavior*. https://learn.microsoft.com/en-us/cpp/build/reference/fp-specify-floating-point-behavior?view=msvc-170

## References

1. *Profile-guided optimizations | Microsoft Learn*. https://learn.microsoft.com/en-us/cpp/build/profile-guided-optimizations?view=msvc-170
2. *Customizable Route Planning | Springer Nature Link*. https://link.springer.com/chapter/10.1007/978-3-642-20662-7_32
3. *3D LineExplore: a 3D line exploration method for multi-layer PCB geometric routing | Scientific Reports*. https://www.nature.com/articles/s41598-026-36925-0
4. *Large-Page Support - Win32 apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/win32/memory/large-page-support
5. *Customizable Contraction Hierarchies with Turn Costs*. https://drops.dagstuhl.de/storage/01oasics/oasics-vol085-atmos2020/OASIcs.ATMOS.2020.9/OASIcs.ATMOS.2020.9.pdf
6. *BVH Split Strategies for Fast Distance Queries (JCGT)*. https://jcgt.org/published/0004/01/01/
7. *Compromise-free Pathfinding on a Navigation Mesh*. https://ijcai.org/proceedings/2017/0070.pdf
8. *Deterministic galois | Proceedings of the 19th international conference on Architectural support for programming languages and operating systems*. https://dl.acm.org/doi/10.1145/2541940.2541964
9. *janders.eecg.utoronto.ca*. https://janders.eecg.utoronto.ca/1387/readings/soukup.pdf
10. * RWRoute: An Open-source Timing-driven Router for Commercial FPGAs *. https://www.rapidwright.io/docs/_downloads/a3aeca9038a100f1e99694c5819c4a8a/RWRoute_final_submitted.pdf
11. *The Tao of PAO: Anatomy of a Pin Access Oracle for Detailed Routing*. https://vlsicad.ucsd.edu/Publications/Conferences/377/c377.pdf
12. *Detailed routing by sparse grid graph and minimum-area-captured path search | Proceedings of the 24th Asia and South Pacific Design Automation Conference*. https://dl.acm.org/doi/10.1145/3287624.3287678
13. *CRoute: A Fast High-quality Timing-driven Connection-based FPGA Router*. https://backoffice.biblio.ugent.be/download/8640095/8640096
14. *Implementation and Brief Experimental Analysis of the Duan et al. (2025) Algorithm for Single-Source Shortest Paths*. https://arxiv.org/abs/2511.03007
15. *Algorithm*. http://www.itseng.org/research/papers/topics/VLSI_Physical_Design_Automation/Routing/Global_Routing/A-star_Search/%5BRubin-1974%5D-IEEE_T_Comp.pdf
16. *Accelerating FPGA Routing Through Algorithmic Enhancements and Connection-aware Parallelization*. https://dl.acm.org/doi/fullHtml/10.1145/3406959
17. *Breaking the Sorting Barrier for Directed Single-Source Shortest Paths*. https://arxiv.org/pdf/2504.17033
18. *Internally Deterministic Parallel Algorithms Can Be Fast*. https://people.csail.mit.edu/jshun/determ.pdf
