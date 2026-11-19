# Routing literature: what might be usable

Surveyed 2026-11-19, in two rounds. This page merges them into one ranked list against the items
of [the plan](PLAN.md):

- a hand sweep of papers with web search (about 20 queries; six papers read in full);
- a Parallel deep-research run, kept as received in
  [research/parallel-deep-research-2026-11-19/REPORT.md](research/parallel-deep-research-2026-11-19/REPORT.md);
- a second round aimed at repositories, blogs, forums and adjacent fields: a second Parallel run,
  kept as received in
  [research/parallel-deep-research-2026-11-19b/REPORT.md](research/parallel-deep-research-2026-11-19b/REPORT.md),
  and ten of its leads opened by hand. What it added is marked "second round" below.

**No technique on this page has been built or measured in HyperRoute.** (One router found here,
pcb-routing, has since been benchmarked as a competitor: see [BENCHMARKS.md](BENCHMARKS.md).)
Every figure is the cited
source's own claim on its own benchmarks, which are mostly FPGA routing and VLSI global routing,
not PCB detailed routing. Repositories and blogs are not peer-reviewed. Each is a hypothesis for the item that takes it up, to be settled by
that item's own measurements. No source was checked against a second, independent one.

Evidence marks: **[read]** the paper's text was fetched and read; **[abstract]** only an abstract
or a search excerpt was seen; **[report]** known only from the Parallel report, not opened;
**[blocked]** the page would not load.

## Ranked list

| rank | idea | plan item | why it fits | main risk |
|---|---|---|---|---|
| 1 | Snapshot batches that need not be disjoint, with a scheduler against livelock | 12 | The mean batch is 1.43 nets on video because batches must be disjoint | Nets deciding on stale usage chase each other; convergence may slow |
| 2 | Per-class clearance as fields that are looked up: per-size claims or per-rule buckets (two open routers do it), or a frontier check | 10 | StickHub-rules costs about 15 µs per expansion against 1.3 µs | Memory per class; the cost of updating fields after rip-up; the one paper gives no figures |
| 3 | Parallel search inside one connection | 13 | 18 of the 20 costliest searches are whole-board solo searches, which batching cannot help | The deterministic mode needs an admissible stopping bound |
| 4 | Obstacle-aware heuristic: landmarks on the static-obstacle grid, or a direction-free first pass whose cost-to-goal guides the real search | 9 | Obstacle-aware; the first-pass form needs no landmarks | Memory per landmark, or one extra search per connection; weak where congestion, not obstacles, misleads the search |
| 5 | Two-phase congestion schedule | 12, 14 | The parameter sweep tried only static values | Changes output; every baseline moves |
| 6 | Multi-net solve in a small region (conflict-based search, SAT/ILP over candidate paths, or repair by replanning a subset of the conflicting nets) | 14 | interf_u's last connections need several nets around U9 moved at once | Exponential worst case; needs a tight region and a budget |
| 7 | Escape order and layer assignment as an explicit stage | 11, 15 | The escape planner costs 43 to 49% more vias today | Sources report completion, rarely vias or runtime |
| 8 | GPU sweeps for maze routing | 19 | Evidence for the go/no-go | Published gains are large on coarse stages, small on fine ones |
| 9 | Several differently ordered whole attempts in parallel, the best kept by a fixed ranking (second round) | 13 | No shared state, so the result cannot depend on the thread count | Buys completion, not speed; memory multiplies |
| 10 | Closing pass (re-lay each net with the others fixed, keep it only if better); pull-taut refinement checked against exact geometry (second round) | 16 | The first round found nothing for item 16 | Changes output; needs its own DRC proof |
| 11 | Pours as routable regions, pads stitched in with stubs and vias (second round) | 17 | The first round found nothing for item 17 | Neither source refills or checks the pour |
| 12 | A soft margin zone one cell wider than the hard footprint during negotiation (second round) | 12 | Claimed to help convergence; cheap to try | Changes output; may cost completion on dense boards |

Items already done are not ranked: see "Done items" below.

## Open routers read in the second round

These are the sources of the rows marked "second round" and of the additions to rows 2, 4 and 6.

- **pcb-routing** (9thAxis), Rust, version 0.1, MIT or Apache-2.0. **[read: README and
  `docs/how-it-works.md`]** <https://github.com/9thAxis/pcb-routing>
  The closest peer found: a grid router with negotiated congestion whose README states the same
  output at any thread count. Measured here as a competitor since record 0013
  ([BENCHMARKS.md](BENCHMARKS.md)): no new DRC violation on the six demos it finished, 200/200
  on interf_u, far slower than HyperRoute, and no result on the two large boards at its defaults.
  - State is (arrival direction, layer, cell), eight directions. **Two-pass A\*:** pass one
    computes cost-to-goal with no corner costs, so it needs no direction in its state; pass two
    is the real search with pass one as its lookahead. `--verify` re-runs searches without pass
    one and reports any cost that differs.
  - **Masks and claims.** Fixed masks mark, per net and layer, the cells too close to other
    nets' copper, exact to segments, circles and polygons, built lazily in pages of 256 cells
    that nets with identical rules share. A laid net claims, for each track width and via size
    others might use, the cells where such a centre would be too close.
  - `variants` runs differently ordered attempts side by side and keeps the best (complete
    first, then fewest missing connections, then lowest weighted length plus vias). The document
    does not say whether threads are also used inside one attempt.
  - Closing passes; if negotiation does not end, conflicting nets are removed one at a time and
    re-laid with the rest fixed. Not included, by its own account: via minimisation, off-grid
    smoothing, a DRC of its own. Its `design-notes.md` and `benchmarks.md` were not read.
- **AutoRoute** (pingpongshow), Rust, MIT. **[read: README]**
  <https://github.com/pingpongshow/AutoRoute> Already in the comparison.
  - **Buckets.** Each distinct rule combination (width, clearance, via) has its own obstacle and
    congestion fields; wires and vias have separate congestion fields, so the price matches
    wire-wire, wire-via and via-via thresholds.
  - Grid quantisation is handled by "no-diagonal" zones around pads, the edge and committed
    vias, not by padding. A soft zone one cell wider than each footprint; a local window first,
    the whole grid on failure; stuck conflict clusters retried in other orders.
  - Pours are routable regions, pads outside are stitched in, and pours do not block other
    nets; it does not refill. After routing, each polyline is pulled taut where exact geometry
    clears. No determinism statement and no benchmark figures.
- **fastroute** (parisxmas), Rust port of Freerouting, GPL-3.0-or-later. **[read: README]**
  <https://github.com/parisxmas/fastroute> Already in the comparison. Its own figures: 20
  boards in 510 s against 2102 s for Freerouting in Java; a parallel optimiser 1.5 to 3x faster
  on most boards. Its README says deterministic "for any thread count" in one place and "for a
  given thread count" in another. How passes are divided among threads is not described there.
- **MAPF-LNS2**, Li et al., AAAI 2022. **[abstract]** From multi-agent path finding: start from
  paths with collisions and repeatedly replan a subset of the colliding agents until none
  remain. A 2024 re-evaluation (arXiv 2407.09451, **[abstract]**) finds learned neighbourhood
  selection shows no clear advantage over rule-based selection. No PCB evidence.
- **Key-Interval A\***, Sui, arXiv 2607.23393, July 2026. **[abstract]** Searches a graph of
  free-space intervals; optimality proved for 4-connected grids; fastest on seven of eight
  benchmark groups, no magnitudes given. No cost model beyond that is stated, so it does not
  obviously survive congestion and via costs. Low priority.
- **"13 things I would have told myself before building an autorouter"**, Ibarluzea
  (tscircuit), March 2025, blog. **[read]** Anecdotal. What bears on us: partition space and
  cache solved pieces, a spatial hash rather than a quadtree, weighted A\*, no randomised search
  because it is not repeatable, and measure where each stage fails.
- Known only from the second Parallel report **[report]**: Topola (rubber-band, work in
  progress), tscircuit's power-trace-expander, LiDAR and a 2025 preprint on photonic routing
  (planner structure only), lazy successor generation (arXiv 2408.15443), 3D LineExplore, a
  Cadence patent, a Chinese group-routing paper, a hex-grid router write-up.

The second Parallel report presents fastroute, AutoRoute and KiCad Routing Tools as new finds
(all three were already benchmarked here), says AutoRoute's licence was not verified (its README
states MIT), did not find pcb-routing, and says Key-Interval A\* is fastest on its benchmarks
where the abstract says seven groups of eight.

Reddit, X, Hacker News and the EEVblog forum gave nothing with an algorithm and a measurement in
what was searched; Quilter's and DeepPCB's public material describes products, not methods.
These are limits of the search, not evidence that nothing exists.

## Item 12: negotiation that scales with cores

- **SPRoute 2.0**, He et al., ASP-DAC 2022. **[read]**
  <https://csl.yale.edu/~rajit/ps/ASPDAC_2022.pdf>
  Each net in a batch reads the usage as it stood before the batch, routes in a thread-local
  copy and buffers its changes; the buffer is applied when the whole batch has finished. The
  result does not depend on execution order, and the nets need not be disjoint. The cost is
  livelock. Their scheduler puts spatially close nets in different batches (sorted by the X or Y
  of the overflowing edge, alternating each iteration), halves the batch size each iteration,
  goes random near convergence, and keeps tiny nets out of the first iteration. Claimed: 4.3x at
  8 threads over their own non-deterministic router, under 0.1% quality difference. It is a VLSI
  global router.
  **For us:** they stop halving at twice the thread count, which ties batch size to thread count.
  Our gate needs byte-identical sessions at 1 and N threads, so batch sizes must not depend on it.
- **ParaDRo**, Hoo and Kumar, FPGA 2018. **[read]**
  <https://cfaed.tu-dresden.de/files/Images/people/chair-pd/Papers/ParaDRo_FPGA_18.pdf>
  Recursive bipartition by balanced cut lines; nets wholly inside sibling regions run in
  parallel; a tree depth fixed independently of the thread count gives serial equivalence.
  Claimed: up to 5.4x at 8 threads, wirelength up to about 1.14x, and tree construction 15 to 68%
  of single-thread route time.
- **Ternary partition tree and hybrid updating**, Zang et al., GLSVLSI 2024. **[read]**
  <https://arxiv.org/abs/2407.00009>, code <https://github.com/xszang/parallel-routing/>
  Nets crossing the cut form a middle subtree, routed first; then left and right in parallel.
  Routes connections, not nets, for finer units. Determinism is not claimed. The congestion
  schedule (rank 5): fast growth of the present cost first; once the design is classed as
  congested, present growth falls from 2 to 1.1 and history growth rises from 1 to 2. Claimed up
  to 4.5x on one congested design.
- **InstantGR**, Lin and Wong, ICCAD 2024. **[read]**
  <https://shijulin.github.io/files/1239_Final_Manuscript.pdf>
  Batches built from the cells a net occupies (interval bitsets), not its bounding box: 527
  batches against 26,038 on their largest case. Their routes are pattern graphs, so the conflict
  test does not carry over to free maze paths as it stands.
- **Net decomposition**, Kos, Stojilovic and Betz, FPT 2024. **[abstract]**
  <https://infoscience.epfl.ch/items/3c27d2e8-7b2d-4aca-9e31-2aa50db6d620>
  Routes fragments of region-spanning nets in parallel.

The Parallel report recommends maximal independent batches from a conflict graph. That keeps
the disjointness that limits us today; SPRoute's buffered commit is the idea that removes it.

## Item 10: clearance for wide and high-clearance classes

- **Simultaneous power and signal PCB routing with complex clearances**, IEEE, 2025. **[report]**
  <https://ieeexplore.ieee.org/document/11115112>
  A* with a "frontier checking" test for whether a grid position violates clearance for any wire
  width. The report found no figures, board names, code or complexity bound. It is the only PCB
  source found for this item and should be read before the item starts.
- Per-class clearance masks or distance-to-obstacle fields are the report's own suggestion, not a
  cited result. If taken up: keep the exact check at commit, and compare every accelerated answer
  with it in a test.

## Items 9 and 13: the single search

- **MultiQueue router**, Singer et al., FPT 2024. **[read]**
  <https://www.eecg.utoronto.ca/~mcj/papers/2024.mqrouter.fpt.pdf>
  Several relaxed heaps per thread, three pruning rules, a lock per node. Deterministic and
  serially equivalent when ties break by edge id and the search stops only once no queued node
  can beat the best path, which needs an admissible stopping heuristic. Claimed 13.2x at 12
  threads for A*. With an inadmissible heuristic it is not deterministic and tops out near 2x.
  **For us:** usable where `astar_weight` is at most 1, or with a separate admissible stopping
  bound. The Parallel report says relaxed ordering cannot give identical output; the paper says
  it can, under those conditions.
- **Differential and landmark heuristics**, Goldberg and Harrelson 2005; Sturtevant et al. 2009.
  **[abstract]** Precompute distances from a few landmarks; `|d(a,L) - d(b,L)|` never
  overestimates. Our inference, from no source: computed once on the pads-and-keepouts grid, it
  stays a lower bound during negotiation, because other nets and congestion only add cost. The
  item must prove that for our cost model before relying on it.
- **Jump point search** needs uniform costs; a weighted variant exists (Carlson et al., AAAI
  2023). **[abstract]** A poor fit for a grid with congestion costs. Not recommended.
- **Failed searches.** No source found on memoising failures; the report suggests rejecting
  impossible connections early by connected components. That is an engineering idea, unmeasured.

## Item 14: several nets at once in a region

- **Conflict-based search for PCB**: on Delaunay meshes, J. Supercomputing 2025
  <https://link.springer.com/article/10.1007/s11227-025-07569-0>; with adaptive map
  partitioning, Integration 2025
  <https://www.sciencedirect.com/science/article/abs/pii/S0167926025001907>. **[blocked]**
  Both claim better success rates than existing PCB routers on open data sets. No figures are
  recorded here because neither text could be read.
- **SAT for multi-net rip-up and re-route**, DATE 2010. **[report]**
  <https://past.date-conference.com/proceedings-archive/2010/DATE10/PDFFILES/IP4_19.PDF>
- **Integer program over the paths rip-up already produced**, ASP-DAC 2024, paper 9D-3.
  **[abstract]** Keeps candidate paths instead of discarding them, then picks one per net.
- **Learning which net to rip**, Gandhi et al., TODAES 2024. **[abstract]**
  <https://dl.acm.org/doi/10.1145/3664286> The authors report high runtime.
- **Rubber-band (topological) routing**, Dayan, PhD, 1997; Staepelaere, MSc, UCSC-CRL-92-39.
  **[abstract]** A different architecture. Of interest only as an order-independent routability
  test for a small region.

Whatever is tried must be deterministic in model construction, variable order and budget, and
fall back to today's repair.

## Items 11 and 15: global routing and escape

- Concurrent hierarchical routing with simultaneous escape, Lin et al., DAC 2021. **[abstract]**
  Code: <https://github.com/NYCU-EDA/PCB-DAC-2021> **[report]**
- *Algorithmic Studies on PCB Routing*, Tan Yan, PhD, Illinois, 2011. **[report]**
  <https://www.ideals.illinois.edu/items/18457>
- Simultaneous escape by network flow, Sattar and Ignjatovic 2016; Ali et al., PeerJ CS 2021.
  **[abstract]**
- Matching-based escape with variable rules, Liu et al., DAC 2023. **[abstract]**
- Ordered escape with LP, Integration 2025; SAT-based multi-layer escape, 2016,
  <https://ada.liacs.nl/papers/BayEtAl16.pdf>.
  **[report]**
- Polygon partitioning with tree search for global routing, He, PhD, Iowa State; DATE 2023.
  **[abstract]** Triangular-grid PCB global routing, Electronics 2023. **[abstract]**

## Item 19: GPU

- **GAMER**, Lin, Liu and Wong, TCAD 2022. **[abstract]** Maze routing as alternating horizontal
  and vertical sweeps. Claimed 19.85x on the coarse stage, 2.59x on the fine stage, 2.7x overall
  inside a VLSI global router.
- **OrthoRoute**, <https://github.com/bbenchoff/OrthoRoute>. **[abstract]** PathFinder on a
  Manhattan lattice with CUDA, as a KiCad IPC-API plugin; its author says it is not a
  general-purpose router. Worth reading for item 7's IPC plumbing too.
- A 2026 GPU sweep spike, <https://github.com/gpu-eda/gpu-pnr>. **[report]** 7.4x to 12.6x over
  CPU for full-grid shortest paths; a work in progress with no routing-quality result.

Reading so far: published gains are large where the grid is coarse and modest where it is fine.

## Item 5: boards

| set | what | licence as reported | seen |
|---|---|---|---|
| PCBWorld-Bench, <https://github.com/LGAI-Research/PCBWorld> | 679 real open-source boards in `.kicad_pcb`, scored by KiCad's DRC | repository BSD-3-Clause; its engine GPL-3.0 | [abstract], licence [report] |
| PCBench, <https://github.com/PCBench/PCBench> | 164 KiCad boards | repository MIT | [abstract], licence [report] |
| Open PCB routing benchmark, <https://github.com/calligraphysystems/open-pcb-routing-benchmark> | 13 dense boards | repository MIT | [report] |

A repository's licence does not settle the licence of each board in it. None was checked here.

## Done items: what the sweep adds

- **Item 8 (done 2026-11-19, 1.31x and 1.25x against a 1.8x target).** The MultiQueue paper
  credits about 1.7x at one thread on FPGA graphs to heap entries holding only node id and f,
  with all other state in one flat vector. A bucket heap for bounded-suboptimal A* with small
  integer costs exists (Fereday and Hansen, SoCS 2025, **[abstract]**,
  <https://ojs.aaai.org/index.php/SOCS/article/view/35976>). It would change the pop order, so
  it does not qualify as "identical output".
- **Item 6 (done 2026-11-19).** For comparison only: the Adaptive Incremental Router reroutes just
  the congested connections and keeps the rest of the tree (Murray et al., ASP-DAC 2020,
  **[abstract]**, <https://www.eecg.utoronto.ca/~kmurray/air/aspdac2020_air.pdf>); "bump and
  refit" for FPGA changes (2001, **[report]**, <https://dl.acm.org/doi/10.1145/605440.605449>).

## Not recommended now

End-to-end learned routers (world-model reinforcement learning around Freerouting, diffusion
global routers, language-model routing). By their own reports they trail rule-based routers on
large boards, and none targets speed.

## Not covered

- Post-route optimisation (item 16) and pours (item 17) have only the two open routers above as
  sources; no paper was searched for.
- Creepage-aware routing for high voltage, and memoising failed searches: nothing found.
- Thesis repositories were reached only through general search.
- Two conflict-based-search papers and one dissertation could not be opened.
