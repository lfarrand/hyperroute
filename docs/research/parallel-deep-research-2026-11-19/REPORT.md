# Routing Research Priorities for KiCad HyperRoute

## Executive Summary

- **Deterministic Batches Are the Best First Bet**: ParaDRo reports an average 5.4x speedup on 8 threads, with LU32PEEng as an example, by spatial partitioning and deterministic scheduling; prototype stable, conflict-free batches, but treat FPGA results as a hypothesis, not a PCB speedup forecast. [2]
- **Do Not Confuse Parallel Routing With Determinism**: The 2024 commercial-FPGA RPTT/HUS router reports roughly 2x faster routing than serial RWRoute and improved wirelength in most cases, but its paper does not establish thread-count-invariant output; borrow partitioning and congestion updates, then prove deterministic commits separately. [40]
- **Parallelize the Expensive Search Carefully**: MultiQueue FPGA routing reports 13.2x speedup with 12 threads on Titan benchmarks for A* under fixed-channel-width routing; relaxed priority order can change exploration and tie resolution, so use only behind a deterministic mode or as a path-generation accelerator with canonical selection.
- **Treat Clearance as Geometry, Not a Per-Neighbor Tax**: A 2025 PCB A* paper proposes frontier checking for complex clearances and arbitrary wire widths, and reports qualitative improvements in routability, length, and runtime, but the accessible paper record gives no numerical effect or O(1) guarantee; this is the closest match to the 10x high-voltage-net bottleneck.
- **Bound Multi-Net Repair to a Conflict Region**: PCB conflict-based search on Delaunay meshes is published in 2025, while SAT-based simultaneous rip-up has an older VLSI precedent; neither source record here provides PCB-scale runtime numbers or open code. Start with bounded candidate-path selection, not global exact solving. [1]
- **Incremental Routing Has a Strong Concept, Weak Modern PCB Evidence**: FPGA bump-and-refit rearranges only portions of existing routes to fit new or changed nets, but the available record gives no benchmark result; map that idea to local, transactionally committed PCB ECOs and preserve untouched geometry exactly.
- **Use Escape and Hierarchy Before More Maze Search**: PCB-specific work includes simultaneous hierarchical routing evaluated on seven commercial boards, ordered escape methods, and MCTS polygon-zone global routing; reported improvements are promising but unevenly documented and mostly lack code/licensing evidence. [39][10]
- **Keep GPU Work as a Measured Experiment, Not a Roadmap Assumption**: VLSI GAMER reports 2.7x overall against CUGR, with 2.59x for fine-grained maze routing; a 2026 GPU sweep spike reports 7.4x-12.6x over CPU for a Dijkstra workload, but does not establish full detailed-router completion or quality gains. [9]
- **Adopt KiCad-Native Benchmarking With License Provenance**: PCBench contains 164 boards under an MIT repository license, PCBWorld-Bench supplies native `.kicad_pcb` datasets and engine-checked metrics, and a separate 13-board set claims 100% completion and zero native DRC violations; board-level upstream licenses still need separate tracking. [18]

## 1. Deterministic Negotiated Congestion and Net Batching

The strongest cross-domain match for HyperRoute's batch size of 1.4 nets is ParaDRo, a 2018 FPGA router. It extracts parallelism by spatially partitioning routing resources, decomposing multi-sink nets into single-sink connections to reduce bounding-box overlap, and scheduling nets within a partition while guaranteeing determinism. It reports an average 5.4x speedup on 8 threads; LU32PEEng is identified as an example, though the accessible evidence does not expose the complete benchmark suite or quality tradeoff. The project record does not specify an open-source license. [2]

SPRoute2.0 offers a related deterministic bulk-synchronous pattern: partition the netlist into batches, route all nets in a batch against the usage state from the previous batch, then publish batch-local usage for the next stage. This is architecturally compatible with thread-count-invariant execution, but the available source excerpt gives no measured performance or license.

A newer 2024 FPGA paper proposes a recursive partitioning ternary tree (RPTT) and a hybrid congestion-update strategy (HUS). It reports about 2x average runtime improvement over serial RWRoute and further wirelength improvement in most evaluated cases. Its benchmark was the FPGA24 contest, which prioritizes runtime and critical-path wirelength, uses non-timing-driven routing, and requires preservation of existing routes. The publication is open-source in title and builds on RapidWright/RWRoute, but the retrieved evidence does not state the parallel router's precise software license or prove byte-identical results across thread counts. [40][41]

| Candidate | Reported evidence | Open code and license evidence | HyperRoute use and risk |
|---|---|---|---|
| ParaDRo, 2018 FPGA | 5.4x average at 8 threads; LU32PEEng example. | License not stated in retrieved record. | Best starting scheduler model. Build batches using route-resource conflicts, not only net bounding boxes. Need fixed batch construction, stable order, deterministic resource reduction, and serially ordered commits to guarantee byte identity. |
| SPRoute2.0, FPGA | Deterministic batch staging is described; no numeric outcome in the retrieved text. | License not stated. | Directly analogous to PathFinder iterations. Good low-risk design pattern, but batch snapshots may stale on shared-region conflicts. |
| RPTT/HUS, 2024 commercial FPGA | About 2x faster on FPGA24 public benchmarks; wirelength improves in most cases. [40] | Open-source approach; exact license not stated. [40] | Borrow recursive spatial decomposition and update strategy, but do not assume deterministic execution or PCB performance. |

**Recommendation:** Generate a deterministic conflict graph from the exact swept clearance footprints of candidate routes, not just geometric bounding boxes. Build stable maximal independent batches with a fixed priority/tie-break rule; read a frozen congestion snapshot per batch; write thread-local occupancy deltas; merge deltas in sorted resource/net order; then advance to the next batch. This may improve average concurrency without changing thread-count-independent behavior. Benchmark batch width, dependency depth, failed-search rate, wirelength, and output hashes. RPTT-style subdivision may help when large regions make the independent set too small, but subdivision must not let net ordering depend on worker completion time.

## 2. Faster Single-Connection Search

MultiQueue-based FPGA routing is the most relevant published parallel-A* result found. The 2024 paper reports a 13.2x speedup with 12 threads on Titan benchmarks for A* during fixed-channel-width routing, using VTR and Koios FPGA benchmarks. It reports better relative speedups on larger, more complex Titan circuits than on smaller VTR circuits. This is a fine-grained search result, not a PCB result, and relaxed priority ordering is inherently risky for exact reproducibility: different expansion orders can find different equal-cost or near-equal paths. The paper's exact QoR change and code license were not stated in the evidence retrieved here. [27]

Architecture-adaptive A* research supplies another transferable idea: estimate remaining cost from the target routing graph's structure rather than use only a geometric distance. The cited FPGA work describes a K-means-derived estimate within 7% of heuristic estimates on an island-style architecture and 11% better than heuristic estimates on HSRA; those figures compare estimates, not PCB routing runtimes or solution quality.

For HyperRoute, the most defensible next steps are instrumentation-first and mostly deterministic: (1) profile heap operations, node allocation, stale entries, neighbor generation, and clearance calls separately; (2) test compact per-search node records, integer/fixed-point costs, indexed heaps or bucket/radix queues where cost quantization permits them; (3) add obstacle-aware lower bounds using precomputed reverse distances or landmark distances, but prove the lower bound under the actual cost model; and (4) reject impossible connections early using connected-component or corridor reachability checks. These are engineering candidates, not improvements measured by the cited papers.

Parallel A* should come after the deterministic batch scheduler. A safer mode is deterministic wavefront expansion: process equal-priority buckets in parallel, use stable node IDs and deterministic parent selection, and serialize bucket transitions. A more aggressive MultiQueue mode can be offered as a non-identical fast mode, but it cannot satisfy the byte-identical requirement unless output is canonicalized and the selected path is proven invariant. Avoid treating a weighted-A* speed/quality tradeoff as an admissible optimality guarantee.

## 3. Clearance Checking for Multiple Widths and Clearances

A 2025 PCB paper specifically addresses simultaneous power and signal routing with arbitrary wire widths and complex clearances. It proposes A* plus a frontier-checking method to determine whether a grid position violates the clearance rules for any wire width, and reports significant improvement over a state-of-the-art PCB router in routability, total length, and runtime. The accessible source gives no numerical deltas, benchmark board names, code, or license. Importantly, it does not establish constant-time queries. [4]

That distinction matters: a frontier check may reduce redundant checks without making each check O(1), and a fixed grid occupancy map does not automatically represent arbitrary trace width, clearance, pad shape, copper zones, or obstacle geometry. A promising implementation hypothesis is to precompute clearance-expanded masks or distance-to-obstacle fields per relevant width/clearance class and layer, then test a candidate cell or move against class-specific thresholds. If the map is static during a search, lookup can be constant-time; during rip-up/reroute, updates must be local and correct for changed footprints. Exact final KiCad DRC remains the authority.

| Option | Expected benefit | Main failure mode | Suggested test |
|---|---|---|---|
| Frontier-checking algorithm from the 2025 PCB paper | Directly targets arbitrary widths and complex clearance rules. | No disclosed complexity or quantitative gain; correctness details and code unavailable. | Reimplement the decision rule and compare every move against the existing exact geometry checker. |
| Per-class clearance masks or distance fields | Replaces repeated neighborhood scans with table lookups. | Memory growth with many width/clearance classes; update cost after occupancy changes; grid aliasing. | Measure memory, query cost, update cost, and false acceptance/rejection by net class. |
| Conservative cached footprint kernels | Fast broad phase for repeated move directions and net classes. | Can be overly conservative or miss non-grid geometric interactions if rasterization is weak. | Differential-test against KiCad DRC on adversarial pad, via, track, and zone cases. |

**Recommendation:** Separate exact geometry validation from accelerated broad-phase rejection. Cache clearance geometry by quantized class only when the quantization is conservative, and retain exact checking at route commits. Track the 10x wide-class slowdown explicitly; report both average and tail check cost. Do not claim O(1) until the data structure's update and query complexities are measured for dynamic multi-net routing.

## 4. Multi-Net Conflict Resolution in Dense Regions

A 2025 paper applies enhanced conflict-based search (CBS) to PCB routing on unstructured Delaunay grids, modeling routes as a specialized multi-robot path-planning problem. This is a close conceptual match for the final few PGA/BGA connections that require several nets to move together. The retrieved record establishes the method and publication year, but not benchmark sizes, runtime, comparative success rates, open code, or license. [1]

A 2010 DATE paper applies SAT to simultaneously rip up and reroute multiple nets in VLSI manufacturing-hotspot regions. It encodes occupancy/conflict constraints and prohibits hotspot-library patterns; the retrieved evidence does not report benchmark numbers or code availability. This is a useful design precedent, not proof that SAT will scale to arbitrary PCB route paths.

| Method | Strong point | Risk for a grid PCB router | Recommended scope |
|---|---|---|---|
| CBS | Resolves conflicts by branching on constraints for conflicting nets. | Worst-case branching can grow rapidly; PCB clearance interactions are geometric and multi-layer. | Restrict to a small congested window and a small set of failing nets; cache candidate paths and conflict explanations. |
| SAT/ILP path selection | Can enforce joint occupancy, via, and exclusivity constraints across alternatives. | Candidate path generation can dominate; exact models can become large; no PCB benchmark numbers were available. | Select among bounded candidate paths, escape orders, or corridor assignments rather than encode the entire board maze initially. |
| Negotiated congestion | Already exists in HyperRoute and handles broad global competition. | Can stall in cyclic conflicts and spend time on repeated whole-board failed searches. | Use congestion to identify a small conflict set, then invoke CBS or SAT only there. |

**Recommendation:** Preserve the existing PathFinder loop as the global allocator; add a local conflict-repair phase with a hard cap on nets, region size, candidate paths, and solver effort. Return the best feasible solution found at timeout, or fall back deterministically to existing rip-up repair. A solver must have deterministic model construction, variable ordering, seed, timeout policy, and tie-break behavior if output identity across thread counts is mandatory.

## 5. Incremental Routing and Route Preservation

The 2001 FPGA bump-and-refit work presents a complete incremental routing methodology: rearrange portions of existing routes so newly added or modified nets can be routed without additional routing resources and with limited electrical impact on existing nets. The retrieved evidence includes no runtime benchmark, quality comparison, code, or license.

A 2002 PCB topological-routing paper describes a rubber-band autorouter that searches for a topological path guaranteed to be transformable into a physical wire satisfying design rules. This suggests a useful separation between choosing a route's topological relationship to obstacles and refining its exact geometry; it is not a modern quantitative benchmark for HyperRoute.

A practical HyperRoute incremental mode should begin with explicit fixed, movable, and affected route classes. When a board changes, identify altered pads, nets, obstacles, and clearance halos; preserve all unaffected copper byte-for-byte; freeze unaffected routes as obstacles; then reroute only affected nets and a bounded set of blockers. If local repair fails, expand the window or rip up a deterministic conflict set. Store the original DSN/SES geometry and a stable board-state hash so an ECO can be audited. The principal risks are stale clearance maps, hidden connectivity dependencies through zones, and local repair failure when the necessary detour lies outside the initial window.

## 6. PCB Escape, Global Routing, and Topology

PCB-specific research has more direct relevance here than most FPGA/VLSI routing papers. A 2011 dissertation, *Algorithmic Studies on PCB Routing*, addresses escape routing, area routing, and layer assignment, including differential-pair routing and two-stage routing with rip-up/reroute. It also notes that algorithms may violate diagonal capacity or fail to produce a legal route even when one exists. The retrieved evidence does not give benchmark sizes or code/license details. [7]

A DAC 2021 complete PCB methodology combines simultaneous escape routing, post-escape refinement, and gridless area routing; it addresses layer assignment, escape order, length matching, and differential pairs. Its evaluation reports completing seven commercial PCB designs where the commercial PCB tool did not complete any. The source excerpt does not provide the designs, runtime, or open-source license, so treat this as a reported case-study result rather than a reproducible public benchmark. [5]

Other concrete options include a 2021 ordered-escape algorithm combining improved A* with rip-up/reroute, which reports 100% escape routing on all given test cases but does not specify the test-set size in the retrieved evidence; and a 2025 two-stage ordered-escape method using LP for global routing and a heuristic for intersections, which reports a 60% routing-time reduction against an unspecified state-of-the-art baseline. Neither retrieved record states a code license. [35][39]

A two-stage polygon-zone method uses MCTS for PCB global routing and A* for detailed routing, assigning nets to sequences of pad-defined polygon zones before grounding them into polylines. Its quantitative outcome and license were not available in the retrieved evidence. [10]

**Recommendation:** HyperRoute's optional BGA planner should evolve into an explicit escape-order and layer-assignment stage, then feed corridors to the detailed router. Record escape completion, vias, length, and failure reasons separately from detailed completion. Use a topology/corridor candidate to prune infeasible whole-board A* calls; do not let the global stage promise routability unless its capacity and clearance abstractions are conservative.

## 7. GPU Maze Routing: Evidence and Limits

GAMER, published in 2022, integrates GPU maze routing into CUGR for VLSI global routing. On the 2019 CAD contest at ICCAD benchmark suite, it reports 19.85x speedup for coarse-grained maze routing, 2.59x for fine-grained maze routing, and 2.7x overall versus CUGR, without reported quality degradation. Maximum GPU memory use is reported as 7460 MiB. This is strong evidence that GPU acceleration can help routing workloads, but it is VLSI global-routing evidence, not a KiCad PCB detailed-routing result; the retrieved source does not specify an open license. [9]

A 2026 GPU-router experiment compares a GPU sweep workload with TritonRoute on a design containing two Hazard3 cores. Its GPU workload runs full-grid Dijkstra/SSSP over a 3D cost grid for approximately 20,000 nets; local M4 Pro measurements report 18 ms at 256x256, 29 ms at 448x448, and 38 ms at 512x512, with 7.4x, 11.2x, and 12.6x speedups over CPU, respectively. The experiment is explicitly a work-in-progress spike; the available record does not show TritonRoute completion/quality results, nor does it establish that GPU and CPU results are equivalent on a detailed PCB benchmark. [15]

**Recommendation:** First optimize CPU search and clearance checks, then prototype a GPU batch only for many independent searches with a compact, immutable grid snapshot. Measure transfer/synchronization costs, whole-board wall time, route success, length, vias, and exact deterministic output. Keep GPU arithmetic and tie-breaking fixed if byte identity is required; otherwise classify it as a separate best-effort mode. Current evidence does not justify forecasting a 7x-12x full HyperRoute speedup.

## 8. KiCad-Usable Benchmarks and Licensing

| Resource | Scope and format | License evidence | Use and caveat |
|---|---|---|---|
| PCBench | 164 PCB designs, augmentation scripts, and an RL environment; includes PCB-RDL. | Repository states MIT. | Useful starting pool. Track each board's upstream license separately; a repository license alone does not establish rights to every embedded design. |
| PCBWorld / PCBWorld-Bench | KiCad-grounded routing environment; PCBWorld-Bench supplies three native `.kicad_pcb` board datasets and eight engine-checked metrics. A reported D3-A subset includes 99 PCBench boards. | Repository BSD-3-Clause; separate engine GPLv3. [8] | Strongest engine-grounded KiCad evaluation candidate. Separate environment/engine/data license terms. Benchmark evaluates a KiCad router-backed workflow, so distinguish engine capability from agent policy performance. |
| Open PCB Routing Torture Benchmark | 13 complex multi-layer and high-density 2-layer KiCad boards. [18] | Repository states MIT. | Maintainers claim 100% completion and zero native KiCad DRC violations under their gate. Treat as a project claim until independently rerun from clean board inputs and documented tool versions. [18] |
| EDA-bench Harbor | 35 tasks based on real PCB designs, from small breakouts to carrier boards and systems-on-module. | Each embedded reference design retains its upstream license and attribution requirements. | Useful for full-project and engineering-brief evaluation, but not a pure autorouter benchmark. |
| PCB-Bench, ICLR 2026 | About 1,800 expert-written free-form questions and about 3,700 total questions across placement, routing strategy, and DRC topics. | License not stated in retrieved evidence. | A reasoning benchmark, not evidence of legal copper completion or detailed-router throughput. |

A benchmark suite should include raw `.kicad_pcb` boards, reproducible DSN/SES conversion, un-routed and partially routed variants, explicit per-board license/attribution, and a pinned KiCad DRC version. Score 100% connectivity and DRC legality first, then length, vias, clearance margin, route time, memory, and deterministic output hashes. Separate easy/highly routable, dense BGA/PGA, mixed-width/high-voltage, differential-pair, and incremental-ECO cases. Report failures, not only successful boards.

## Synthesis: A Practical Order of Attack

The evidence points to a layered solution rather than one replacement router. Deterministic spatial scheduling addresses the first bottleneck with the clearest proof path; clearance acceleration addresses repeated work across every A* expansion; obstacle-aware lower bounds and early infeasibility checks can reduce expensive failed searches; and region-bounded CBS/SAT can target the small residual set that negotiation cannot untangle. Escape and global routing can reduce the search space before detailed routing, while incremental routing should be built around explicit route preservation. GPU acceleration is a later, workload-dependent option.

The main tension is between exploration parallelism and reproducibility. ParaDRo's design explicitly guarantees deterministic scheduling, while MultiQueue improves intra-search parallelism by relaxing priority order. For HyperRoute's byte-identical contract, parallelize independent work first, preserve fixed barriers and stable merges, and treat relaxed-order A* or nondeterministic solver modes as optional alternatives. The second tension is between fast abstract geometry and exact PCB legality: grid or clearance maps can accelerate search, but KiCad DRC must validate the final copper and the benchmark must include dense, mixed-clearance boards.

| Priority | Prototype | Acceptance gate |
|---|---|---|
| 1 | Deterministic conflict-graph batching with immutable batch snapshots and sorted commits. | Same SES bytes across thread counts; improved batch size and total wall time; unchanged DRC/connectivity. |
| 2 | Clearance-class masks/frontier checks plus profile-guided heap and node-layout changes. | Exact agreement with reference geometry checks; lower high-clearance search cost; no loss of routability. |
| 3 | Obstacle-aware admissible lower bounds and early disconnected/corridor rejection. | Fewer expanded nodes and failed full-board searches, with unchanged legality and deterministic path selection. |
| 4 | Bounded CBS or SAT/ILP candidate-path selection for a small conflict region. | Better completion on dense PGA/BGA cases within a fixed solver budget; deterministic fallback. |
| 5 | Incremental affected-window repair and escape/global route planning. | Unchanged copper outside affected nets/regions; successful clean DRC and measurable ECO time reduction. |
| 6 | GPU batching only after CPU baselines are stable. | End-to-end speedup on the same KiCad board set, including transfers, with identical route quality or an explicitly separate mode. |

## References

1. *PCB routing on unstructured meshes with conflict-based search | The Journal of Supercomputing | Springer Nature Link*. https://link.springer.com/article/10.1007/s11227-025-07569-0
2. *ParaDRo: A Parallel Deterministic Router Based on Spatial Partitioning and Scheduling*. https://cfaed.tu-dresden.de/files/Images/people/chair-pd/Papers/ParaDRo_FPGA_18.pdf
3. *Two stage Ordered Escape Routing combined with LP and heuristic algorithm for large scaled PCB | Integration, the VLSI Journal*. https://dl.acm.org/doi/10.1016/j.vlsi.2024.102270
4. *ieeexplore.ieee.org*. https://ieeexplore.ieee.org/document/11115112
5. *A Complete PCB Routing Methodology with Concurrent Hierarchical Routing | Proceedings of the 58th Annual ACM/IEEE Design Automation Conference*. https://dl.acm.org/doi/10.1109/DAC18074.2021.9586143
6. *GitHub - PCBench/PCBench · GitHub*. https://github.com/PCBench/PCBench
7. [
Algorithmic studies on PCB routing
|
IDEALS
](https://www.ideals.illinois.edu/items/18457)
8. *GitHub - LGAI-Research/PCBWorld: A reinforcement learning environment for PCB autorouting, built on KiCad's push-and-shove router. Includes a decoder-only PPO/GRPO agent, LLM tool-calling and rule-based baselines, and a uniform 3-stage evaluation pipeline. The routing engine ships separately as the PCBWorld-Engine submodule (GPLv3). · GitHub*. https://github.com/LGAI-Research/PCBWorld
9. *GAMER: GPU-Accelerated Maze Routing*. https://appsrv.cse.cuhk.edu.hk/~sjlin/GAMER%20TCAD2023.pdf
10. *Two-stage PCB Routing Using Polygon-based Dynamic Partitioning and MCTS*. https://past.date-conference.com/proceedings-archive/2023/DATA/603.pdf
11. *eda-bench/DATA_CARD.md at master · EDA-bench/eda-bench · GitHub*. https://github.com/EDA-bench/eda-bench/blob/master/DATA_CARD.md
12. *raw.githubusercontent.com*. https://raw.githubusercontent.com/freerouting/freerouting/master/docs/architecture.md
13. *Scalable, High-Quality, SAT-Based Multi-Layer Escape Routing*. https://ada.liacs.nl/papers/BayEtAl16.pdf
14. *MultiQueue-Based FPGA Routing: Relaxed A* Priority Ordering for Improved Parallelism*. https://www.alex-singer.com/assets/publications/conference-papers/2024-FPT-parallel-fpga-router.pdf
15. *gpu-pnr/docs/spikes/gpu-vs-drt-throughput.md at main · gpu-eda/gpu-pnr · GitHub*. https://github.com/gpu-eda/gpu-pnr/blob/main/docs/spikes/gpu-vs-drt-throughput.md
16. *Accelerating FPGA Routing Using Architecture-Adaptive A* Techniques*. https://people.ece.uw.edu/hauck/publications/A_star.pdf
17. *SPRoute2.0*. https://www.aspdac.com/aspdac2022/taoka/pdf/8B-2.pdf
18. *GitHub - calligraphysystems/open-pcb-routing-benchmark: Open-Source PCB Routing Torture Benchmark: 13 Complex Multi-Layer & High-Density 2-Layer KiCad Boards Routed to 100.0% Completion and 0 Native KiCad DRC Violations · GitHub*. https://github.com/calligraphysystems/open-pcb-routing-benchmark
19. *GitHub - NYCU-EDA/PCB-DAC-2021 · GitHub*. https://github.com/NYCU-EDA/PCB-DAC-2021
20. *GitHub - tscircuit/tscircuit-autorouter: A State of the Art MIT-licensed PCB Autorouter · GitHub*. https://github.com/tscircuit/tscircuit-autorouter
21. *OmniRouting: A Semantic-Coupled Multimodal Benchmark for Constraint-Aware Spatial Reasoning in PCB Routing*. https://arxiv.org/abs/2608.04434
22. *PCBWorld: A Benchmark Environment for Engine-Grounded PCB Design Automation*. https://arxiv.org/abs/2607.05915
23. *PCB routing on unstructured meshes with conflict‐based search*. https://link.springer.com/content/pdf/10.1007/s11227-025-07569-0.pdf
24. *Simultaneous Power and Signal PCB Routing Considering Complex ...*. https://xplorestaging.ieee.org/document/11115112
25. *ParaDRo | Proceedings of the 2018 ACM/SIGDA International Symposium on Field-Programmable Gate Arrays*. https://dl.acm.org/doi/10.1145/3174243.3174246
26. *PCBWorld: A Benchmark Environmentfor Engine-Grounded PCB Design Automation*. https://arxiv.org/html/2607.05915v2
27. *MultiQueue-Based FPGA Routing: Relaxed A* Priority Ordering for Improved Parallelism*. https://www.eecg.utoronto.ca/~mcj/papers/2024.mqrouter.fpt.pdf
28. [
            3D LineExplore: a 3D line exploration method for multi-layer PCB geometric routing - PMC
        ](https://pmc.ncbi.nlm.nih.gov/articles/PMC12913939)
29. *A Multithreaded Initial Detailed Routing Algorithm Considering Global Routing Guides*. https://baloneymath.github.io/files/ICCAD18_dr.pdf
30. *A search-based bump-and-refit approach to incremental routing for ECO applications in FPGAs | ACM Transactions on Design Automation of Electronic Systems*. https://dl.acm.org/doi/10.1145/605440.605449
31. *MultiQueue-Based FPGA Routing: Relaxed A* Priority Ordering for Improved Parallelism*. https://infoscience.epfl.ch/entities/publication/b2fff9b2-2e45-4d09-8d84-7f67a2144971
32. *Efficient Timing-Driven Incremental Routing for VLSI Circuits Using DFS and Localized Slack-Satisfaction Computations*. https://past.date-conference.com/proceedings-archive/2017/pyear/PAPERS/2006/DATE06/PDFFILES/07B_3.PDF
33. *SAT based multi-net rip-up-and-reroute for manufacturing hotspot removal | Proceedings of the Conference on Design, Automation and Test in Europe*. https://dl.acm.org/doi/10.5555/1870926.1871255
34. *GitHub - digailab/PCB-Bench: Official implementation of PCB-Bench (ICLR 2026): A benchmark for evaluating LLMs on printed circuit board placement and routing reasoning. · GitHub*. https://github.com/digailab/PCB-Bench
35. *Ordered Escape Routing Combining Improved A* Algorithm with Rip-up and Reroute*. https://www.jeit.ac.cn/en/article/doi/10.11999/JEIT201033
36. *A Novel Global Routing Algorithm for Printed Circuit Boards Based on Triangular Grid*. https://www.mdpi.com/2079-9292/12/24/4942
37. *SAT Based Multi-Net Rip-up-and-Reroute for Manufacturing Hotspot Removal*. https://past.date-conference.com/proceedings-archive/2010/DATE10/PDFFILES/IP4_19.PDF
38. *Topological routing path search algorithm with incremental ...*. https://ieeexplore.ieee.org/document/743721
39. *Two stage Ordered Escape Routing combined with LP and heuristic algorithm for large scaled PCB - ScienceDirect*. https://www.sciencedirect.com/science/article/abs/pii/S0167926024001342
40. *An Open-Source Fast Parallel Routing Approach for Commercial FPGAs*. https://dl.acm.org/doi/fullHtml/10.1145/3649476.3658714
41. *RWRoute: An Open-source Timing-driven Router for Commercial FPGAs | ACM Transactions on Reconfigurable Technology and Systems*. https://dl.acm.org/doi/abs/10.1145/3491236
