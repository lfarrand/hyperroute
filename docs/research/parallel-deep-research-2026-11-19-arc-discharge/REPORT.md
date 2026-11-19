# Lightning-Inspired Routing: What Can Actually Accelerate KiCad

## Executive Summary

**Yes, the idea can be useful, but the best software implementation is probably a wavefront or adaptive-conductance solver, not a realistic spark simulation.** A discharge, an electrical current distribution, and a shortest path solve different problems unless their governing rules are deliberately made equivalent.

- **Physics Is Not A Shortest-Path Oracle**: Streamers advance through local ionization and field enhancement; positive discharges can ignite more readily than negative ones in air. The process is not simply a negative particle searching for a positive terminal. -> Borrow the mathematics selectively, rather than reproducing the discharge. [23]
- **Potential Fields Help Navigation, Not Necessarily Optimization**: Harmonic fields avoid spurious local minima under their mathematical assumptions, but this is different from minimizing trace length, vias, and congestion. -> Use them as guidance or candidate generators. [19]
- **Analog Maze Solvers Are Real**: Published plasma/glow-discharge and memristor maze solvers exist, including the studies listed in References. -> Count graph construction, initialization, settling, and readout before treating physical parallelism as a software speedup.
- **Circuit-Design Precedent Exists**: PORA applies Physarum-inspired optimization to obstacle-avoiding rectilinear Steiner trees. Its reported convergence experiments include circuits with **10 to 500 pin vertices**. -> Treat this as genuine IC-routing precedent, not proof of a fast complete PCB autorouter. [6]
- **GPU Maze Routing Has Stronger Practical Evidence**: GAMER reports **19.85x** acceleration of CUGR's coarse maze routing, **2.59x** of fine maze routing, and **2.7x overall** without reported quality degradation. -> Investigate deterministic GPU sweeps before stochastic branching. [24]
- **Kernel Speed Is Not Router Speed**: FastGR reports **9.324x** acceleration for GPU L-shape pattern routing but **2.489x** for its runtime-oriented complete framework. -> Benchmark the entire KiCad routing pipeline. [2]
- **Congestion Needs Its Own Mechanism**: PathFinder increases resource costs using present sharing and congestion history. A better point-to-point solver does not remove this multi-net problem. -> Retain negotiated congestion around any experimental solver. [9]
- **Recommended Direction**: Build an optimized A*/maze-routing baseline, then test coarse potential fields, adaptive conductance, and GPU wavefronts as interchangeable accelerators. -> Make discharge-inspired routing a measured experiment, not the architecture's central assumption.

## 1. Why A Spark Reaches An Electrode Without Computing Your Objective

### Streamers and leaders follow evolving fields

An electric discharge does not inspect complete paths and select the cheapest one. Electrons accelerate in an electric field, collide with molecules, and can create further charged particles. An avalanche can develop into a **streamer**: an ionization front whose space charge changes the field that drives its subsequent growth. A sufficiently concentrated ionized region can screen its interior while enhancing the field at its edges, allowing propagation even when the background field alone is insufficient for breakdown. [23]

The polarity matters. In a negative streamer, mobile electrons spread outward and can reduce focusing at the tip. Positive streamer tips contain comparatively immobile positive ions; photoionization supplies electrons ahead of the advancing front in air. Consequently, the picture of a spark always starting at the negative cathode and simply finding the positive anode is incomplete. [23]

A **leader** is a hotter, more conductive channel associated with larger discharges. Negative lightning leaders can advance in steps, developing and connecting new conducting segments. Branching, local field enhancement, channel history, and the surrounding medium influence which branches survive. This is path formation in a changing physical system, not conventional graph search.

Also, "at high voltage everything is a conductor" is an unsafe computational analogy. Breakdown changes the material or medium. A discharge can create a path through something your PCB router must treat as an inviolable obstacle. The router must encode those prohibitions explicitly; increasing a simulated voltage must never make a clearance violation legal.

### DBM, Laplacian growth, and DLA are related but distinct

A useful simplified family is **Laplacian growth**. Away from space charge, the electrostatic potential is approximated by a Laplace equation; a more detailed electrostatic treatment uses Poisson's equation. The modern streamer review distinguishes electrostatic field calculation from the additional density-evolution equations required by fluid models. [23]

A schematic **dielectric breakdown model**, or DBM, repeatedly:

1. Solves a potential field around the existing conducting cluster.
2. Evaluates candidate growth sites at its boundary.
3. Selects a site with a probability such as `P(i) proportional to |E(i)|^eta`.
4. Adds that site to the cluster and updates the field.

The exponent controls how strongly growth favors high-field tips. **Diffusion-limited aggregation**, or DLA, instead describes random walkers sticking to a growing cluster. Its attachment probabilities are governed by harmonic measure; the idealized DBM rule at `eta = 1` has the corresponding harmonic-measure connection. Neither construction inherently minimizes an arbitrary PCB cost function. NIST's DBM implementation is a useful starting reference for this family.

### Case study: the minimum-path threshold exception

The paper *A threshold mechanism ensures minimum-path flow in lightning discharge* is important counterevidence to dismissing the idea altogether: threshold-based discharge models can exhibit minimum-path selection. But that is a result about the model's particular electrical laws and objective, not a general theorem that natural lightning minimizes geometric length or PCB routing cost.

**Decision:** investigate deliberately designed threshold dynamics if they map to your objective. Do not assume that adding physical realism will improve route quality or runtime.

## 2. Laplace And Resistor Fields: Useful Guidance, Different Optimization

### Harmonic fields solve navigation problems elegantly

A potential-field router can place a source at A, a sink at B, and obstacles in a spatial domain, then follow a field toward the destination. A schematic weighted formulation is:

```text
-div(k(x) grad(phi(x))) = s(x)
```

Here, `k` describes local conductivity or traversability and `s` describes sources and sinks. Insulating obstacle boundaries prevent flux through forbidden space. On a graph, the corresponding calculation is a sparse Laplacian linear system.

The attraction is substantial: the field incorporates global connectivity, and harmonic functions do not have spurious interior local minima under the relevant assumptions. Connolly's robotics work explicitly presents harmonic functions as a basis for smooth, complete path planning and incremental environmental updates. This should not be confused with the local-minimum problems of arbitrary sums of attractive and repulsive potentials. [19]

There are qualifications. Saddles, numerical plateaus, disconnected regions, boundary choices, and finite precision still need handling. More importantly, **a gradient line is not generally a minimum-cost path**. Adding Poisson source terms or arbitrary obstacle-repulsion terms also changes which harmonic-function properties remain applicable.

### Case study: Google's electrical-flow routing

Google's electrical-flow route-generation work models road intersections as nodes, roads as edges, and traversal time as resistance. Current spreads across the network, concentrating on lower-resistance routes; high-flow routes become candidates. This is specifically an approach to generating multiple alternatives, rather than replacing shortest-path optimization with an equivalent calculation. [21]

The implementation reduces flow computation to a Laplacian solve. Google notes that existing near-linear solvers were still too slow for its low-latency application and develops additional graph reduction and acceleration. This is a valuable warning: an excellent asymptotic bound does not automatically beat a specialized route search. [21]

### A constructed counterexample: most current need not mean shortest

Consider this illustrative resistor graph, with resistance also used as path cost:

- Route A is a direct source-to-target edge of resistance **2**.
- Route B begins with a shared edge of resistance **1**, then splits into **three parallel branches**, each with resistance **2**, leading to the target.

Every complete B path costs **3**, so A is the shortest. But B's equivalent resistance is `1 + 2/3`, less than A's resistance of `2`. More total current enters B's shared first edge. A greedy "follow the strongest current" extractor therefore chooses the longer route.

The mathematical distinction is that electrical flow minimizes a quadratic energy over potentially split flows, while a shortest path minimizes the sum of edge costs along a route. Parallel alternatives affect the former even when they do not improve the latter.

**Decision:** use electrical fields for corridor suggestions, alternative-path generation, or coarse congestion estimation. Do not treat voltage or current magnitude as a certified A* distance heuristic without establishing a lower-bound relationship.

## 3. Plasma And Memristor Maze Solvers: Real Demonstrations, Hidden Costs

Physical maze solving is a genuine research area, not merely a visual analogy. Relevant primary studies include *Glow discharge based device for solving mazes*, *Maze-solving in a plasma system based on functional analogies to reinforcement-learning model*, and *Computing shortest paths in 2D and 3D memristive networks*. NIST also lists *Scalable method to find the shortest path in a graph with circuits of memristors*.

| Mechanism | How a route emerges | What must already be encoded | Main software caveat |
|---|---|---|---|
| Glow-discharge/plasma maze | Discharge occupies and selects conducting channels in a constrained geometry | Maze walls, terminals, medium, electrical conditions | Simulating the discharge is not equivalent to receiving its physical parallelism for free |
| Linear resistor network | Current distributes through all available branches | Graph connectivity and edge resistances | Highest-current extraction is not generally shortest-path extraction |
| Adaptive memristor network | Conductance changes in response to electrical activity | Graph, device states, adaptation law, terminal excitation | Numerical integration, network solves, convergence, and readout remain work |

The common lesson is that **the physical substrate already contains the problem graph**. For a software autorouter, constructing and updating that representation is part of the runtime.

### Case study: plasma mazes constrain the discharge first

The glow-discharge and later plasma-maze studies demonstrate that a discharge can participate in solving an externally constrained connectivity problem. This is much closer to your proposal than ordinary lightning: walls or channels restrict the available routes before electrical behavior selects among them.

However, a maze demonstration is not an end-to-end PCB benchmark. A PCB implementation must translate arbitrary pads, tracks, keepouts, layers, and clearance rules into legal channels; express the desired weighted objective; and extract a manufacturable route. A rapidly visible discharge does not, by itself, establish a corresponding software runtime or optimality guarantee.

### Case study: memristors add memory to current flow

A memristive network changes conductance as a function of its electrical history. This enables feedback: activity can reinforce selected connections, while the chosen device law determines whether alternatives remain active or decay. The cited 2D/3D and NIST-listed studies make this a concrete shortest-path research direction.

The distinction from a plain resistor grid is essential. **Any optimization ability comes from the adaptation and threshold laws, not from Kirchhoff's laws alone.** For a faithful software comparison, include initialization, repeated state updates, required numerical accuracy, stopping criteria, and path extraction. Do not translate analog settling time into a CPU or GPU speed claim.

The threshold-discharge paper belongs beside these adaptive-network approaches. It suggests that carefully chosen nonlinear laws can be more useful computationally than realistic plasma chemistry. It does not remove the need to establish what cost those laws minimize.

**Decision:** if you prototype this family, begin with a small graph-level adaptive-conductance model. A full geometric plasma simulation is the wrong first experiment for a speed-critical autorouter.

## 4. Physarum And Lightning Search: Separate Proofs From Metaphors

### Physarum has both mathematical guarantees and IC applications

Physarum-inspired models represent a network of tubes carrying flow. In the standard formulation, edge flow depends on conductance, length, and pressure difference; conductance then adapts in response to flow. Conceptually, this combines an electrical-network solve with reinforcement and decay.

There is a meaningful theorem here: *Physarum can compute shortest paths: A short proof* proves that a standard model computes a shortest path in an **undirected weighted graph**. This is stronger than a heuristic visual resemblance, but its scope is that mathematical model and graph problem. It is not an automatic finite-runtime guarantee for every discretization or a guarantee for multi-terminal, multi-net PCB routing. [1]

### Case study: PORA routes obstacle-avoiding Steiner trees

PORA is direct integrated-circuit precedent. It constructs a tree connecting pin vertices while avoiding rectangular obstacles and reducing total wirelength. Its components include an obstacle-avoiding routing graph, a preconstructed Steiner structure, and a multi-perspective evaluation mechanism. [6]

The paper also exposes the practical cost of biological inspiration: acceleration techniques and dynamic parameters improve execution efficiency, while obstacles increase the routing-graph size. Its convergence experiments use circuits with **10 to 500 pin vertices**, with the cited convergence study conducted without obstacles. Thus, the useful precedent is an engineered routing algorithm incorporating Physarum behavior, not an unmodified biological simulation that effortlessly scales. [6]

Connecting several pins of one net is also different from assigning scarce space among electrically separate nets. A tree that shares branches is desirable within one net; the same sharing is a short circuit across different nets. That distinction prevents a single-net Steiner result from resolving whole-board congestion.

### Lightning Search Algorithm is a different category

The **Lightning Search Algorithm**, introduced in the optimization literature in 2015 and reviewed in *Lightning search algorithm: a comprehensive survey*, is a population-based metaheuristic using lightning-inspired search agents and update rules. It is not a numerical solution of streamer physics and is not inherently a graph shortest-path algorithm.

That distinction matters for implementation. Encoding complete routes as candidate solutions creates a separate optimization problem: candidate generation, obstacle repair, objective evaluation, and population updates all consume time. A lightning-inspired name supplies neither Dijkstra-like optimality nor a demonstrated advantage for KiCad.

For a speed-critical router, such a metaheuristic is more plausibly an outer-loop experiment for net ordering, topology selection, or parameter tuning than the inner solver for every connection. Even there, it needs comparison against simpler deterministic policies.

**Decision:** Physarum is the stronger research lead because it has explicit graph dynamics, a shortest-path theorem in a defined setting, and IC-routing precedent. Lightning Search Algorithm should remain a separately benchmarked heuristic, not evidence that discharge simulation will be fast.

## 5. First-Arrival Wavefronts And GPU Routing Offer The Best Fit

### The right physical analogy is often a wave, not a spark

If a wave travels through legal space at speed `F(x)`, its first-arrival time satisfies the eikonal equation:

```text
|grad(T(x))| = 1 / F(x)
```

Set propagation speed inversely to traversal cost, make obstacles impassable, and reconstruct a route by descending the arrival-time field. Unlike a harmonic potential, arrival time is directly associated with minimum accumulated travel cost in the modeled metric.

**Fast Marching** uses causality to accept arrival times in increasing order. A conventional heap-based implementation has `O(N log N)` complexity for `N` grid points. Fast Sweeping and **Fast Iterative Methods** trade different update schedules against ordering overhead; GPU FIM work explicitly studies parallel eikonal solving. These are numerical methods, so distinguish the continuous problem, its discretization, and numerical tolerance.

For PCB routing, anisotropy matters. A plain isotropic eikonal solver minimizes an isotropic travel-cost model, not automatically a rectilinear or octilinear PCB objective. Bend costs require direction-dependent state; vias require layer-transition edges. In many implementations, a graph wavefront is therefore the cleaner formulation.

### Case study: GAMER parallelizes familiar maze routing

GAMER uses alternating horizontal and vertical sweeps. Rows or columns provide independent work, and the sweep computation itself is parallelized. This replaces the assumption that a one-node-at-a-time priority queue is the only way to implement useful maze routing. [24]

Integrated with CUGR, the paper reports substantial maze-kernel acceleration but a smaller end-to-end improvement. The lesson is not "use a GPU at any cost"; it is that structured deterministic relaxations already capture much of the massively parallel propagation you hoped to obtain from a spark. [24]

| Prior work | Application and mechanism | Reported evidence | Relevance to KiCad |
|---|---|---|---|
| GAMER | GPU maze routing using horizontal/vertical sweeps | **19.85x** coarse maze, **2.59x** fine maze, **2.7x overall** in CUGR [24] | Strong inner-solver precedent; not an end-to-end KiCad result |
| FastGR | CPU-GPU global routing with heterogeneous task scheduling | **9.324x** L-shape kernel and **2.489x** runtime-oriented framework speedup against the paper's baselines [2] | Demonstrates the importance of scheduling and whole-router measurement |
| InstantGR | GPU-accelerated global routing | ICCAD **2024** paper and public implementation; repository documents GPU-specific compilation [5] | Useful implementation reference, not evidence of PCB-rule completeness |
| OrthoRoute | Repository describes a GPU-accelerated KiCad PCB autorouter | Public project identified; no independently established performance result is asserted here | Directly relevant implementation candidate to inspect and benchmark |

These measurements are not a cross-paper leaderboard: workloads, baselines, hardware, and routing stages differ. VLSI global routing generally allocates coarse routing resources; producing final PCB geometry introduces additional work.

### A separate PCB precedent combines fields and conflict resolution

The 2025 **UGPCB-CBS** paper treats PCB routing as multi-robot path planning on unstructured grids. It combines artificial-potential-field path generation, Delaunay triangulation, and conflict-based search. This is particularly relevant because it does not ask the potential field to solve every inter-net conflict by itself. [16]

**Decision:** prioritize GAMER-like sweeps, batched graph propagation, and field-guided conflict resolution. They are closer to the required software computation than realistic discharge dynamics.

## 6. Cost, Guarantees, And Congestion: What Each Method Actually Buys

Let `V` and `E` denote graph vertices and edges. The complexity comparisons below concern one search or solve on a specified representation, not complete-board runtime.

| Method | Computational structure | Optimality scope | Multi-net congestion |
|---|---|---|---|
| Lee/BFS maze routing | `O(V + E)` on an explicit graph | Shortest path for equal-cost edges | Requires routing order, rip-up, or a congestion mechanism |
| Dijkstra / A* | Typical binary-heap bound `O((V + E) log V)`; A* may explore much less | Nonnegative costs; A* needs an admissible heuristic and correct search handling | Can use updated congestion costs between searches |
| Fast Marching / eikonal | Conventional heap FMM `O(N log N)` | Arrival-time solution for the specified discretized metric; numerical approximation to the continuous problem | Needs capacity or conflict management outside the single field |
| Harmonic/resistor field | Sparse linear solve plus extraction | Field/flow solution, not generally a minimum-cost extracted path | Split flow is not a legal assignment of separate copper nets |
| Physarum/memristive dynamics | Repeated flow solves and state updates | Model-specific; a standard Physarum shortest-path result exists [1] | Requires a multi-commodity or negotiated-capacity extension |
| DBM/DLA-style growth | Repeated boundary growth and field updates, or random-walk sampling | No general cheapest-PCB-path guarantee | Branching and intersecting growth do not enforce net separation |
| Realistic streamer simulation | Coupled field, charge transport, and ionization calculations | Physical behavior, not PCB cost optimality | PCB constraints must still be added separately |
| Lightning Search Algorithm | Population updates and repeated objective evaluations | Metaheuristic rather than exact shortest-path guarantee | Depends on the encoding and conflict penalties |

The crucial comparison is not "physics versus algorithms." Every software physics model is an algorithm, with its own state size, iterations, synchronization, and stopping rule.

### Why realistic discharge is particularly expensive

The streamer review discusses fluid models with explicit and implicit time stepping. Explicit steps face CFL and dielectric-relaxation constraints; particle models can require enormous collision-processing work. Those calculations answer a much harder question than which legal graph edges connect two pads at minimum cost. [23]

A simplified DBM is cheaper, but typically recalculates or updates a global field as the conducting boundary grows. If you remove the expensive physics and replace growth by minimum accumulated arrival cost, you have moved toward a wavefront shortest-path solver. That is a useful simplification, not a failure of the original idea.

### Case study: PathFinder solves the problem a spark leaves behind

PathFinder initially permits routing-resource sharing, then raises costs based on current contention and congestion history. Nets are repeatedly ripped up and rerouted, forcing them to negotiate for scarce resources. Its original formulation also balances congestion and critical-path delay. [9][8]

This is a different layer of the problem from A*. A* or a wavefront can find an individual connection under current prices; the outer negotiation changes those prices so that individually attractive paths stop competing for the same bottleneck. PathFinder is a practical heuristic, not a general guarantee of globally minimum wirelength or successful routing of every feasible instance.

Simultaneously growing many simulated discharges would not avoid this issue. Without net identities and exclusion rules, they can merge. With exclusion rules, early growth can block later nets. With soft penalties and repeated updates, the model begins to resemble negotiated congestion again.

**Decision:** preserve a proven separation of responsibilities: shortest-path or candidate generation inside, congestion negotiation outside, geometric legality at commitment.

## 7. A Practical KiCad Architecture And A Cheap Discharge Experiment

### Start with the actual meaning of "cheapest"

For this application, I recommend defining a route objective explicitly, for example:

```text
cost = length_cost
     + via_cost
     + bend_cost
     + congestion_cost
     + optional electrical-quality penalties
```

Treat clearance violations, forbidden layers, and disallowed geometry as hard constraints, not merely expensive options. If bend cost depends on the incoming segment direction, include that direction in the search state. Model via transitions explicitly rather than treating the board as one planar image.

KiCad's requirements extend beyond connecting endpoints. Its documentation distinguishes copper clearance from physical clearance and includes length, skew, and propagation-delay checks. Even via contribution to length depends on the traversed layers and stackup settings. A field that reaches B is therefore not yet a valid KiCad route. [17]

### Recommended implementation sequence

| Component | Recommended role | Reason to include it |
|---|---|---|
| Sparse or adaptive routing graph | Represent legal channels, layers, and transitions | Avoid paying for a full fine-resolution board grid unnecessarily |
| Direct pattern routing | Try inexpensive obvious connections first | Reserve expensive search for genuinely constrained cases |
| Optimized A*/maze solver | Reliable fallback and correctness baseline | Gives a clear fixed-cost single-connection reference |
| Coarse potential or arrival-time fields | Suggest corridors and share global information | Potentially reduces fine search without simulating plasma |
| Negotiated congestion | Reprice overused channels and reroute | Addresses competition between nets |
| Geometry construction and DRC | Turn candidates into legal tracks and vias | Prevents graph approximations from becoming board violations |
| GPU batching or sweeps | Accelerate sufficiently large, regular workloads | Builds on GAMER/FastGR-style evidence rather than analogy alone [24][2] |

The most promising first hybrid is **coarse guidance plus exact local search plus congestion negotiation**. Keep a wider-search fallback so that an imperfect corridor predictor cannot silently make the router incomplete.

### Proposed experiment: thresholded conductance on a coarse graph

To test your original intuition cheaply, use a graph-level model rather than a plasma model. This is an engineering proposal, not a claimed published KiCad implementation:

1. Assign each legal edge a conductance derived from length and current congestion prices.
2. Excite one terminal pair and approximately solve the network potentials.
3. Reinforce selected high-activity edges using a chosen adaptation or threshold rule.
4. Extract several candidate corridors, not just a single greedy current path.
5. Run the ordinary legal shortest-path solver within those corridors.
6. Fall back to unrestricted search when necessary; update congestion between routing passes.

Warm-start the field after small changes and stop based on routing usefulness rather than unnecessary physical accuracy. Compare this against a cheaper nonadaptive field and against direct A*: adaptation must earn its extra iterations.

Measure **end-to-end runtime**, completion rate, wirelength, vias, bends, congestion iterations, DRC violations, memory, and runtime variability. Include graph construction, transfers, field solves, extraction, geometry refinement, and rerouting. Narrow bottlenecks, misleading wide corridors, many competing nets, and multilayer via trade-offs are particularly revealing failure cases.

**Decision:** proceed only if the hybrid reduces total work at comparable route quality. A visually convincing discharge is not the success criterion.

## 8. Synthesis: Keep The Propagation, Replace The Plasma

The approaches differ along three decisive dimensions: what they optimize, where they spend computation, and how they handle competition.

| Strategy family | Governing mechanism and scope | Principal trade-off | Best place in your router |
|---|---|---|---|
| Physical discharge / DBM / DLA | Local field-driven growth with evolving conductivity | Rich geometry, but uncertain relation to routing cost and repeated updates | Research prototype or candidate generator |
| Harmonic / electrical-flow fields | Global potential or flow solution | Useful alternatives and connectivity information, but not general shortest paths [19][21] | Coarse guidance and corridor ranking |
| Adaptive Physarum / memristor networks | Flow-dependent conductance feedback | Defined models can select shortest paths, but numerical convergence costs remain [1] | Experimental topology or corridor optimization |
| Eikonal / graph wavefront / A* | Minimum accumulated arrival cost or graph cost | Strongest alignment with a specified single-route objective | Main connection engine |
| Negotiated congestion / conflict resolution | Repeated repricing or explicit conflict handling | Additional iterations, but directly addresses shared resources [9][16] | Whole-board coordination |

The non-obvious tension is that **more physical fidelity usually moves you farther from the desired optimization problem**. A real discharge cares about ionization, fields, and channel evolution. Your router cares about legal copper geometry, vias, manufacturability, and competition among nets. A deliberately artificial propagation law can be more useful than a faithful one.

A second tension is that electrical and biological networks often benefit from distributing or sharing flow, while separate PCB nets must not share copper. The same mechanism that makes an analog network robust can make its output unsuitable without additional extraction and conflict resolution. Google's alternative-route generation and PORA's single-net Steiner construction illustrate useful but different objectives. [21][6]

Finally, GPU results show that there is no need to abandon conventional routing to obtain parallel propagation. GAMER accelerates maze routing itself, while FastGR demonstrates why scheduling and the nonaccelerated remainder determine the final benefit. [24][2]

**Bottom line, as of November 2026:** the discharge idea is scientifically legitimate and has relevant analog-computing relatives. But the evidence supports **GPU-friendly wavefronts, coarse fields, and adaptive conductance as selective accelerators**, not a claim that realistic spark simulation beats an optimized PCB router. For a very fast KiCad implementation, my first choice is an A*/maze baseline with negotiated congestion, followed by a GAMER-like parallel propagation experiment. My second experiment is a coarse thresholded-conductance corridor generator. Full streamer simulation would be last.

## References

### Discharge physics and threshold models

- Nijdam, Teunissen, and Ebert, *The physics of streamer discharge phenomena*, 2020. Streamer polarity, photoionization, electrostatic and transport models, and simulation constraints. [23]
- NIST, *Dielectric Breakdown*. DBM description and implementation reference. https://math.nist.gov/mcsd/savg/parallel/dielectric/index.html
- *A threshold mechanism ensures minimum-path flow in lightning discharge*, Scientific Reports. https://www.nature.com/articles/s41598-020-79463-z

### Potential fields and analog computing

- Connolly, *The applications of harmonic functions to robotics*, 1993. [19]
- Google Research, *Robust Routing Using Electrical Flows*, 2022. [21]
- *Glow discharge based device for solving mazes*. https://www.osti.gov/biblio/22303662
- *Maze-solving in a plasma system based on functional analogies to reinforcement-learning model*. https://pmc.ncbi.nlm.nih.gov/articles/PMC11006191/
- *Computing shortest paths in 2D and 3D memristive networks*. https://arxiv.org/html/1303.3927v1
- NIST, *Scalable method to find the shortest path in a graph with circuits of memristors*. https://www.nist.gov/publications/scalable-method-find-shortest-path-graph-circuits-memristors

### Biological, wavefront, and circuit-routing methods

- *Physarum can compute shortest paths: A short proof*, 2013. [1]
- *PORA: A Physarum-inspired obstacle-avoiding routing algorithm for integrated circuit design*. [6]
- *Lightning search algorithm: a comprehensive survey*. https://pmc.ncbi.nlm.nih.gov/articles/PMC7608214/
- *A Fast Iterative Method for Solving the Eikonal Equation on Triangulated Surfaces*. https://pmc.ncbi.nlm.nih.gov/articles/PMC3360588/
- Lin and colleagues, *GAMER: GPU-Accelerated Maze Routing*, IEEE TCAD, 2023. [24]
- *FastGR: Global Routing on CPU-GPU with Heterogeneous Task Graph Scheduler*, IJCAI 2023 extended abstract. [2]
- *InstantGR: Scalable GPU Parallelization for Global Routing*, ICCAD 2024, and public repository. [5]
- OrthoRoute, public GPU-accelerated KiCad autorouter project. https://github.com/bbenchoff/OrthoRoute
- *PCB routing on unstructured meshes with conflict-based search*, 2025. [16]

### Routing baselines and KiCad constraints

- McMurchie and Ebeling, *PathFinder: A Negotiation-Based Performance-Driven Router for FPGAs*. [8]
- Sharma and Hauck, *Accelerating FPGA Routing Using Architecture-Adaptive A* Techniques*. [9]
- KiCad PCB Editor documentation, version 10.0: clearance, via-length treatment, and length/skew/delay constraints. [17]

## References

1. *Physarum can compute shortest paths: A short proof - ScienceDirect*. https://www.sciencedirect.com/science/article/pii/S0020019012002621
2. *FastGR: Global Routing on CPU-GPU with Heterogeneous Task Graph Scheduler (Extended Abstract) | IJCAI*. https://ijcai.org/proceedings/2023/720
3. *Dielectric Breakdown*. https://math.nist.gov/mcsd/savg/parallel/dielectric/index.html
4. *Streamers, sprites, leaders, lightning: from micro- to macroscales*. https://ir.cwi.nl/pub/12801/12801D.pdf
5. *GitHub - cuhk-eda/InstantGR: GPU-Accelerated Global Router · GitHub*. https://github.com/cuhk-eda/InstantGR
6. *PORA: A Physarum-inspired obstacle-avoiding routing algorithm for integrated circuit design - ScienceDirect*. https://www.sciencedirect.com/science/article/pii/S0307904X19306158
7. [
            Lightning search algorithm: a comprehensive survey - PMC
        ](https://pmc.ncbi.nlm.nih.gov/articles/PMC7608214)
8. *PathFinder: A Negotiation-Based Performance-Driven Router for FPGAs*. https://cecs.uci.edu/~papers/compendium94-03/papers/1995/fpga95/pdffiles/6a.pdf
9. *Accelerating FPGA Routing Using Architecture-Adaptive A* Techniques*. https://people.ece.uw.edu/hauck/publications/A_star.pdf
10. [
            A FAST ITERATIVE METHOD FOR SOLVING THE EIKONAL EQUATION ON TRIANGULATED SURFACES - PMC
        ](https://pmc.ncbi.nlm.nih.gov/articles/PMC3360588/)
11. [
            A threshold mechanism ensures minimum-path flow in lightning discharge - PMC
        ](https://pmc.ncbi.nlm.nih.gov/articles/PMC7801417/)
12. *Scalable method to find the shortest path in a graph with circuits of memristors | NIST*. https://www.nist.gov/publications/scalable-method-find-shortest-path-graph-circuits-memristors
13. *Glow discharge based device for solving mazes (Journal Article) | OSTI.GOV*. https://www.osti.gov/biblio/22303662
14. [
            Maze-solving in a plasma system based on functional analogies to reinforcement-learning model - PMC
        ](https://pmc.ncbi.nlm.nih.gov/articles/PMC11006191)
15. *Computing shortest paths in 2D and 3D memristive networks*. https://arxiv.org/html/1303.3927v1
16. *PCB routing on unstructured meshes with conflict-based search | The Journal of Supercomputing | Springer Nature Link*. https://link.springer.com/article/10.1007/s11227-025-07569-0
17. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
18. *InstantGR: Scalable GPU Parallelization for Global Routing | Proceedings of the 43rd IEEE/ACM International Conference on Computer-Aided Design*. https://dl.acm.org/doi/10.1145/3676536.3676787
19. *The applications of harmonic functions to robotics - Connolly - 1993 - Journal of Robotic Systems - Wiley Online Library*. https://onlinelibrary.wiley.com/doi/10.1002/rob.4620100704
20. *Fast and Accurate Routing Demand Estimation for Efficient Routability-driven Placement*. https://www.cecs.uci.edu/~papers/date07/PAPERS/2007/DATE07/PDFFILES/08.7_1.PDF
21. *Robust Routing Using Electrical Flows*. https://research.google/blog/robust-routing-using-electrical-flows/
22. [
        InstantGR: Scalable GPU Parallelization for 3-D Global Routing
      -  Hong Kong Baptist University](https://scholars.hkbu.edu.hk/en/publications/instantgr-scalable-gpu-parallelization-for-3-d-global-routing)
23. *The physics of streamer discharge phenomena*. https://ir.cwi.nl/pub/30029/30029.pdf
24. *GAMER: GPU-Accelerated Maze Routing*. https://appsrv.cse.cuhk.edu.hk/~sjlin/GAMER%20TCAD2023.pdf
