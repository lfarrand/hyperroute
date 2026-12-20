# HyperRoute's Untapped Geometry and Topology Acceleration Paths

*Assessment dated 21 November 2026. Published timings below are results for the authors' routers, not predictions for HyperRoute. Implementation costs, transfer judgments, and falsification tests are engineering assessments.*

## Executive Summary

- **Dion Offers The Cleanest Small-Change Evidence**: Replacing a binary-tree channel representation with a doubly linked list and moving cursor "halved the running time on most problems." This is a same-program data-structure result, not a comparison between unrelated routers -> prototype locality-aware interval storage before attempting a gridless rewrite. [12]
- **Finch Demonstrates Weighted Gridless PCB Routing**: The 1985 router handled a **285-connection, 96-net, two-layer PCB**; its second multipass result reached **100.0% valid** in a reported **13.6 minutes** on a **VAX 11/750**. Its costs already included vias, preferred directions, conflicts, and pass-dependent terms -> study obstacle-scaled search, but do not treat gridless routing as automatically compatible with arbitrary cellwise congestion. [13]
- **MIGHTY Makes Local Modification Concrete**: One published example required **2.7 seconds** of routing and **1.3 seconds** of post-processing. The comparison against WEAVER's **1,390.0 seconds** used different VAX models -> borrow weak modification as a bounded repair operator, not the implied headline speedup. [7]
- **Historical Completeness Is Not Weighted Optimality**: Heyns, Sansen, and Beke explicitly distinguish their guaranteed-solution line expansion from line search -> use long-range geometric exploration as an accelerator only after accounting for intermediate weighted costs and arrival direction. [5]
- **Three-Dimensional Geometry Is Relevant, But Not A Proven Speedup Here**: The **2026** 3D LineExplore paper uses continuous-space exploration, radar-inspired candidate generation, and multilayer path selection -> investigate candidate corridors, without importing its candidate-set optimality language as a guarantee for HyperRoute's grid objective. [23]
- **The Rust Port Is Not Evidence That Rust Is The Optimization**: fastroute's porting plan explicitly targets the "same algorithms" -> distinguish representation and implementation changes from a language-level speedup claim. A complete comparable timing record is not established in the findings below. [16]
- **Topology Should Reject Impossibility, Not Promise Legality**: Your **eight-direction, multilayer, direction-state** search requires more than planar connectivity. Use topology for conservative cut bounds, ordering, and candidate generation; retain exact geometric checking and a deterministic fallback.

**Bottom line:** the strongest recovered quantitative evidence is historical and unusually relevant to PCB routing. The modern-paper coverage below is partial: several requested experimental records, including TritonRoute-WXL scaling and SURF incremental-DRC timings, remain unresolved. I identify those gaps rather than supply abstract-only speedups or guessed hardware.

## 1. Historical Line Search: Useful Compression, Dangerous Cost Assumptions

The important distinction is between **compressing the representation of a search** and **discarding alternatives from that search**. The former can preserve HyperRoute's objective; the latter can silently replace it. This matters especially when a geometrically open corridor contains nonuniform congestion costs.

### Heyns' guaranteed line expansion is not a weighted-cost guarantee

W. Heyns, W. Sansen, and H. Beke's *A Line-Expansion Algorithm for the General Routing Problem with a Guaranteed Solution*, DAC 1980, expands a line in the direction perpendicular to that line. The publication describes a single-layer method, minor modifications for two layers, and an extension initiating searches in multiple directions simultaneously. Its explicit advantage over line search is "the guarantee that always a solution will be found if one exists." [5]

That is a **feasibility statement**, not evidence that an implementation can skip arbitrary weighted cells while preserving minimum negotiated cost. For HyperRoute, a long transition must account for every underlying move, any bend at its entrance and exit, and all relevant via opportunities. If those conditions are not represented, the transition changes the problem.

The recovered publication record does not supply the experiment tables or hardware needed to quote a defensible Lee-versus-Heyns speedup. Consequently, the recommendation is a bounded experiment in search compression, not a replacement search engine. [5]

### Transfer audit of the early methods

The following are **engineering transfer assessments**, not claimed measurements from the original papers. Original timing and memory comparisons for these entries were not established in the recovered evidence.

| Requested method | Mechanism worth examining | Compatibility with changing, nonuniform costs | HyperRoute recommendation and likely failure |
|---|---|---|---|
| Hightower, 1969 line probe | Replace cell-by-cell exploration in open space with long geometric probes and escape points | A probe must accumulate the actual metric; stopping only at geometric events can omit useful cost or via events | Medium/high effort. Candidate-route generator first; likely failure is many probes around dense obstacles or loss of relevant alternatives |
| Mikami-Tabuchi, 1968 | Organize successive line-search levels rather than an area-sized cell wavefront | Minimum line-search level is not minimum negotiated cost or minimum bend-aware cost | Medium/high effort. Do not substitute its ordering for HyperRoute's objective without a separate proof |
| Hadlock, 1977 minimum detour | Prioritize moves by detour from a target under a restricted grid metric | Its usual detour interpretation does not directly represent arbitrary congestion, bend, diagonal, and via costs | Low prototype cost, low priority as a replacement search; consider only a restricted candidate generator |
| Akers, 1967 coding | Encode regular wavefront information compactly rather than store a full distance at every cell | Compact wave labels do not replace arbitrary weighted distances and direction-state labels | Potentially relevant to scratch flags and predecessor representation, not a justification for deleting weighted search state |
| Hoel, 1976 Lee-router queues | Reduce frontier bookkeeping and storage for regular wave propagation | Queue correctness depends on the ordering induced by the metric | Not an additional recommendation here: general queue alternatives were already covered, and no new primary measurement was recovered |
| Heyns-Sansen-Beke, 1980 | Propagate lines, not isolated cells; retain a guaranteed-solution search construction | Feasibility transfers only under the represented geometry; weighted optimality needs additional work | Medium/high effort. Most promising as explicit corridor compression with fallback [5] |

The decisive test is not whether the method draws a shorter-looking search trace. It is whether **total cost evaluation plus graph maintenance** is cheaper than the cell expansions it removes.

One useful negative result follows directly from the metric. On a four-neighbor unit grid, a path's length can be expressed as Manhattan distance plus twice its number of away-from-target steps. That identity is an elementary derivation, but it stops representing HyperRoute's objective once diagonals, heterogeneous penalties, bends, and vias enter. A familiar minimum-detour algorithm therefore does not become a general weighted A* replacement merely by adding a congestion term.

**Decision:** retain the line-expansion family as a source of geometric compression ideas. Do not prioritize historical wavefront coding or detour ordering as whole-search replacements.

## 2. Finch, MIGHTY, and Dion: Three Quantified Cases That Transfer Differently

### Finch: obstacle-scaled storage with genuinely weighted PCB routing

A. C. Finch, K. J. Mackenzie, G. J. Balsdon, and G. Symonds' *A Method for Gridless Routing of Printed Circuit Boards*, DAC 1985, describes a "single or multi-pass, cost-driven, multilayer, flood and backtrack type router" with "no defined cell size." Expansion areas grow as large as possible, and exploration crosses perimeter edges or candidate via sites. [13]

The obstacle structure is a **four-dimensional binary tree** whose leaves contain rectangular representations of wires, vias, and obstacles. One tree covers all layers; rings represent net and routed-subnet connectivity. Its storage depends on obstacle count rather than a defined grid resolution. Search activity records retain expansion edges, costs, cost points, back pointers, and expansion-area pointers. [13]

This is not a uniform-cost toy. Its cost terms include preferred and non-preferred wire length, vias, conflicts with unrouted and routed nets, target distance, previous-pass completion, and pass number. Some terms are nonlinear, and later passes reorder nets by previous cost before ripping up and rerouting. [13]

| Finch experiment | Source's reported result | Interpretation |
|---|---|---|
| PCB scale | **285 connections, 96 nets, two layers** | Actual PCB routing, not road-network or FPGA evidence |
| Hardware | **VAX 11/750** | Historical absolute runtime only |
| Single pass | "**96.8% of the connections in 13 minutes**" | Not complete routing |
| Multipass, pass 1 | **95.1% valid**, **80 vias**, **1,050 segments**, **15.0 minutes** | A separate multipass result |
| Multipass, pass 2 | **100.0% valid**, **93 vias**, **1,151 segments**, **13.6 minutes** | Do not present second-pass time as whole-job time |

All figures are reported in the paper's experiment section. [13] They demonstrate feasibility and trade-offs, but do **not** establish a measured speedup over HyperRoute, Lee routing, or an otherwise identical uniform-grid implementation.

**Transfer judgment:** high potential, high implementation cost. The obstacle-scaled representation is attractive as board area grows, but a tile may need subdivision wherever negotiated costs vary. Clearance can remain exact; equivalence to the existing grid objective requires considerably more than exact collision checks.

### MIGHTY: modification instead of repeated global rediscovery

The MIGHTY report makes the requested weak/strong distinction operational. **Weak modification** relocates existing path portions while preserving existing connections. **Strong modification** removes part of existing connections, connects the blocked net, and reschedules the disconnected nets. Alternatives receive relocation or removal costs, and the router chooses a minimum-cost modification among those examined. [7]

The reported cost model uses **30** for a via, **2 per unit** for preferred-direction wire, and **50 per unit** for non-preferred-direction wire. The report also discusses protecting important nets through high modification costs. This supports heterogeneous cost reasoning, but does not establish support for HyperRoute's full dynamically changing, arrival-direction-state objective. [7]

The experiments ran on a **DEC VAX 11/785 under 4.3BSD UNIX**. For one example, routing took "**2.7 seconds**" and post-processing "**1.3 seconds**"; the report compares WEAVER's "**1,390.0 seconds**" on a **VAX 11/780**. Because hardware differs and the complete benchmark identity is not established here, a numerical speedup ratio would be misleading. [7]

**Transfer judgment:** implement only a bounded weak-modification operator first. A local shove or slide can avoid a fresh maze search without disconnecting a routed tree. The main failure mode is displacement cascading into a large neighborhood; strong modification can become another expensive rip-up policy unless carefully bounded.

### Dion: the modest data-structure change is the strongest low-cost lead

Jeremy Dion's *Fast Printed Circuit Board Routing*, DEC WRL, 1988, reports that the `grr` router routed **all thirteen Titan boards**, with "**run times of 5 to 30 minutes of VAX 11/785 CPU time and no failures**." That is useful deployment evidence, but not a controlled algorithm comparison. [12]

The sharper result is internal: changing channel storage from a binary tree to a **doubly linked list with a moving head-of-list pointer** "**halved the running time on most problems**." The useful mechanism is coherence between successive local queries, not a universal claim that lists outperform trees. [12]

For HyperRoute, the corresponding experiment is a row- or corridor-local ordered obstacle/interval representation with stable identities and a cursor for nearby queries. Do not blindly reproduce pointer chasing: compact indexed storage may better suit the current machine. The likely failure is that A*'s access pattern lacks the locality that made Dion's cursor effective.

Dion also explicitly notes limitations involving different trace widths and non-rectilinear geometry. Those restrictions prevent treating the historical system as an immediately reusable PCB geometry engine. [12]

**Decision:** prioritize Dion-style local access coherence, then bounded MIGHTY-style weak modification. Treat Finch-style graph replacement as a larger architectural experiment.

## 3. Gridless, Tile-Based, and Implicit Graphs: Separate Three Different Promises

"Gridless" can mean fewer search states, less geometry storage, or freedom from a uniform coordinate lattice. These are different benefits, and none alone proves lower total runtime under changing congestion.

Finch provides a concrete example: its geometry storage scales with obstacle count, while its search activity structure still stores costs and expansion history. Reducing the geometric representation does not remove the need to represent competing weighted paths. [13]

### Freerouting and fastroute: what is established, and what is not

The requested fastroute `PORTING.md`, `IMPROVEMENTS.md`, and `PERFORMANCE.md` were located and opened. The port plan states a goal of faithfully porting the headless routing engine with the "same algorithms." [16] That is evidence against attributing any gain simply to a new routing algorithm or to Rust itself.

A complete, comparable benchmark record from those files is not established in this answer. In particular, I cannot responsibly quote a Java-versus-Rust speedup, name the hardware, or attribute a particular percentage to an expansion-room optimization. The prior verified repository description also limits its parallel determinism claim to **a given thread count**, which is weaker than HyperRoute's requirement. [24]

**Transfer judgment:** expansion-room representation remains a candidate for reducing area-dependent work, but this follow-up does not establish a measured fastroute change worth copying. A port's successful output comparison in one mode would also not establish byte identity across thread counts, operating systems, or floating-point implementations.

### Implicit graphs: materialize only the connectivity that search needs

The recovered NEMO paper is Yih-Lang Li, Hsin-Yu Chen, and Chih-Ta Lin's *NEMO: A New Implicit-Connection-Graph-Based Gridless Router With Multilayer Planes and Pseudo Tile Propagation*, **IEEE TCAD, April 2007**. Its title identifies the relevant combination: implicit connection graphs, multilayer planes, and pseudo-tile propagation. [11]

The potential HyperRoute benefit is architectural: avoid materializing or touching every cell in large open areas. However, an implicit geometric graph must still expose enough alternatives to represent a low-cost route through a spatially varying penalty field. An obstacle-free area is not necessarily a cost-uniform area.

| Requested family | Finding established here | Nonuniform-cost and implementation assessment |
|---|---|---|
| Ousterhout corner stitching, 1984 | Original measured storage/runtime comparison not established | Useful candidate geometry substrate; it does not itself solve weighted path search. High integration cost |
| Later tile-plane routers; Ohtsuki; Margarino tile expansion; Sato gridless routers | Individual primary experimental records not established | Evaluate only after identifying how each represents cost variation inside a tile; no measured recommendation |
| Freerouting/Wirtz expansion rooms | Relevant architectural family; no recovered quantitative comparison here | Potentially fewer geometric states, but a major replacement rather than a local optimization |
| fastroute port | Port plan targets the same algorithms; thread-count-independent determinism is not established [16][24] | Inspect individual changes, not aggregate language claims; no defensible speedup figure here |
| Cong-Fang-Khoo DUNE / implicit ECO routing | Requested primary timing, graph-size, and hardware record not established | Lazy graph construction could reduce memory traffic; congestion-dependent graph refinement may erase savings |
| Zheng-Wu-Wing implicit graphs | Primary quantitative comparison not established | Same requirement: enough states for the metric, not merely obstacle connectivity |
| NEMO / nonuniform-grid routing | Multilayer implicit-graph and pseudo-tile formulation identified [11] | Worth a larger-board prototype; no quoted speedup without the experiment table |
| Dion-Monier contour routing | Contour report located, but its experimental record is not established here | Do not substitute Dion's earlier `grr` measurements for Contour's results |

The actionable distinction is **geometry reuse versus metric reuse**. Fixed placement favors reusable geometry, but changing negotiated costs can force a finer search representation even when no physical obstacle changes.

**Decision:** an implicit or tile graph is most attractive for future, much larger boards. First measure how much of today's expansion count lies in geometrically open but cost-heterogeneous space.

## 4. Modern Detailed Routing: Adaptive Guides Are A Lead, Scaling Claims Remain Open

The new primary paper identified here is Zhongdong Qi, Shizhe Hu, Qi Peng, Hailong You, Chao Han, and Bei Yu's *High-Performance Detailed Routing With Route-Based ILP and Adaptive Global Guides*, **IEEE TCAD, volume 45, number 10, October 2026**. [18]

The genuinely new direction for this follow-up is **adaptive global guides**, not another recommendation to solve candidate routes with ILP. The latter was already covered. The paper's title establishes adaptive guides as part of its approach, but the complete numerical contribution of guides alone is not established in the evidence available for this answer. [18]

For HyperRoute, a guide can be interpreted as an engineering experiment in reducing the region searched. The safe version is progressive: try a deterministic corridor, enlarge it under a fixed work budget, and retain unrestricted fallback. Such a method can remain DRC-safe while producing a different valid route from unrestricted A*; exact clearance does not establish identical optimization results.

| Requested router | Quantitative result established here | Consequence for HyperRoute |
|---|---|---|
| TritonRoute | No defensible thread-scaling series recovered | Do not quote a speedup or claim thread-count-independent output |
| TritonRoute-WXL | No complete benchmark/hardware/thread-count table recovered | Region-level parallelism remains an unquantified lead in this follow-up |
| Dr.CU 2.0 | No distinct version-specific measurement established | No repetition of the earlier Dr.CU discussion |
| RDTA | No original performance record established | Track-assignment benefit cannot be inferred from a paper title or acronym |
| Qi et al., TCAD 2026 | Adaptive global guides identified; isolated guide speedup not established [18] | Prototype guide-restricted search only as a measured heuristic with fallback |

There are two separate determinism questions. A router can be repeatable for one thread count while producing different results when the partition, scheduling, or number of workers changes. Even a deterministic region schedule does not by itself establish cross-platform byte identity if geometry comparisons or accumulated costs differ.

The useful experiment therefore fixes the logical region decomposition independently of worker count, canonicalizes boundary results, and checks output equality across configurations. Those are proposed requirements for HyperRoute, not claims made here about TritonRoute's implementation.

**Decision:** adaptive guides deserve a bounded CPU experiment. No evidence-backed recommendation for adopting a particular modern router's parallel region scheme can be made from the recovered scaling records.

## 5. Package, RDL, and PCB Papers: Relevant Leads, Uneven Measurement Coverage

### Free assignment is not HyperRoute's problem

A package router may gain flexibility by choosing which terminal connects to which landing site. That changes the optimization problem if HyperRoute's netlist fixes the endpoints. Fixed physical placement is necessary but not sufficient: **fixed connectivity** must also be preserved.

The useful transfer is therefore narrower: reuse a geometric abstraction, channel-capacity model, or candidate-generation rule while keeping HyperRoute's prescribed terminals. Do not carry over a free-assignment runtime or completion claim as evidence for preassigned PCB routing.

| Primary work identified | Domain and relevant idea | Runtime, scale, hardware status | Transfer limitation |
|---|---|---|---|
| *Mixed-structure Double-sided Redistribution Layer Routing for Glass Interposer-based 5.5D ICs* | Glass-interposer RDL routing | Full comparable numerical record not established here | Double-sided/package structure is not the PCB layer model |
| *Adaptive Redistribution Layer Routing for Chiplet-Package Co-Design in 2.5D System* | RDL/package co-design | Numerical record not established here | Co-design freedom must not be imported into fixed-placement, fixed-net routing |
| *Redistribution Layer Routing with Dynamic Via Insertion Under Irregular Via Structures*, DAC 2024 | Irregular via structures | Numerical record not established here | HyperRoute must preserve its legal via sites and exact clearance model |
| *Obstacle-Aware Length-Matching Routing for Any-Direction Traces in Printed Circuit Board*, DAC 2024 | PCB any-direction length matching | Numerical record not established here | Any-direction output changes the present eight-direction search space |
| *Obstacle-Avoiding Length-Matching Bus Routing Considering Nonuniform Track Resources*, 2020 | Bus routing and resource allocation | Numerical record not established here | Group-level reservation must include actual widths, spacings, and branch topology |
| *LP-Based Area Assignment for Length-Matching Routing of Complex Multilayer PCBs with Any-Direction Wires* | Multilayer PCB length-matching area allocation | Numerical record not established here | Area feasibility alone does not establish a realizable DRC-clean tuning pattern |

These are research candidates, not measured acceleration recommendations. In particular, this follow-up does not establish a 2020-2026 Lin/Fang/Chang triangulation-channel result with the complete timing, capacity model, and hardware needed for a fair transfer claim.

### 3D LineExplore: a concrete geometric alternative, without an invented speedup

Sun, Zhang, Xu, and colleagues' *3D LineExplore: a 3D line exploration method for multi-layer PCB geometric routing* was published in **Scientific Reports 16, article 6588, on 29 January 2026**. The paper describes continuous-space exploration, a radar-inspired scanning algorithm, and obstacle-avoidance heuristic optimization across layers. [23]

At each expansion, scanning generates candidate exploration points. The algorithm evaluates their costs, updates predecessor information when a better route is found, and selects the minimum-total-cost candidate from a priority queue. Its claimed mechanism is therefore **a different neighborhood representation**, not the elimination of graph search. [23]

The most useful HyperRoute interpretation is to generate a sparse collection of candidate corridors and layer transitions, then evaluate them under the actual negotiated metric. The critical caveat is that finding the best path through generated exploration points does not establish that every optimum of HyperRoute's weighted direction-state grid is represented.

No runtime, expansion-count, benchmark-size, or hardware figure from LineExplore's experimental tables is established in this answer. It should not receive a fabricated speedup simply because it is the most directly relevant recent PCB paper.

For bus routing and length matching, my proposed adaptation is similarly bounded: reserve or rank candidate space at group level, then let exact geometry validate individual traces. The likely failure is optimistic area accounting: a region can contain sufficient area but lack the topology or clearance needed for the required meanders.

**Decision:** use these papers to define experiments in candidate generation and space allocation. The recovered evidence does not support ranking their published speedups against one another.

## 6. Topological Tests: Conservative Rejection Beats Premature Commitment

The useful topological accelerator is a test that cheaply proves a contemplated route assignment impossible, or identifies a scarce passage before repeated maze searches discover the same conflict. It is not a test that merely shows the abstract net graph is planar.

### Cut capacity as a necessary condition

Consider a region separated from its destinations by a narrow set of passages. If the required crossings exceed an **upper bound** on all legal passage capacity, that assignment is impossible. This is a proposed conservative formulation for HyperRoute, not a recovered numerical result from Maley, Leiserson-Maley, or Cole-Siegel.

The direction of the bound matters. Overestimating capacity weakens rejection but remains safe; underestimating capacity can reject a legal solution. Every relevant layer transition must be included before calling the cut closed, and mixed trace widths and clearances prevent blindly treating capacity as a count of unit wires.

A useful first case is a component escape region with a small, explicitly enumerated set of exits. Compute optimistic capacity from fixed geometry, prioritize nets with few alternatives, and use the result for ordering before allowing it to reject any route assignment. Fixed placement makes this preprocessing reusable; changing negotiated penalties do not change an impossibility caused solely by physical capacity.

### Homotopy classes are not automatically a smaller search

The primary works identified include Bhattacharya, Likhachev, and Kumar's *Topological Constraints in Search-based Robot Path Planning* and the later *Search-based Path Planning with Homotopy Class Constraints in 3D*. The requested runtime and hardware comparisons were not established here, so no robotics speedup is quoted.

The transfer risk is structural: distinguishing route classes can add state rather than remove it. A class signature is useful when it prevents repeatedly proposing geometrically equivalent detours, but restricting the search to a few classes can exclude the best negotiated route. In a multilayer PCB, a via can also change which planar distinctions matter.

| Requested topological family | Appropriate accelerator role | Hard-constraint warning | Evidence status here |
|---|---|---|---|
| Maley / Leiserson-Maley river routing | Recognize restricted, ordered routing regions | Conditions for a restricted river problem are not general multilayer PCB conditions | Original theorem assumptions and measurements not fully established |
| Cole-Siegel / cut-based routability | Necessary-condition rejection or scarcity ordering | Include every legal exit and use optimistic capacity before rejecting | No defensible practical speedup recovered |
| Planarity tests | Detect incompatibility in a specified single-layer embedding model | Planarity alone ignores finite widths, clearances, pads, and legal vias | Analytical candidate, not a measured recommendation |
| H-signature / homotopy enumeration | Diversify or deduplicate candidate routes | Can enlarge state; class restriction changes completeness or objective coverage | Primary works identified, numerical transfer unestablished |
| Via minimization and layer assignment | Rank planar sketches before expensive 3D realization | A cheap assignment must not silently forbid a better or necessary 3D route | No universal cheap exact formulation established here |

**Decision:** begin with local, conservative capacity bounds and ordering. Defer full homotopy-state search until repeated same-topology failures are measured as a substantial cost.

## 7. Historical Coverage Gaps That Should Not Become Recommendations

Several requested names remain important leads, but the evidence recovered here does not justify filling in missing numbers or attaching another router's measurements to them.

| Requested source or family | Unresolved fact | What can responsibly be concluded |
|---|---|---|
| Marek-Sadowska; Kuh and Marek-Sadowska global routing | Specific primary algorithm, benchmark, hardware, and detailed-routing transfer | No new measured recommendation; global-routing performance would need explicit separation from PCB detailed routing |
| Burstein and Pelavin, 1983 hierarchical wire routing | Original experiment and graph-maintenance costs | No numerical gain established; hierarchy alone was already covered |
| Cooper & Chyan / SPECCTRA | Primary internal algorithm measurements and specific patent claims | Commercial reputation is not a benchmark; no verified speedup supplied |
| Expired Cooper/Chyan/Cadence patents | Claim-by-claim legal status and relevance to the proposed implementation | Do not assume all shape-based-routing patents are expired or that expiry of one family clears another |
| SURF, Dai-Dayan-Staepelaere | Requested incremental-DRC operation counts, timings, and hardware | No numeric incremental-DRC claim is established here; do not substitute unrelated routing timings |
| Lunow/Polyakov TopoR publications | Verified original algorithm description and controlled comparison | No claimed TopoR speedup or deterministic-transfer guarantee |
| Bazylevych flexible routing | Specific primary implementation and measurement | No quantified recommendation |
| Sato; Ohtsuki; Margarino | Distinct algorithms, dates, and experimental records | Do not collapse several gridless/tile approaches into one invented result |
| Dion-Monier Contour | Original contour-routing measurements | Do not reuse the thirteen-board `grr` result as a Contour benchmark |

The strongest lesson from the quantified historical cases is narrower than "old routers were faster." Finch reduces dependence on grid resolution; MIGHTY changes the repair operation; Dion changes local data access. Those are different mechanisms with different failure modes. [13][7][12]

**Decision:** these unresolved items should not displace the better-supported experiments below. In particular, there is no verified SURF incremental-DRC speedup or SPECCTRA patent-derived acceleration claim to rank at present.

## 8. Synthesis: Geometry Compression, Local Repair, and Topology Solve Different Bottlenecks

The non-obvious tension is that **geometry compression can conflict with metric fidelity**. Finch's large expansion areas are attractive when geometry determines the important events, while HyperRoute's negotiated penalties can introduce important events inside otherwise empty space. Its cost-driven formulation makes Finch relevant, but does not prove equivalence to a cellwise weighted grid. [13]

A second tension is that **preserving connectivity is not preserving geometry**. MIGHTY's weak modification retains existing connections while moving paths; that can reduce rediscovery, but every affected trace still needs geometric validation. Strong modification relaxes even the connectivity preservation and therefore resembles a larger repair transaction. [7]

| Strategy | Primary mechanism | Best scope | Main trade-off | Evidence and horizon |
|---|---|---|---|---|
| Dion-style coherent interval access | Cheaper nearby geometry queries | Existing CPU backend | Benefit depends on query locality; lists can hurt cache behavior | Same-program historical runtime claim; near-term experiment [12] |
| MIGHTY-style weak modification | Avoid a fresh maze search by moving a small existing neighborhood | Endgame and repair | Cascading edits and expensive exact checks | Quantified historical router example, not isolated operator speedup; near-term bounded prototype [7] |
| Finch-style expansion areas / implicit graphs | Fewer geometry-dependent states | Large open boards and finer resolutions | Cost heterogeneity may force subdivision | Actual PCB experiment, no controlled grid speedup; larger architectural work [13] |
| Adaptive guides / LineExplore-style candidates | Search fewer regions or geometric alternatives first | Long connections and repeated repair attempts | Missed alternatives require fallback; preprocessing may dominate | Relevant primary formulations, no usable isolated timing here [18][23] |
| Conservative topological capacity tests | Reject impossible assignments or order scarce resources | Escape regions and narrow passages | Safe optimistic bounds may reject very little | Proposed HyperRoute adaptation; speculative practical gain |

The practical sequence is therefore **cheaper queries, then bounded local repair, then fewer represented states**. Topological tests are useful only if they remove enough failed work to repay their construction and maintenance.

One final distinction is essential: your requirement is byte-identical output **across execution configurations**, not necessarily byte identity to today's router. Local repair or a different graph can satisfy the former while changing the selected route. If backward identity is also required, these become ordering-only or proof-preserving optimizations, a much stricter project.

## 9. Five Ranked Experiments, Each With A Falsification Measurement

These are ranked by expected gain per implementation effort, discounted for evidence quality. Only the first three have a reasonably direct connection to the quantified historical cases; the last two have substantially weaker measured support.

| Rank and scope | Experiment | Evidence behind it | Required constraint treatment | Measurement that would falsify it |
|---|---|---|---|---|
| **1. Usable now: coherent interval access** | Prototype stable, row/corridor-local obstacle intervals with a nearby-query cursor; compare indexed storage against the existing lookup path | Dion's representation change "halved the running time on most problems" [12] | Preserve exact query answers and canonical iteration order; do not let container order alter route ties | **Falsified if total geometry-query time, including updates, does not fall**, or total routing time rises despite identical answers |
| **2. Usable now: bounded weak modification** | Before a costly repair search, try a deterministic bounded set of local slides/shoves that retain existing connections | MIGHTY explicitly implements weak modification; reported example **2.7 s routing + 1.3 s post-processing**, but no isolated operator gain [7] | Fixed edit order and work budget; exact validation of the entire affected neighborhood; rollback on failure | **Falsified if avoided A* expansions do not repay proposal generation, validation, rollback, and later repair costs**, or route quality/completion regresses |
| **3. Larger boards: obstacle-scaled corridor graph** | Build an implicit/expansion-area graph for a representative subset of long searches, retaining grid fallback | Finch's obstacle-count-based storage and **285-connection** PCB demonstration [13] | Represent direction state and actual weighted path costs; exact geometry; include graph rebuild costs | **Falsified if graph construction, metric refinement, and fallback cost exceed saved expansion time**, especially after adding realistic history-cost variation |
| **4. CPU prototype: adaptive candidate corridors** | Try deterministic guide-restricted searches, widen under fixed work budgets, then fall back | Adaptive guides in Qi et al.; continuous-space candidate generation in LineExplore; no isolated speedup established here [18][23] | Preserve fixed endpoints and exact checks; acknowledge changed route selection; count all failed guided attempts | **Falsified if total expansions and runtime increase after counting failed narrow searches**, or completion/via/length trade-offs become unacceptable |
| **5. Speculative: local optimistic cut capacity** | Precompute optimistic escape/passage capacities and initially use them only to order difficult connections | Analytical transfer proposal, not a recovered practical speedup | Include all layers and legal transitions; rejection requires a genuine impossibility certificate | **Falsified if preprocessing and maintenance exceed the failed searches avoided**, or if any rejected assignment is later shown routable |

For every experiment, record total wall time, expansions, geometry-query time, exact-validation time, memory use, completion, wire length, vias, and byte equality across thread counts and platforms. Runtime is an evaluation metric, not a search stopping rule.

**Final recommendation:** implement **#1** first and instrument **#2** next. Do not start a full gridless rewrite, adopt a topology restriction, or promise a modern-paper speedup until the smaller experiments demonstrate where HyperRoute actually spends avoidable work.

## References

1. *SURF: Rubber-Band Routing System for Multichip Modules: IEEE Design & Test: Vol 10, No 4*. https://dl.acm.org/doi/10.1109/54.245960
2. *Obstacle-Avoiding Length-Matching Bus Routing Considering Nonuniform Track Resources*. https://www.computer.org/csdl/journal/si/2020/08/09085342/1kerh27Sy0U
3. *Algorithms for routing and testing routability of planar VLSI layouts | Proceedings of the seventeenth annual ACM symposium on Theory of computing*. https://dl.acm.org/doi/10.1145/22145.22153
4. *Obstacle-Aware Length-Matching Routing for Any-Direction Traces in Printed Circuit Board | Proceedings of the 61st ACM/IEEE Design Automation Conference*. https://dl.acm.org/doi/10.1145/3649329.3655915
5. *A line-expansion algorithm for the general routing problem with a guaranteed solution | Proceedings of the 17th Design Automation Conference*. https://dl.acm.org/doi/10.1145/800139.804534
6. *Topologically-Geometric Routing | Proceedings of the 18th System Level Interconnect Prediction Workshop*. https://dl.acm.org/doi/abs/10.1145/2947357.2947367
7. *Copyright © 1987, by the author(s). All rights reserved. Permission to make digital or hard copies of all or part*. http://www2.eecs.berkeley.edu/Pubs/TechRpts/1987/Archive/ERL-87-92.pdf
8. *Redistribution Layer Routing with Dynamic Via Insertion Under Irregular Via Structures | Proceedings of the 61st ACM/IEEE Design Automation Conference*. https://dl.acm.org/doi/10.1145/3649329.3657371
9. *Adaptive Redistribution Layer Routing for Chiplet-Package Co-Design in 2.5D System*. https://dl.acm.org/doi/epdf/10.1145/3723043
10. *fastroute/docs/IMPROVEMENTS.md at main · parisxmas/fastroute · GitHub*. https://github.com/parisxmas/fastroute/blob/main/docs/IMPROVEMENTS.md
11. *I*. https://ir.lib.nycu.edu.tw/server/api/core/bitstreams/6db242c3-dfeb-4e3f-8006-743c4db10ffc/content
12. *Fast Printed Circuit Board Routing*. http://bitsavers.trailing-edge.com/pdf/dec/tech_reports/WRL-88-1.pdf
13. *A METHOD FOR GRIDLESS ROUTING OF PRINTED CIRCUIT BOARDS A. C. Finch, K. J. Mackenzie, G. J. Balsdon, G. Symonds*. https://www.cs.york.ac.uk/rts/docs/DAC-1964-2006/PAPERS/1985/DAC85_509.PDF
14. *On Continuous Homotopic One Layer Routing*. https://people.mpi-inf.mpg.de/~mehlhorn/ftp/HomotopicOneLayerRouting.pdf
15. *Layer Assignment for Rubber Band Routing*. https://tr.soe.ucsc.edu/sites/default/files/technical-reports/UCSC-CRL-93-04.pdf
16. *fastroute/docs/PORTING.md at main · parisxmas/fastroute · GitHub*. https://github.com/parisxmas/fastroute/blob/main/docs/PORTING.md
17. *fastroute/docs/PERFORMANCE.md at main · parisxmas/fastroute · GitHub*. https://github.com/parisxmas/fastroute/blob/main/docs/PERFORMANCE.md
18. *High-Performance Detailed Routing With Route-Based ILP and Adaptive Global Guides*. https://www.cse.cuhk.edu.hk/~byu/papers/J193-TCAD2026-DRoute.pdf
19. *Search-based Path Planning with Homotopy Class Constraints in 3D*. https://www.lehigh.edu/~sub216/local-files/Homotopy3D_AAAI12_bc0bd.pdf
20. *LP-Based Area Assignment for Length-Matching Routing of Complex Multilayer PCBs with Any-Direction Wires | ACM Transactions on Design Automation of Electronic Systems*. https://dl.acm.org/doi/10.1145/3795795
21. *Topological Constraints in Search-based Robot Path Planning*. https://www.lehigh.edu/~sub216/local-files/topology_AURO_author_version_57596.pdf
22. *Mixed-structure Double-sided Redistribution Layer Routing for Glass Interposer-based 5.5D ICs*. https://leileijin.github.io/papers/Haoyang-RDL.pdf
23. *3D LineExplore: a 3D line exploration method for multi-layer PCB geometric routing | Scientific Reports*. https://www.nature.com/articles/s41598-026-36925-0
24. *GitHub - parisxmas/fastroute: Fast open-source PCB autorouter for KiCad and Specctra DSN — a Rust port of Freerouting with bug fixes, length matching, controlled impedance and differential pairs · GitHub*. https://github.com/parisxmas/fastroute
