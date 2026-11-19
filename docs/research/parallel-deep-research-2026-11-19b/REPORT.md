# New Routing Ideas to Prototype in KiCad HyperRoute

## Executive Summary

- **Search Abstraction Is the Strongest New Single-Net Lead**: Key-Interval A* (KIA*) reports exact shortest paths on 4-connected grids and fastest runtime on its standard benchmarks, but the retrieved source gives no benchmark identities or speedup figures. Prototype it as an optional unweighted corridor-search accelerator, not as a drop-in for HyperRoute's weighted congestion and via costs.
- **Do Not Equate Same-Configuration Repeatability With HyperRoute's Guarantee**: The Rust fastroute repository says its parallel passes and optimizer are deterministic for a given thread count, not that results are byte-identical across thread counts. Its GPL-3.0 code is a useful implementation reference and a clear determinism test case.
- **Precompute or Reuse Geometry Before Adding Parallel Work**: A MIT-licensed 2026 trace-expansion project uses a granular grid to widen copper around obstacles and preserves already-conforming traces byte-for-byte. It has no reported benchmark, but it is a focused, low-risk place to study wide-clearance checks and stable postprocessing. [9]
- **Use New PCB Projects as Design Leads, Not Performance Proof**: AutoRoute advertises netclass-aware negotiated congestion, exact-DRC clearance, pour stitching, differential pairs and any-angle refinement; public evidence retrieved here contains no benchmark or explicit license name. These are feature leads, not verified superiority claims. [7]
- **Treat Informal Evidence as Anecdotal**: A March 2025 autorouter-builder post recommends spatial hashing and allocating more iterations to a router that is succeeding; a 2026 Hackaday article describes a hex-grid Lee router. Neither reports controlled measurements, so benchmark each idea against the existing radix-heap/grid baseline. [17]
- **Photonic Routing Offers Useful Planner Patterns, Not PCB Validation**: A 2025 preprint combines a congestion/crossing-aware global planner with sequence-consistent track assignment and guided detailed routing, reporting qualitative improvements but no values. Borrow planner decomposition only, and keep KiCad DRC as the final legality authority.
- **Prefer Explicitly Preserved Copper for Incremental Workflows**: The trace-expander's byte-for-byte preservation of already-conforming geometry is a concrete implementation property to emulate in incremental repair. Its evidence does not establish routing completion or electrical performance gains.
- **Important Evidence Gap**: Most newly surfaced projects and papers provide no comparable KiCad-board benchmark, reproducibility data, or cross-thread-count determinism result. Run a common board suite and record completion, DRC, vias, wirelength, runtime, and byte-level output hashes before adopting any claimed speedup.

## 1. New Open PCB Router Projects and Engineering Notes

| Source, date, type | What it says; evidence and code | Fit and risk for HyperRoute |
|---|---|---|
| fastroute, repository created 2026-09-29; Rust repository. https://github.com/parisxmas/fastroute | Rust port of Freerouting for KiCad/Specctra DSN, with parallel autorouting passes and a parallel optimizer; repository states GPL-3.0. It says deterministic for a given thread count. No numerical benchmark was present in the retrieved evidence. | Inspect its stable pass/optimizer boundaries and test strategy. The stated guarantee is weaker than output invariance across thread counts; do not assume it meets HyperRoute's requirement. GPL-3.0 also matters if code is reused rather than ideas studied. |
| AutoRoute, date not stated in retrieved evidence; GitHub repository. https://github.com/pingpongshow/AutoRoute | Advertises Rust/KiCad integration, netclass-aware negotiated congestion, exact-DRC clearance, pour stitching, differential pairs, any-angle refinement and a live GUI. A LICENSE file is listed, but the license name, measured results and benchmark were not verified. [7] | Strong checklist for features to test, especially pour integration and exact clearance. Treat every performance and quality implication as unverified; establish date and license before reuse. |
| KiCadRoutingTools, 2026-02-10; alpha release/forum post. https://github.com/drandyhaas/KiCadRoutingTools | Python/Rust tools and plugin can read/write KiCad board files; routing can select net classes, single-ended/differential nets, or net names. No benchmark or explicit license was reported in the retrieved post. | Potentially useful workflow/API integration rather than a new search algorithm. The post notes some functionality may require deeper KiCad integration. |
| Topola, project update dated 2026-11-14; open-source project, work in progress. https://codeberg.org/topola/topola | A topological, rubber-band PCB router not constrained to a grid or 45-degree angles. The project describes it as free/open source, but the retrieved source did not name a specific license. No measured benchmark was given. | Useful as a contrast and possible post-route/topology idea; not a direct replacement for a grid search, and the project itself labels its status work in progress. Gridless paths complicate reproducing exact rasterized DRC and deterministic SES output. |
| CuFlow hex-grid router, Hackaday article 2026-10-11; informal engineering write-up. https://hackaday.com/2026/10/11/improving-an-autorouter-with-a-hexagonal-grid | The described router uses Lee's algorithm on grid cells; its author moved from square to hexagonal cells, which have six equidistant neighbors. No benchmark, code license, or numerical result was reported. [17] | A hex lattice could reduce directional bias, but it changes occupancy, trace geometry, clearance rasterization and path-cost calibration. It is a controlled experiment, not an evidenced improvement; the article cautions that high-speed routing is harder. |
| tscircuit autorouter, repository created 2025-01-30; MIT-licensed repository. https://github.com/tscircuit/tscircuit-autorouter | Repository identifies itself as an MIT-licensed PCB autorouter; the retrieved repository evidence did not substantiate internals or measured routing results. | Low-friction source to inspect for an alternative implementation, but do not infer quality from its title or activity. The surfaced evidence did not establish a comparable benchmark. |

The most actionable near-term project is to build a shared test harness: compare fastroute's determinism semantics, AutoRoute's claimed clearance/pour feature set, and KiCadRoutingTools' board integration against HyperRoute on identical DSN/board inputs. Preserve strict attribution and license review; the retrieved projects' evidence is not a common benchmark.

A separate implementation lead comes from a tscircuit builder's March 28, 2025 blog post, based on about a year of work. The author recommends spatial hashing over tree structures for nearby-object lookup and suggests shifting more iterations toward a routing approach that is already succeeding. These are anecdotal heuristics, with no controlled measurements; spatial hashing may suit fixed-scale occupancy, but should be timed against HyperRoute's existing grid/index and tested on dense, nonuniform boards.

## 2. Single-Connection Search: Interval Abstraction and Lazy Expansion

The clearest new grid-search paper is Key-Interval A*: Accelerating Grid Pathfinding via Structural Abstraction, submitted to arXiv on 2026-07-25. It represents free space as contiguous intervals, extracts key intervals where structure changes, searches an interval graph A*-style, and reconstructs paths without cell-by-cell local search. The authors state completeness and optimality on 4-connected grids and report exact shortest-path lengths plus fastest runtime on standard benchmarks; the retrieved record gives neither benchmark names nor runtime figures. Code and license were not identified in the retrieved evidence.

This is worth a prototype because HyperRoute already builds coarse corridors and repeatedly searches large grids. But the paper's 4-connected shortest-path guarantee does not itself preserve HyperRoute's weighted costs for congestion history, turns, vias, net classes or dynamic obstacles. A safe experiment would use interval abstraction only when the cost model can be represented with admissible lower bounds and exact path reconstruction; otherwise use it for corridor proposal or empty-space reachability, then run the existing exact search.

A second adjacent lead, Pathfinding with Lazy Successor Generation, is a 2024 arXiv preprint. It studies graph search where vertices are available but edges are implicit and an oracle answers connectivity queries, motivated by cases with massive numbers of possible edges. The retrieved excerpt did not provide its numerical results, benchmark, code or license. [18]

For HyperRoute, the transferable principle is to avoid constructing or checking every possible successor until search reaches the relevant region. That may be useful for costly clearance classes, but only if lazy checks remain deterministic and the oracle's exact clearance decisions agree with KiCad DRC. The source supports the problem formulation, not a predicted speedup.

A 2026 any-angle paper on static and dynamic environments was also surfaced, but the retrieved text mainly discussed existing Anya/accelerated-A* concepts and did not yield a verified new benchmark or code lead. In practice, prioritise KIA* and lazy successor generation over adopting a new any-angle path model: continuous or any-angle routes raise grid quantization, clearance and byte-stability risks.

## 3. Multi-Net Repair and Deterministic Incremental Work

Two recent MAPF leads beyond CBS surfaced, but evidence is thin. A 2025 SoCS paper is titled "Lightweight and Effective Preference Construction in PIBT for Large-Scale Multi-Agent Pathfinding," and a 2026 IJCAI paper is titled "A Lightweight Traffic Map for Efficient Anytime LaCAM." The latter describes LaCAM* as an anytime configuration-based MAPF solver. The retrieved passages did not establish numerical results, PCB transfer, code licenses, or exact routing behavior. [19] [20]

These are worth reading for conflict ordering and anytime solution improvement, not importing as PCB algorithms. PCB nets are not simply agents moving through time: traces occupy persistent copper, have width and electrical rules, and their shared resource conflicts are spatial. A deterministic HyperRoute experiment could borrow stable priority construction or a neighborhood-selection policy, then replan only a bounded conflict set and commit changes in a canonical order. That is a proposal, not a result demonstrated by these papers.

Incremental preservation is more concrete in the MIT power-trace-expander repository, created 2026-07-22. Its stated solver widens traces toward nominal widths around obstacles, uses a granular high-density grid to bypass blocked intervals, evaluates candidate widths at multiple resolutions/offsets, and keeps already-conforming traces byte-for-byte. No measured routing outcome or benchmark was reported. [9]

This is a relevant pattern for incremental routing: separate immutable, already-valid copper from a local repair region and make modifications stable and explicit. It is not an incremental autorouter and does not demonstrate net completion, DRC beyond the described clearance behavior, or electrical improvements. Use it as a post-route geometry experiment, with a complete DRC check after widening.

## 4. Clearance, Wide Copper, and Constraint-Aware Geometry

AutoRoute's project description explicitly advertises netclass-aware negotiated congestion and an exact-DRC clearance model, but no details, benchmark, date or license name were established in the retrieved evidence. Its claims are directly relevant to HyperRoute's expensive wide-clearance checks, but are not proof that its implementation is faster or equivalent to KiCad's full DRC. [7]

The 2026 power-trace-expander project is more specific about geometry: it evaluates several widths, grid resolutions and offsets, bypasses blocked intervals on a dense grid, and probes a successful candidate to find the widest safe intermediate width. This could inform a class-specific clearance cache or post-route widening stage, but the project reports no timing comparison.

A newer IEEE title surfaced: "Simultaneous Power and Signal PCB Routing Considering Complex Clearance Constraints With Arbitrary Wire Widths." Its abstract-level description says it uses A* and a frontier-checking method to verify complex clearance rules for different wire widths. In this research pass, its detailed date, numerical results, code/license and benchmark were not retrieved, so it should be treated as an especially relevant paper lead, not a verified result.

The implementation implication is to benchmark clearance independently of pathfinding. Compare per-class precomputed forbidden-cell masks, incremental bitmap dilation, a spatial index, and the current check on representative width/clearance classes; measure memory, update cost after rip-up, and exactness against KiCad DRC. No retrieved source established which of these structures wins for HyperRoute, so do not assert that a distance transform or R-tree is categorically better.

## 5. Photonic, Package, and Global-Planning Transfers

LiDAR is an ISPD 2025 photonic integrated-circuit routing project with an MIT-licensed repository created 2024-10-02. The project describes a grid-based, curvy-aware A* engine, adaptive crossing insertion, congestion-aware net ordering/objective and crossing-waveguide optimization. Its benchmark is photonic computing circuits, not PCBs; the retrieved evidence did not give comparable PCB timing or quality results. [20]

The promising transfer is modular planning: account for crossings and congestion at the global level, then refine local detail. Photonic waveguide crossings and PCB vias/copper clearances are different physical constraints, so transfer the planner architecture only. Keep PCB clearance, stackup, copper zones and DRC evaluation exact.

A September 28, 2025 preprint on active photonic integrated circuits jointly routes waveguides and metal wires. It describes a physically aware global planner that accounts for component and waveguide placement, congestion and crossings, then uses sequence-consistent track assignment and soft-guided detailed routing. It claims fewer vias, lower congestion and competitive runtime on large PIC designs, but the retrieved source gives no numerical values or named benchmark; code and license were not identified.

For HyperRoute, the value is the separation between global route guidance, track/layer assignment and detailed route repair. The domain mismatch and qualitative-only evidence make this an architectural inspiration, not a measured PCB result. It also suggests testing whether better global guides reduce HyperRoute's costly whole-board searches, without changing detailed legality checks.

A 2026 Scientific Reports paper titled "3D LineExplore" proposes radar-inspired scanning points for continuous-space, multilayer PCB geometric routing. The source excerpt emphasizes the tradeoff between sparse exploration points, which can miss solutions, and dense points, which can approach grid search. No measured result, benchmark, code or license was established in the retrieved evidence. [12] This is a useful alternative representation to compare, but for HyperRoute its sparse/dense tradeoff and conversion back to DRC-legal copper need testing before adoption.

## 6. Patents, Multilingual Papers, and Unconventional Sources

A Cadence optimization-based PCB design patent was published 2025-02-11. Its description frames PCB design as component placement, via assignment and routing, and says placement's primary objective is to support a high completion rate in routing. No code or measured benchmark was reported in the retrieved patent record. [3]

This is not a new detailed maze-search technique, but it reinforces a useful system-level question: route completion can be constrained upstream by placement and via decisions. HyperRoute can expose congestion and blockage feedback to placement or escape planning, while keeping any legal/quality claim separate from the patent's general framing.

A Chinese-language article titled "A Weighted Directed Graph-Based Algorithm for Group Routing in Printed Circuit Boards" was found. The retrieved record did not establish its publication date, detailed algorithm, measured results, benchmark, code or license, so it is a lead for further literature review rather than a recommendation.

The exploratory searches also surfaced KiCad forum discussion of KiCadRoutingTools, Hackaday's CuFlow hex-grid write-up, a tscircuit builder blog, a Topola project update, and HN/X search leads. The latter social results did not provide a verified, controlled comparison in the material reviewed. Searches for Reddit, EEVblog, YouTube/conference write-ups, TopoR/Eremex and commercial-router engineering notes did not produce an additional algorithm with a verified benchmark and implementation detail in this pass. These are search limitations, not evidence that no such work exists.

## Synthesis and Recommended Experiments

| Priority | Candidate | First experiment | Main acceptance risks |
|---|---|---|---|
| 1 | Key-Interval A* | Compare interval-search expansions and runtime against radix-heap A* on static 4-connected subproblems; preserve exact path cost. | Weighted costs and dynamic negotiated congestion may invalidate its guarantee. |
| 2 | Lazy successor generation | Defer expensive clearance/connectivity tests until a state is expanded; compare wide-clearance nets against current checks. | Hidden nondeterminism, repeated checks, or mismatch with DRC. |
| 3 | Stable conflict neighborhoods | Borrow MAPF priority/neighborhood concepts for selecting a bounded group of mutually conflicting nets; use canonical ordering and commits. | The retrieved MAPF evidence did not validate PCB semantics or byte-identical output. |
| 4 | Clearance/post-route widening | Test class-specific masks or local geometry caches, then compare to the trace-expander's dense-grid widening pattern. | Memory/update costs and exact KiCad DRC equivalence. |
| 5 | Global guidance / topological alternatives | Use photonic planning and Topola as architecture references; retain grid A* for final legal routing. | Different physical constraints; Topola is work in progress; no shared board benchmark. |
| 6 | Hex-grid search | Build a small, isolated board comparison with identical physical clearances and canonical serialization. | Different directional bias and difficult fair cost/DRC calibration. |

The comparison suggests a practical order: first reduce wasted cell-level work (interval abstraction, lazy checks), then improve the selection of which nets to repair together, and only then consider changing the routing representation. The newer sources are strongest on ideas and project features, weak on shared quantitative evaluation. In particular, fastroute's per-thread-count determinism is not HyperRoute's across-thread-count byte-identity, and photonic/robotics results should not be represented as PCB performance wins.

For each candidate, use the same KiCad-native boards and record completion, unrouted connections, DRC violations, vias, total length, runtime, peak memory, and byte-identical hashes at multiple thread counts. Include dense BGA/PGA, wide-clearance/high-voltage, copper-pour, and incremental-edit cases. This avoids rewarding an algorithm for speed when it quietly changes legality, route quality or output determinism.

## References

1. *GitHub - tscircuit/tscircuit-autorouter: A State of the Art MIT-licensed PCB Autorouter · GitHub*. https://github.com/tscircuit/tscircuit-autorouter
2. *What Happens When You Rewrite a PCB Autorouter From Scratch?*. https://autocuro.com/blog/rewrite-pcb-autorouter-from-scratch
3. *US12223248B1 - System, method, and computer program product for optimization-based printed circuit board design*. https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/12223248
4. *New "auto" router plugin: KiCadRoutingTools! - Layout - KiCad.info Forums*. https://forum.kicad.info/t/new-auto-router-plugin-kicadroutingtools/66877
5. *GitHub - parisxmas/fastroute: Fast open-source PCB autorouter for KiCad and Specctra DSN — a Rust port of Freerouting with bug fixes, length matching, controlled impedance and differential pairs · GitHub*. https://github.com/parisxmas/fastroute
6. *Topola*. https://topola.dev/
7. *GitHub - pingpongshow/AutoRoute: Fast PCB autorouter in Rust with KiCad integration: netclass-aware negotiated-congestion routing, exact-DRC clearance model, pour stitching, diff pairs, any-angle refinement, live GUI · GitHub*. https://github.com/pingpongshow/AutoRoute
8. *GitHub - ScopeX-ASU/LiDAR: Automated Large-Scale PIC Routing (accepted at ISPD 2025) · GitHub*. https://github.com/ScopeX-ASU/LiDAR
9. *GitHub - tscircuit/power-trace-expander: Obstacle-aware solver for expanding nominal PCB trace widths · GitHub*. https://github.com/tscircuit/power-trace-expander
10. *Photonics-Aware Planning-Guided Automated Electrical Routing for Large-Scale Active Photonic Integrated Circuits*. https://arxiv.org/abs/2509.23764
11. *Key-Interval A*: Accelerating Grid Pathfinding via Structural Abstraction*. https://arxiv.org/abs/2607.23393
12. *3D LineExplore: a 3D line exploration method for multi-layer PCB geometric routing | Scientific Reports*. https://www.nature.com/articles/s41598-026-36925-0
13. [US20240386182A1 - Routing method and system in multilayer structure 
      - Google Patents](https://patents.google.com/patent/US20240386182A1/en)
14. *一种基于带权有向图的印刷电路板群组布线算法*. https://crad.ict.ac.cn/article/doi/10.7544/issn1000-1239.202440069
15. *Optimal any-angle path planning in static and dynamic environments*. https://arxiv.org/html/2607.00065v1
16. *13 things I would have told myself before building an autorouter*. https://blog.autorouting.com/p/13-things-i-would-have-told-myself
17. *Improving An Autorouter With A Hexagonal Grid | Hackaday*. https://hackaday.com/2026/10/11/improving-an-autorouter-with-a-hexagonal-grid
18. *Pathfinding with Lazy Successor Generation*. https://arxiv.org/pdf/2408.15443
19. [
		Lightweight and Effective Preference Construction in PIBT for Large-Scale Multi-Agent Pathfinding
							| Proceedings of the International Symposium on Combinatorial Search
			](https://ojs.aaai.org/index.php/SOCS/article/view/35982)
20. *A Lightweight Traffic Map for Efficient Anytime LaCAM*. https://www.ijcai.org/proceedings/2026/0038.pdf
