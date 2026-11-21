# HyperRoute Follow-Up: Measured Gains and Transfer Limits

## Executive Summary

- **Deterministic Inner-Search Parallelism Has Direct Routing Evidence**: Moctar, Stojilovic, and Brisk report **3.67x average speedup with eight threads** for deterministic maze expansion, versus **1.84x** for deterministic parallel routing of multiple signals. -> Test parallelism inside a large search before investing further in inter-net batching. These are FPGA results, not PCB predictions. [3]
- **Determinism Has A Measurable Price**: The same experiment reports **5.46x** for non-deterministic maze expansion, versus **3.67x** deterministically. -> Treat reproducibility overhead as an explicit benchmark dimension rather than assuming that a fast parallel queue will preserve routing behavior. [3]
- **Hash-Distributed A* Provides A Useful Ceiling, Not A Drop-In Design**: Kishimoto, Fukunaga, and Botea report speedups **up to 6.6 on an eight-core workstation**. -> Use HDA* as evidence that individual searches can scale, but not as evidence of byte-identical paths or expansion-budget behavior. [1]
- **Obstacle-Aware Heuristics Can Remove Substantial Search Work**: Sturtevant and colleagues report **21,686 average expansions** with octile distance versus **3,440** with ten canonical states on their room-map experiment. -> Measure whether static-obstacle detours dominate HyperRoute's expansions before allocating a large heuristic database. [5]
- **Heuristic Strength And Memory Traffic Must Be Judged Together**: The same experiment uses approximately **2 million entries** for ten canonical states and **26 million** for 125. -> Optimize total query time, not heuristic accuracy alone. [5]
- **The Remaining Requested Speedups Are Not Established Here**: The available numerical evidence does not support a complete five-way, evidence-backed ranking covering FPGA convergence, Windows memory engineering, learned ordering, and post-route optimization. -> Treat the unquantified candidates below as experiments, not published speedup claims.

**Scope and limitation.** This follow-up is dated **21 November 2026**, as requested. It supplies the numerical findings that were actually recovered from full papers and explicitly identifies the substantial gaps. It is not a complete numerical survey of A-G. In particular, I cannot responsibly quote unrecovered contest scores, convergence tables, Windows gains, or CUGR2 speedups.

All HyperRoute implementation proposals and falsification tests below are engineering judgments. They are not claims made by the cited authors. None of the published speedups should be interpreted as an expected HyperRoute speedup.

## A. FPGA Engineering: Separate Missing Ablations From Overall Speedups

### CRoute and RWRoute: the requested numerical attribution remains unresolved

The full CRoute and RWRoute manuscripts were opened, rather than relying solely on abstracts. Their identities are clear: CRoute is by **Dries Vercruyce, Elias Vansteenkiste, and Dirk Stroobandt**; RWRoute is by **Yun Zhou, Pongstorn Maidee, Chris Lavin, Alireza Kaviani, and Dirk Stroobandt**. [4][9]

However, I do not have a sufficiently recovered numerical table here to quote their overall runtime results, iteration counts, hardware, or an isolated keep-legal-connections ablation. **An overall router speedup must not be presented as the speedup attributable to partial rip-up.** That would confuse a bundle of changes with a controlled experiment.

For HyperRoute, the useful experiment is narrower than porting either router: record, per negotiation pass, the number of connections searched, the number retained, expansions per searched connection, and the number of subsequent repair searches. Keeping more connections is beneficial only if it reduces total search work through the endgame, rather than shifting work into repair.

A deterministic implementation can process dirty connections in a canonical order and retain the exact commit-time geometric checks. It will generally change routes relative to the current algorithm; that is different from violating the requirement that the *new* algorithm produce the same output across thread counts and platforms. The likely failure is that legal but strategically poor connections remain frozen and prevent congestion from resolving.

### Requested FPGA measurements not recovered

| Requested item | Numerical evidence available in this answer | Consequence for HyperRoute |
|---|---|---|
| CRoute partial rip-up | No isolated work-saving figure recovered | Do not assign it an advertised speedup |
| VTR 8 incremental routing and lookahead maps | Requested component measurements not recovered | Separate search savings from preprocessing cost |
| VTR 8 binary-search-free minimum channel width | Requested runtime figure not recovered | Minimum-width architecture exploration is not the same task as routing one fixed PCB |
| RWRoute | Full manuscript identified; numerical results not recovered sufficiently for quotation | Do not infer a PCB speedup from its overall comparison |
| Corolla GPU router | Full experimental results not recovered | No supported GPU-to-CPU transfer claim |
| FPGA24 contest winners | Winner identities, scores, hardware, and published tricks not recovered sufficiently | No defensible ranking or attribution supplied |
| History/present-cost schedules | No controlled iteration-reduction result recovered | Benchmark schedules as convergence changes, not free optimizations |
| Congestion lookahead, bounding-box growth, high fanout | No isolated numerical ablations recovered | Measure each independently |

The decision-ready distinction is **work eliminated versus work deferred**. For all these candidates, total expansions and final completion matter more than the number of connections skipped in an intermediate pass.

## B. Negotiation As Optimization: No Unsupported Iteration Claims

The requested numerical comparison of **Lagrangian relaxation/subgradient methods, Garg-Konemann/Fleischer multiplicative weights, Mueller-Radke-Vygen resource sharing, BonnRoute, NCTU-GR 2.0, NTHU-Route 2.0, and CUGR2** is not established by the evidence recovered here. I therefore cannot quote measured iteration reductions or a DAG-DP speedup for those systems.

There is nevertheless an important implementation distinction to preserve when evaluating them. As an engineering proposal, a congestion-price update can change the sequence of routes explored without changing the exact clearance checker. By contrast, replacing a general search with a restricted pattern family changes which paths are available. Those are different interventions and need different falsification tests.

For a price-schedule experiment, retain a canonical update order and compare total expansions, unresolved conflicts, completed connections, vias, and wire length at the same expansion budget. A lower pass count with more expensive searches is not a runtime improvement. Likewise, a schedule that finishes earlier only because it accepts worse completion is not an equivalent result.

For pattern-DP, use the restricted solution as a candidate route or upper bound, with a general-search fallback. Exact geometric validation protects DRC legality; it does **not** prove that the restricted pattern family contains the cheapest path under changing congestion and direction-dependent bend costs.

**RUDY, probabilistic congestion estimation, and ML-seeded history costs:** no measured end-to-end runtime improvement was recovered here. Fixed placement makes precomputation an interesting experiment, but that is a transfer hypothesis, not evidence. A prediction can also make routing slower by encouraging many nets to choose the same apparently cheap corridor.

**Decision:** Do not select a new negotiation schedule from an iteration-count claim unless the experiment also reports total search work and final routing quality. This answer does not supply the missing controlled comparison.

## C. Parallel Search: The Strongest Recovered Routing Evidence

### Case study: deterministic Galois favors maze expansion over signal parallelism

Moctar, Stojilovic, and Brisk implement VPR's routability-driven router using Galois and compare routing multiple signals in parallel with parallelizing maze expansion within a signal. Their experiments use **VPR 5.0**, **ten of the largest IWLS 2005 circuits**, and channel width **W = 1.4 x W_min**; legal solutions are obtained in the experiments. [3]

The paper reports experiments with **1, 2, 4, and 8 threads**, on hardware described as **eight Intel Xeon E5540 processors at 2.53 GHz with 40 GB shared memory**. The baseline is the unmodified sequential VPR routability-driven router. [3]

| Execution strategy | Eight-thread average speedup over sequential VPR | What it establishes |
|---|---:|---|
| Deterministic Signal Router | **1.84x** | Inter-signal parallelism can be limited even with a deterministic runtime |
| Deterministic Maze Expansion | **3.67x** | Inner-search parallelism can outperform signal-level parallelism |
| Non-deterministic Signal Router | **2.67x** | Reproducibility has a measurable cost in this implementation |
| Non-deterministic Maze Expansion | **5.46x** | Removing determinism improves scaling, but breaks the relevant reproducibility requirement |

All four measurements are the paper's reported averages, not HyperRoute estimates. [3] They support an inner-search prototype, not a prediction of similar scaling on a Ryzen 9950X3D.

The paper's determinism requirements include reading the correct present-congestion cost and discovering each vertex through the same parent regardless of thread count. It reports deterministic maze expansion as **18% slower** than its non-deterministic counterpart with two threads and **33% slower** with eight. [3] The authors identify routing-tree locks, undo lists, conflict resolution, and load imbalance as problems for signal-level execution; iteration coalescing helps maze expansion reduce shared-structure access. [3]

**HyperRoute implication:** This is more directly relevant than a generic parallel-priority-queue throughput benchmark. But preserving parents across thread counts is still not proof of byte-identical output across operating systems, floating-point environments, or standard libraries. A port would need a canonical relaxation order, canonical tie handling, and deterministic budget accounting. Implementation cost is high; the likely failure is synchronization and extra work overwhelming the benefit on relatively short searches.

### Case study: HDA* scales, but solves a weaker reproducibility problem

Kishimoto, Fukunaga, and Botea's HDA* gives each worker its own open and closed lists, assigns states to owners by hashing, and exchanges generated states asynchronously. The implementation uses **MPI with a separate OS process per execution thread**. [1]

Their reported speedup is **up to 6.6 on a standard eight-core workstation**. Larger experiments reach **2,400 cores and 10.5 TB aggregate RAM** for planning problems. [1] These are search/planning measurements, not routing results. The paper also identifies growing search overhead and reduced efficiency when resources greatly exceed the minimum needed. [1]

For HyperRoute, asynchronous ownership is not enough: the order in which messages arrive can change which equal-cost parent wins and which work fits inside an expansion budget. Making the execution bulk-synchronous with deterministic merges is a possible redesign, but its performance is unmeasured here.

**Other requested parallel evidence:** PBNF, delta-stepping variants, deterministic priority queues, Gort-Anderson, Shen-Luo, ParaLaR, Dr.CU deterministic scaling, TritonRoute thread scaling, and shared-tree multi-target search were not recovered sufficiently for numerical quotation. In particular, a shortest-distance guarantee must not be confused with identical selected paths or identical budget-limited output.

## D. MAPF: Preserve Static Copper Occupancy In Any Transfer

The full **LaCAM** paper and Okumura's **Improving LaCAM for Scalable Eventually Optimal Multi-Agent Pathfinding** were opened. The former presents LaCAM as a complete MAPF algorithm; the latter extends LaCAM, whose lazy successor generation reduces planning effort. [7][2] Exact agent-count, runtime, and hardware tables were not recovered sufficiently here to quote them.

Consequently, this answer does not substantiate the requested numerical comparison of **PIBT, LaCAM/LaCAM*, prioritized restarts, windowed planning, or rolling-horizon collision resolution**. Nor does it establish a measured application of those methods to wire or pipe routing.

The critical transfer issue is a modeling one. In a proposed PCB adaptation, a completed wire occupies its entire geometric route simultaneously. A schedule in which moving agents use a location at different times does not establish that the corresponding copper traces can coexist. Therefore, agent-throughput results would not by themselves demonstrate PCB routability or DRC safety.

A plausible experiment is to borrow priority inheritance as a deterministic *repair-selection policy*: a blocked connection requests reconsideration of the connection obstructing it, with bounded backtracking and canonical tie rules. This is an engineering proposal, not a recovered measured wire-routing result. Its likely failure is a large dependency cascade; the falsification metric is total rerouted connections and expansions, including all backtracking, versus the existing repair policy.

**Decision:** Treat MAPF as a source of scheduling ideas, not as evidence that thousands of simultaneously moving agents imply thousands of cheaply routable PCB connections.

## E. Windows And Cache Engineering: The Requested Evidence Is Missing

No defensible numerical result was recovered here for **Windows large pages on graph/search workloads, Morton/Hilbert grid-search layouts, software-prefetched A*/Dijkstra, pathfinding SoA versus AoS, 9950X3D pointer chasing, mimalloc/snmalloc on Windows, MSVC PGO on search-heavy code, or clang-cl versus MSVC**.

The search identified Green, Dukhan, and Vuduc's *Branch-Avoiding Graph Algorithms*, but the full experimental evidence was not recovered for this report. It would be inappropriate to substitute an unrelated graph-kernel speedup for an A* result, or a Linux allocator benchmark for a Windows claim.

For HyperRoute, my proposed evaluation is a representation-only experiment: preserve the exact expansion sequence while changing the node-state layout or allocation strategy. Measure wall time, expansions, peak resident memory, and output hash. This isolates cheaper expansions from a changed algorithm.

A particularly important control is logical node identity. If a Morton layout also changes the node index used for tie breaking, a runtime change can no longer be attributed purely to locality. Keep a stable logical ID independent of the physical address. Similarly, any compiler comparison needs the same arithmetic and contraction policy; compiler-induced output changes fail the stated constraint even if the runtime improves.

**Decision:** These remain potentially inexpensive experiments, but this answer supplies no external percentage gain for them. The earlier Linux huge-page result must not be relabeled as Windows evidence.

## F. Exact Heuristics: A Quantified Benefit With A Changing-Cost Trap

### Case study: true-distance heuristics reduce room-map expansions

In *Memory-Based Heuristics for Explicit State Spaces*, Sturtevant, Felner, Barrer, Schaeffer, and Burch introduce **true-distance heuristics**, including differential and canonical heuristics, for explicit undirected state spaces. The proposed heuristics are admissible; the paper notes that its proof is omitted for space. [5]

Their room-map experiment uses a **512 x 512** map containing **206,720 states**, averages **640 problems**, and selects solution lengths between **256 and 512**. Octile distance expands **21,686 nodes on average**; ten canonical states reduce that to **3,440**. [5]

| Configuration in the reported room-map experiment | Stored heuristic entries | Average heuristic value |
|---|---:|---:|
| Octile distance | No canonical-distance table | **306.83** |
| Ten canonical states | Approximately **2 million** | **370.34** |
| 125 canonical states | Approximately **26 million** | **382.04** |
| Full all-pairs reference | Approximately **21 billion** | **384.59** |

These are the source's reported figures. [5] The table shows diminishing heuristic-strength returns from substantially more storage; it does not establish the fastest configuration for HyperRoute. Hardware was not recovered here, so no runtime portability claim follows.

The genuinely important HyperRoute adaptation is **not another description of ALT**. It is deciding which preprocessing remains a valid lower bound while negotiated costs change. As an engineering design, build a lower-bound graph whose edges never cost more than the corresponding actual move, and omit nonnegative congestion, bend, or via penalties where necessary. Prove admissibility for that relaxation before using its distances.

There is a subtle trap: an old differential-distance table is not automatically safe merely because current edge costs are larger. Taking an absolute difference between two distances does not preserve arbitrary componentwise lower-bound substitutions. A sound implementation should derive the heuristic from a fixed, valid relaxed metric, rather than assuming that stale negotiated-distance tables remain admissible.

**Failure mode and cost:** Preprocessing and random table loads may outweigh the saved expansions, particularly when searches are local. Memory and preprocessing cost are moderate to high. Exact DRC remains the responsibility of the existing geometric checker; admissibility is a separate property.

**Other requested exact/learned components:** no sufficiently recovered runtime measurements are available here for additive pattern databases in PCB grids, gateway/portal heuristics, compressed differential heuristics, learned admissible heuristics, or ML net ordering. Bounded-suboptimal focal search also does not satisfy an exact shortest-path requirement merely by having a bound; an exact final certification phase would need to be included in its measured cost.

## G. Post-Route Optimization: No Runtime Claim Without The Correct Objective

The full **Lazy Theta*: Any-Angle Path Planning and Path Length Analysis in 3D**, by Alex Nash, Sven Koenig, and Craig Tovey, and **Euclidean Distance-Optimal Post-processing of Grid-Based Paths**, by Guru Koushik Senthil Kumar, Sandip Aine, and Maxim Likhachev, were opened. [6][8] Their detailed numerical tables were not recovered sufficiently here for quotation.

Accordingly, this answer does not establish the requested runtime comparison for **Theta*, Lazy Theta*, Anya, string pulling/funnel, or classical constrained/unconstrained via minimization**. It also does not establish production-router wire-length or bend-reduction timings. No complexity bound is being substituted for an empirical runtime.

For HyperRoute, a useful controlled experiment would be deterministic shortcutting of a completed connection, considering candidate shortcuts in a canonical order and accepting only after exact geometric validation and evaluation of the full intended objective. A shorter Euclidean path is not necessarily cheaper when bend penalties, layer changes, and via costs matter.

This is especially important for via reduction: deleting a via is not a local improvement if it forces another route into a larger detour or violates a layer-specific clearance. Restrict an initial prototype to edits whose affected geometry and objective can be checked exactly. The likely failure is that geometric query cost dominates, or that the safe candidate set removes too little work to matter.

**Decision:** Benchmark post-route cleanup against cleanup itself, not against total routing time alone. A large cleanup speedup can still have little end-to-end impact if cleanup is a small share of runtime.

## Synthesis

The recovered evidence exposes three different optimization targets, with different risks:

| Strategy | Mechanism | Evidence scope | Principal trade-off | Determinism requirement |
|---|---|---|---|---|
| True-distance heuristic | Avoid expansions | Quantified game-map experiment | Database construction and memory traffic | Canonical preprocessing and valid changing-cost lower bound |
| Deterministic inner-search parallelism | Execute search work concurrently | Quantified FPGA routing experiment | Synchronization, undo/conflict overhead | Canonical parents, relaxation ordering, and budget accounting |
| HDA*-style distribution | Distribute open/closed ownership | Quantified planning experiments | Communication and extra expansions | Requires redesign beyond asynchronous message passing |
| Keep-legal-connections policy | Avoid repeated connection searches | Numerical attribution missing here | Can defer congestion resolution into repair | Canonical dirty set and commit order |
| Post-route shortcutting | Replace expensive cleanup searches | Requested timings missing here | Geometry-query cost and objective mismatch | Canonical candidate order and exact validation |

The non-obvious tension is that the first and second approaches can undermine each other's payoff: a stronger heuristic can leave too little work per search to amortize parallel synchronization. Conversely, parallel search can spend more memory bandwidth on the same tables that make a serial heuristic effective. Measure their combination rather than multiplying their separately measured speedups.

There is a second distinction between **exact costs**, **legal copper**, and **reproducible output**. An algorithm can preserve shortest-path distance while choosing a different equal-cost path; it can produce legal routes while changing negotiation convergence; and it can be deterministic across thread counts without being byte-identical across platforms. Each requirement needs its own test.

### Five ranked experiments and their falsification measurements

Only the first two have quantified external support in this answer. The remaining three are lower-confidence candidates, not an invented evidence-backed ranking.

| Rank | Experiment | Supporting measurement or evidence status | Implementation cost | Measurement that falsifies its HyperRoute value |
|---:|---|---|---|---|
| **1** | Fixed relaxed-metric, obstacle-aware heuristic | **21,686 -> 3,440 average expansions** in the cited room-map experiment [5] | Moderate to high | Preprocessing plus total routing time fails to decrease, or any heuristic value exceeds the true remaining cost on exact test instances |
| **2** | Deterministic maze-expansion prototype | **3.67x average at eight threads** in the cited FPGA experiment [3] | High | Total routing time fails to improve after synchronization/extra work, or output differs across thread counts/platforms |
| **3** | Connection-retention ablation through the entire endgame | No isolated published saving recovered here | Moderate | Fewer negotiation searches are offset by equal or greater total expansions, repair time, or incomplete connections |
| **4** | Representation-only node-state/cache experiment | Requested Windows/search percentages not established here | Low to moderate | Same expansion sequence and output, but no repeatable end-to-end runtime reduction |
| **5** | Exact deterministic shortcutting in cleanup | Full papers identified; requested timing evidence not established here | Moderate | Exact-check time exceeds saved cleanup work, or full-objective quality/completion worsens |

For every row, a new DRC violation or cross-platform output mismatch is an immediate rejection, independent of speed. Timing is an evaluation metric only; algorithmic stopping and fallback decisions must continue to use deterministic work budgets.

**Bottom line:** The strongest numerical follow-up finding is the contrast between **3.67x deterministic inner-search scaling** and **1.84x deterministic signal-level scaling** in an actual FPGA router. [3] The strongest work-elimination figure recovered is the room-map heuristic expansion reduction. [5] The requested convergence, contest, Windows, MAPF, learned-routing, and via-minimization numerical survey remains incomplete; those gaps should not be filled with plausible-looking speedups.

## References

1. *Evaluation of a Simple, Scalable, Parallel Best-First Search Strategy*. https://arxiv.org/html/1201.3204v2
2. *Improving LaCAM for Scalable Eventually Optimal Multi-Agent Pathfinding*. https://ijcai.org/proceedings/2023/0028.pdf
3. *Deterministic Parallel Routing for FPGAs based on Galois Parallel Execution Model*. https://infoscience.epfl.ch/server/api/core/bitstreams/76527363-19d6-49de-bb45-5bf2ce7a6236/content
4. *CRoute: A Fast High-quality Timing-driven Connection-based FPGA Router*. https://backoffice.biblio.ugent.be/download/8640095/8640096
5. *Memory-Based Heuristics for Explicit State Spaces*. https://ijcai.org/Proceedings/09/Papers/107.pdf
6. *Nash.dvi*. http://idm-lab.org/bib/abstracts/papers/aaai10b.pdf
7. *LaCAM: Search-Based Algorithm for Quick Multi-Agent Pathfinding*. https://ojs.aaai.org/index.php/AAAI/article/download/26377/26149
8. *Euclidean Distance-Optimal Post-processing of Grid-Based Paths*. https://ojs.aaai.org/index.php/ICAPS/article/download/19816/19575/23829
9. * RWRoute: An Open-source Timing-driven Router for Commercial FPGAs *. https://www.rapidwright.io/docs/_downloads/a3aeca9038a100f1e99694c5819c4a8a/RWRoute_final_submitted.pdf
