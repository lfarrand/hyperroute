# Routing literature: what might be usable

Surveyed from 2026-11-19 to 2026-11-21 against the items of [the plan](PLAN.md): two ranked
rounds on the first day, and the later rounds named below, which are not ranked.

The first round covered published papers and theses:

- a hand sweep with web search (about 20 queries; six papers read in full), and
- a Parallel deep-research run, kept as received in
  [research/parallel-deep-research-2026-11-19/REPORT.md](research/parallel-deep-research-2026-11-19/REPORT.md).

The second round covered what papers miss: open routers' own documentation, blogs, forums and
adjacent fields. It is the section "Second round" below, with its generated report in
[research/parallel-deep-research-2026-11-19-sweep2/REPORT.md](research/parallel-deep-research-2026-11-19-sweep2/REPORT.md).

A further run (2026-11-19) asked a different question, whether an electrical discharge or another
physical process could find routes: see "Physical analogies" near the end. It is not ranked.

A third round (2026-11-20) set five notes supplied by Lee against the plan and the code: see
"Third round" near the end. It is not ranked either.

A fourth round (2026-11-21) asked for speed techniques the earlier rounds had not covered, in old
literature and new: see "Fourth round" near the end. It adds evidence to items the ranked list
already names and is not ranked itself.

A fifth round (2026-11-21) read five papers supplied by Lee, two on FPGA routing, two on PCB
routing and one a duplicate: see "Fifth round" near the end. It is not ranked either.

A first look at placement and board thermals (2026-11-23) is not a round: one web search for
the plan's items 42 to 49, four sources seen by abstract or project page and none read in
full. See "Placement and board thermals" near the end.

**No technique on this page has been built, run or measured in HyperRoute, with two exceptions.**
One is a measurement of a whole router, pcb-routing, on our eight demos (history record 0013).
The other is the third round's three quick experiments on unmerged builds. Each is marked where
it appears. Every other figure is the cited source's own claim on its own benchmarks, which are mostly FPGA routing and VLSI global routing,
not PCB detailed routing. Each is a hypothesis for the item that takes it up, to be settled by
that item's own measurements. In the first three rounds no source was checked against a second, independent one; the fourth
round checked a few, listed in its "What was checked twice, and what was not".

Evidence marks: **[read]** the source's text was fetched and read; **[abstract]** only an abstract
or a search excerpt was seen; **[report]** known only from the Parallel report, not opened;
**[blocked]** the page would not load.

## Ranked list

| rank | idea | plan item | why it fits | main risk |
|---|---|---|---|---|
| 1 | Snapshot batches that need not be disjoint, with a scheduler against livelock | 12 | The mean batch is 1.43 nets on video because batches must be disjoint | Nets deciding on stale usage chase each other; convergence may slow |
| 2 | Per-class clearance by frontier check, masks or distance fields | 10 | StickHub-rules costs about 15 µs per expansion against 1.3 µs | The one PCB paper gives no figures; masks cost memory per class |
| 3 | Parallel search inside one connection | 13 | 18 of the 20 costliest searches are whole-board solo searches, which batching cannot help | The deterministic mode needs an admissible stopping bound |
| 4 | Landmark (differential) heuristic on the static-obstacle grid | 9 | Obstacle-aware, one table lookup per landmark | Memory per landmark; weak where congestion, not obstacles, misleads the search |
| 5 | Two-phase congestion schedule | 12, 14 | The parameter sweep tried only static values | Changes output; every baseline moves |
| 6 | Multi-net solve in a small region (conflict-based search, or SAT/ILP over candidate paths) | 14 | interf_u's last connections need several nets around U9 moved at once | Exponential worst case; needs a tight region and a budget |
| 7 | Escape order and layer assignment as an explicit stage | 11, 15 | The escape planner costs 43 to 49% more vias today | Sources report completion, rarely vias or runtime |
| 8 | GPU sweeps for maze routing | 19 | Evidence for the go/no-go | Published gains are large on coarse stages, small on fine ones |

Items already done are not ranked: see "Done items" below.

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
  inside a VLSI global router. The conference version (ICCAD 2021) claims an average 16x on
  the coarse stage: quote one version, not a mix.
- **OrthoRoute**, <https://github.com/bbenchoff/OrthoRoute>. **[abstract]** PathFinder on a
  Manhattan lattice with CUDA, as a KiCad IPC-API plugin; its author says it is not a
  general-purpose router. Worth reading for item 7's IPC plumbing too. Its README (seen
  2026-11-19) says nets are routed one after another on a shared congestion map, with the GPU
  speeding up each net's shortest-path search; it gives no absolute runtime or completion rate.
  It relays a third-party benchmark (PCBWorld, arXiv:2607.05915): 1% of boards clean and 30%
  routability on one set, 2% and 51% on another, behind Freerouting and KiCad Routing Tools, on
  small ordinary boards, which are not the large backplanes it is written for. Not run here.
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

## Second round: open routers, blogs and adjacent fields

Repositories and blogs are not peer-reviewed. Their figures are their authors' statements.

| rank | idea | plan item | source | why it matters | main risk |
|---|---|---|---|---|---|
| 1 | Clearance as fields kept per size class and looked up, not computed per move | 10 | pcb-routing, AutoRoute | Two independent open routers do this for mixed widths | Memory per class; cost of updating the fields after rip-up |
| 2 | Two-pass A*: a direction-free pass gives the exact cost-to-goal used as the heuristic of the cornered search | 9 | pcb-routing | An obstacle-aware heuristic with no landmarks to choose | The first pass is itself a search per connection |
| 3 | Several differently ordered whole attempts in parallel, the best kept by a fixed ranking | 13 | pcb-routing | Uses cores with no shared state, so the same output at any thread count is easy | Buys completion, not speed; memory multiplies |
| 4 | Closing pass (re-lay each net with the others fixed, keep it only if better); pull-taut refinement checked against exact geometry | 16 | pcb-routing, AutoRoute | Item 16 had no source in the first round | Changes output; needs its own DRC proof |
| 5 | Pours as routable regions, pads stitched in with stubs and vias | 17 | AutoRoute | Item 17 had no source in the first round | AutoRoute does not refill or check the pour itself |
| 6 | Repair from an infeasible state: pick some of the conflicting nets, replan them, repeat | 14 | MAPF-LNS2 | A cheaper relative of conflict-based search | The choice of neighbourhood decides everything; no PCB evidence |
| 7 | A soft margin one cell wider than the hard footprint during negotiation | 12 | AutoRoute | Claimed to help convergence; cheap to try | Changes output; may cost completion on dense boards |

### pcb-routing **[read: README, `docs/how-it-works.md`, `docs/design-notes.md`, `docs/benchmarks.md`, and the source named below]**

<https://github.com/9thAxis/pcb-routing> Rust, MIT or Apache-2.0, read at commit `21650e7`
(2026-11-18). The closest peer found: a grid router with negotiated congestion. It has been in
our comparison since record 0013; see [BENCHMARKS.md](BENCHMARKS.md). Source read: `src/mask.rs`,
`src/engine/claims.rs`, `price.rs`, `fixed.rs` (its head), `lookahead.rs` (its head), `search.rs`
(its comments), `negotiate.rs` (the round loop), `src/router.rs`, and `tools/bridge/rules.py`
(the clearance functions). The rest, about three quarters of its 10,800 lines, was not read.

**How it uses threads, which changes how its figures read.** Inside one attempt the nets are
laid one after another on one core. Threads run only whole attempts side by side
(`Options::variants`, each a different, fixed shuffle of the net order), and the KiCad bridge's
default is one attempt. Its own benchmark page says so: a single attempt uses one core, so the
thread count does not change its figures. Two consequences:

- Its "same output at any thread count" holds because nothing is shared between threads. It is
  not evidence about deterministic parallel negotiation.
- In record 0013 it ran on one core while we ran on two. Its times there are single-core times.

**Clearance (plan item 10).** Two separate structures:

- *Fixed copper: a mask per net, one byte per cell* (a bit per routing layer closed to its
  tracks, one bit for "no via here"). A cell is closed when its centre is within half the track
  width plus the clearance of foreign copper; distances are exact to the segment, circle or
  polygon. Masks are filled lazily, in pages of 256 cells, the first time a search looks at a
  page, from the things near it found through 32-cell bins. Nets with the same sizes,
  clearances, layers and regions share a page wherever none of their own copper is near.
  A page "is a function of the problem alone", so it is the same whoever asks first.
- *Routed copper: one count array per size class.* Classes are the distinct (half track width,
  quiet or not) for tracks and (via radius, quiet or not) for vias. There is one byte per
  (layer, cell) per track class and one byte per cell per via class. When a net is laid, for
  each class it adds one to every state where the centre of a track or via of that class would
  be too close to it; ripping it up subtracts the same list, which it keeps. During a search a
  step reads one byte: the count for the moving net's class, less the net's own claim.
- So a move costs one lookup whatever the width, which is the "occupancy side" item 10
  proposes. The cost moves to laying and ripping up: a disc of cells is marked round every
  cell of the path, once per class, with a generation stamp to avoid marking twice. With a
  large radius and several classes that is the expensive part, and it was not measured by us.
- **A limit that matters for high-voltage boards:** between two nets laid in the same run it
  keeps a single clearance, the largest any net of the run asks (`new_clearance` in the
  bridge), or a second value for nets marked quiet. Per-pair clearance applies only against
  copper already on the board. One high-clearance net therefore makes every pair of new nets
  keep that distance. Item 10 needs a class per (width, clearance), not per width.
- The test for conflict is at cell centres only. A comment in `claims.rs` accepts that the
  middle of a diagonal step can come nearer by under 0.002 mm; the bridge adds that to every
  clearance.

**Two-pass search (plan item 9).** State is (arrival direction, layer, cell), nine directions.
With corner costs in the state, each cell was being expanded in about seven of its nine
directions. The first pass runs backwards from the goal with no corner costs, at the costs of
the moment, and gives every state that could lie on a path up to a margin dearer than the
cheapest its exact cost-to-goal; the second pass uses that as its look-ahead. The margin is
capped at 20 corners; fixed margins of 1 to 150 corners gave 22 to 33 s on its test board.
Its design notes give the gains on that board (16 nets, 964,371 cells by 4 layers, one core):

| step | time |
|---|---|
| corner cost with direction in the state | 219 s |
| look-ahead = true cost to the goal past fixed copper, not straight-line distance | 107 s |
| one cost table per net and round; a cell's nine directions side by side | 76 s |
| radix heap for the binary heap (57% of time was in `pop`) | 40 s |
| bucket queue for the radix heap | 30% less processor time |
| the direction-free first pass | 28 s |
| search record 16 to 8 bytes | 21 s |

Our search keeps one record per node, holding the direction of its best arrival (see
[ARCHITECTURE.md](ARCHITECTURE.md), "Search data"), so the sevenfold re-expansion it cured
does not exist here; what carries over is an exact, obstacle-aware look-ahead computed per
connection at current costs. By its own notes the first pass "still covers about a quarter of
the board per connection", and precomputed exact tables stopped paying once it existed.

**Negotiation.** Each round re-lays only the nets in conflict, in a fixed order. Standing
(history) cost is added at the conflicting states. On a stall (the count of nets in conflict
not falling for some rounds) the standing cost is spread over the whole width a track claims
round each conflict, and more each round, so one of two nets squeezed in a gap gives it up.
If rounds do not end, the net standing in the most claimed ground is taken out, and so on,
then each is tried once with the rest fixed.

**Tried there and not kept, relevant to plan item 12:**

- Laying all nets of a round at once against the previous round's picture: "does not settle"
  on its bus board; five nets still in conflict after 80 rounds.
- Laying a batch of six side by side and re-laying those that collide with a batch-mate:
  settles, but nearly every net collides, so no time is gained.
- Accepting paths up to 20% dearer for less search: 3% faster with worse lines; slower with
  the two-pass search.

These are one board of 16 bus nets, the hardest case for stale snapshots. They are a warning
for item 12, not a refutation: SPRoute's scheduler exists to keep such nets out of one batch.

**Scale.** Its published boards have 2 to 79 nets. Our coldfire and video have 534 and 1,458
connections. It gave no result on either at its defaults, and coldfire only with
`--coarse-first` (which its notes price at 1.7% more track, 5% more vias, and four more
connections left on a crowded board).

**Its own claim, not reproduced:** 119 of 119 boards of a PCBWorld set complete and clean in
KiCad 10, at 0.6 s, 2.5 s and 16 s for small, medium and large boards, on an Apple M5 Max.

**Measured by us (record 0013, its defaults):** six of our eight demos finished, none with a
new DRC violation; interf_u 200/200 where we route 194; 2x to 60x slower than us on each, on
one core against our two.

### AutoRoute **[read: README]**

<https://github.com/pingpongshow/AutoRoute> Rust, MIT. In our comparison since record 0004.

- Uniform multi-layer grid; multi-source, multi-target A* in eight directions plus vias.
- **Buckets.** Each distinct combination of width, clearance and via has its own obstacle and
  congestion fields. Wires and vias have separate congestion fields, so the price matches the
  wire-wire, wire-via and via-via thresholds.
- Hard clearances at exact distances; grid quantisation is handled by "no-diagonal" zones
  around pads, the board edge and committed vias, not by padding.
- A soft zone one cell wider than each footprint; searches in a local window first and the
  whole grid on failure; stuck conflict clusters retried in other orders; negotiation stops
  when the conflict set stops changing.
- Pours: zones are routable regions and pads outside them are stitched in; pours do not block
  other nets; the tool does not refill.
- After routing, each polyline is pulled taut wherever exact geometry clears.
- No determinism statement and no benchmark figures in its README. On our demos it leaves new
  DRC violations on seven of eight boards (record 0013), so its clearance model is a lead to
  study, not a proof.

### fastroute **[read: README]**

<https://github.com/parisxmas/fastroute> Rust port of Freerouting, GPL-3.0-or-later. In our
comparison. Its own figures: 20 boards in 510 s against 2102 s for Freerouting in Java, and a
parallel optimiser 1.5 to 3x faster on most boards. On determinism the README says "for any
thread count" in one place and "for a given thread count" in another. How passes are divided
among threads is not described; its `PORTING.md` and `IMPROVEMENTS.md` were not read. Being
GPL-3.0, its ideas may be studied but its code not copied into this AGPL project without care.

### Others

- **MAPF-LNS2**, Li et al., AAAI 2022. **[abstract]** Starts from paths that collide and
  repeatedly replans a subset of the colliding agents until none collide. A 2024 re-evaluation
  (arXiv 2407.09451, **[abstract]**) reports no clear advantage for learned neighbourhood
  selection over rule-based selection.
- **Key-Interval A***, Sui, arXiv 2607.23393, July 2026. **[abstract]** Searches a graph of
  free-space intervals; optimality proved for 4-connected grids; fastest on seven of eight
  benchmark groups, with no magnitudes given. No cost model beyond that is stated, so it does
  not obviously survive congestion and via costs. Low priority.
- **"13 things I would have told myself before building an autorouter"**, Ibarluzea
  (tscircuit), March 2025, blog. **[read]** Anecdotal. What bears on us: partition space and
  cache solved pieces, a spatial hash before a quadtree, weighted A*, no randomised search
  because it is not repeatable, and measure where each stage fails.
- **rpmroute**, pure Python. **[abstract]** A `--pack` option gives consistent parallel lanes to
  several two-pin nets crossing the same gap.
- From the generated report only **[report]**: Topola (rubber-band, work in progress),
  tscircuit's power-trace-expander (widening traces around obstacles), LiDAR and a 2025
  preprint on photonic routing (planner structure only), lazy successor generation (arXiv
  2408.15443), 3D LineExplore, a Cadence patent, a Chinese group-routing paper, a hex-grid
  router write-up.

### Where the second generated report is wrong or incomplete

- It presents fastroute, AutoRoute and KiCad Routing Tools as new finds. All three were already
  in our comparison.
- It says AutoRoute's licence was not verified. The README states MIT.
- It did not find pcb-routing.
- It says Key-Interval A* has the fastest runtime on its benchmarks. The abstract says seven of
  eight groups.

### Looked and found nothing usable

Reddit, X, Hacker News and the EEVblog forum: nothing in what was searched gave an algorithm
with a measurement. Quilter's and DeepPCB's public material describes products, not methods. No
recent technical material on TopoR was found. These are limits of the search, not evidence that
nothing exists.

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

## Physical analogies: discharge, fields and adaptive networks

Lee's question (2026-11-19): a spark finds its way from cathode to anode; can that find routes?
A Parallel deep-research run answered it, kept as received in
[research/parallel-deep-research-2026-11-19-arc-discharge/REPORT.md](research/parallel-deep-research-2026-11-19-arc-discharge/REPORT.md).
All 24 of its sources, and OrthoRoute's README, have since been opened. Five are marked
**[read]**, each with what was read: PORA, both FastGR papers, the streamer review and the
threshold-lightning paper with its supplement from end to end, and the start of the Physarum
proof. The rest were seen as an abstract or as excerpts
(**[abstract]**). The reading below is ours.

**The report's answer:** keep the parallel propagation, drop the plasma. A simulated discharge
costs far more than a graph search and optimises something else.

- **A discharge does not minimise path cost.** A streamer is a conducting channel that grows
  where the field at its tip, enhanced by the channel's own surface charge, exceeds the
  breakdown value (Nijdam, Teunissen and Ebert, Plasma Sources Science and Technology 29, 2020,
  **[read]** sections 1 to 8, the 29 figure captions and the 384 references; the figure
  images themselves were not seen, <https://ir.cwi.nl/pub/30029/30029.pdf>). Growth is decided at
  the tip, not by comparing paths. What the review says of the path itself:
  - **It follows a field line**, of the field as it stood before the discharge, which is a
    Laplace field. That is a gradient line, not a least-cost path (compare the next entry).
    The streamer's own charge and any ionisation left by earlier discharges pull it off that
    line; a weakly ionised trail can lead one at right angles to the field. The one picture
    offered for the field-line rule (figure 16) sets a photograph, a flat projection of a
    branching tree, beside field lines computed for an axisymmetric gap, in nitrogen with 0.2%
    oxygen at 200 mbar: an illustration, not a measurement of how closely paths follow lines.
  - **It need not arrive.** A streamer's length is limited to about the voltage divided by a
    "stability field" (about 5 kV/cm for positive streamers in air, 10 to 12 for negative),
    and thin ones in a weakening field simply stop.
  - **Branching is an instability**, hastened by noise. When and where a streamer branches is
    in the review's own list of open questions, as is what sets its width and speed.
  - **Polarity:** a negative streamer moves with the electron drift, towards the anode; a
    positive one moves against it and needs electrons ahead of its front, yet positive
    streamers in air start at a far lower voltage and travel faster and further.
  - **Neighbours repel.** Streamers from one electrode carry like charge and push apart; one
    joins another, in the cases the review reports, where the other has already crossed the
    gap or the two start almost side by side. In the review's simulated pair (figure 19) two
    seeds 4 mm apart repel and two 8 mm apart attract, so which happens turns on spacing.
  - **Nothing in its 384 references treats a discharge as an optimiser.** They are plasma
    physics, diagnostics and numerical methods (about twenty on Poisson solvers alone); none
    is on shortest paths, routing or optimisation. The dielectric breakdown model is cited
    once, to Niemeyer, Pietronero and Wiesmann (1984), as a study of fractal shape. The
    nearest thing to a cheap whole-tree model is Luque and Ebert's "discharge trees" (New
    Journal of Physics 16, 2014, not opened), which the review calls an early-stage approach.

  Simulating one is expensive. Features of a few micrometres must be resolved along a channel centimetres long,
  and the review says a coarser grid changes the outcome, so low resolution is not an option;
  one streamer in two dimensions takes several hours to a day. Each time step needs at least
  one Poisson solve and is bound by a CFL condition and, unless a semi-implicit method is used,
  by the dielectric relaxation time. The dielectric breakdown model is the cheap, "phenomenological"
  alternative the review describes: every grid cell is in the discharge or not, the potential
  is solved at each iteration with the channels taken as perfect conductors, and the chance of
  growing in a direction depends on the potential difference that way (NIST's page lists the
  papers, **[abstract]**, <https://math.nist.gov/mcsd/savg/parallel/dielectric/index.html>).
  It is random by construction, so it cannot meet our determinism gate, and it still solves
  the whole field once per added cell.
- **Most current is not the shortest path.** A resistor network minimises dissipated energy over
  split flows, so parallel alternatives draw current even when each is longer. The report's
  example, checked by hand: a direct 2 ohm edge against a 1 ohm edge feeding three parallel
  2 ohm branches. Every path through the second costs 3, yet its resistance is 1 + 2/3, so it
  carries more current. In a linear network, voltage or current is therefore not an admissible
  A* heuristic.
  Google's road routing uses electrical flow to build several alternate routes between a source
  and a destination, not the shortest one: each road is a resistor whose resistance is its
  travel time, and the routes carrying most current are offered (Sinop and Kollias, 2022, on a
  SIGSPATIAL 2021 paper, **[abstract]**,
  <https://research.google/blog/robust-routing-using-electrical-flows/>). Harmonic potentials
  for robot path planning are Connolly and Grupen, Journal of Robotic Systems 10, 1993
  (**[abstract]**, <https://onlinelibrary.wiley.com/doi/10.1002/rob.4620100704>).
- **Two nonlinear models do have a shortest-path result**, each for its own model and for one
  source and one sink.
  - Physarum: a standard model of the slime mould computes the shortest path in an undirected
    weighted graph (Bonifaci, Information Processing Letters 113, 2013, **[read]** abstract and
    model, <https://www.iasi.cnr.it/~vbonifaci/semcn/physarum-ipl.pdf>; the first proof is
    Bonifaci, Mehlhorn and Varma, SODA 2012, <https://arxiv.org/abs/1106.0423>). Each edge's
    capacity `x` follows `dx/dt = |q| - x`, where `q` is the minimum-energy unit flow between
    the two food sources with resistance length over capacity. A simulation therefore solves
    the whole network at every time step until it settles.
  - Lightning: if every link conducts only above a threshold voltage and current enters at one
    point, the steady-state current runs along a single path, the one whose thresholds sum to
    the least (Blanchini et al., Scientific Reports 11:280, 2021, **[read]** in full with its
    supplement, <https://pmc.ncbi.nlm.nih.gov/articles/PMC7801417/>; supplement at
    <https://static-content.springer.com/esm/art%3A10.1038%2Fs41598-020-79463-z/MediaObjects/41598_2020_79463_MOESM1_ESM.pdf>).
    The proofs, in three steps:
    - Any network of increasing nonlinear resistors settles where the sum over links of
      `f(i) = integral of the inverse characteristic` is least, subject to Kirchhoff's current
      law. It is a convex problem; its Lagrange multipliers are the node voltages. For linear
      resistors `f` is half the dissipated power, which is the familiar case.
    - With an ideal threshold `f(i)` becomes threshold times `|i|`, so the problem is linear:
      send one unit from source to ground at least cost. That is the shortest-path problem
      written as a minimum-cost flow, and the proof ends by citing a network-flows textbook.
    - Theorem 1, by a compactness argument: as real characteristics sharpen towards the ideal
      one, the currents converge to that path, provided it is unique.
    So the model does not find shortest paths by a new mechanism: it is the shortest-path
    linear program, solved by letting a circuit settle. The transient is simulated with an
    ordinary differential-equation solver, each link a capacitor beside the nonlinear
    resistor (stable, with the capacitors' energy as Lyapunov function); the authors note that
    one of their two characteristic functions needs a stiff solver and long run times. They
    say the model covers only the start of a discharge, while the path is chosen.
    Our inference, not the paper's: at the ideal limit no link can hold more than its
    threshold, so the settled voltages are a feasible dual of that program, which is the
    condition for a consistent A* heuristic. It is no shortcut. Getting those voltages means
    solving the problem, and a backward wavefront gives exact distances for less work. A
    linear resistor network has neither property: both come from the threshold.
- **Physical maze solvers exist.** A glow discharge in low-pressure air found the shortest way
  through a reconfigurable maze at the first attempt (Dubinov et al., Physics of Plasmas 21,
  2014, **[abstract]**, <https://www.osti.gov/biblio/22303662>); a 2024 experiment did it in
  argon (Sakai et al., PLoS ONE 19, **[abstract]**,
  <https://pmc.ncbi.nlm.nih.gov/articles/PMC11006191/>). The memristor result cited by the
  report is a circuit simulation in PSPICE, not hardware; its demonstration is a 4 by 4 network
  of 12 memristive fuses (Ye, Wu and Prodromakis, 2013, **[abstract]**,
  <https://arxiv.org/abs/1303.3927>). A second proposes memristor circuits for the shortest
  path and validates them on a device model (Mizrahi et al., NIST, 2018, **[abstract]**,
  <https://www.nist.gov/publications/scalable-method-find-shortest-path-graph-circuits-memristors>).
  A review of twelve physical prototypes,
  not in the report, is titled "Physical maze solvers. All twelve prototypes implement 1961 Lee
  algorithm" (Adamatzky, 2016, **[abstract]**, <https://arxiv.org/abs/1601.04672>): the physics
  performs the breadth-first wave of maze routing. Their parallelism is free in hardware only;
  software pays for every step and for reading the path out.
- **PORA**, Guo and Huang, Applied Mathematical Modelling 78, 2020. **[read]** abstract and
  sections 2 to 5. <https://www.sciencedirect.com/science/article/pii/S0307904X19306158>
  A Physarum-inspired obstacle-avoiding rectilinear Steiner tree construction for one net of an
  integrated circuit: a Delaunay-based skeleton, an escape graph, the Physarum iteration on
  sub-problems, then two clean-up passes. 25 benchmarks, up to 500 pins or 1000 obstacles; the
  report's "10 to 500 pins" is the convergence test, run without obstacles. What it shows:
  - **The gain is small and the cost large.** Against the three stronger baselines the average
    wirelength gain is 1.16% to 1.77%, with losses on some circuits; the 22.41% in its
    conclusion is against one baseline it calls impractical. It takes 0.25 to 20.45 s per
    circuit, where the one-pass heuristic it beats by 1.77% takes under 0.01 s on every one.
  - **Each iteration solves a Poisson system** for the node pressures; the linear-time
    approximation it uses instead is borrowed from earlier work and not evaluated here.
  - **It is random**: the source pin is drawn at random every iteration, and the authors say
    the router picks between paths "in a random manner".
  - **Equal-length edges break it.** Two equal edges at a node decay together and can be cut
    in the same iteration, disconnecting the graph; a rule was added to stop that. A routing
    grid is made of equal-length edges.
  It builds one net's tree; it does not share space between nets.
- **A first-arrival wavefront is the analogy that fits.** Arrival time is the minimum accumulated
  cost by construction, which is what A* and maze routing already compute.
- **FastGR**, Liu et al., IEEE TCAD 42(7), 2023. **[read]** in full, tables included (the
  tables are images in the PDF and were read from the PDF Lee supplied; the IJCAI 2023 extended
  abstract, <https://ijcai.org/proceedings/2023/720>, the report's source, carries the same
  runtime table as text). <https://www.cse.cuhk.edu.hk/~byu/papers/J86-TCAD2023-FastGR.pdf>
  Claimed 9.324x for a GPU L-shape pattern-routing kernel against the sequential CPU version,
  and 2.489x for the whole router against CUGR, on which it is built, with one RTX 3090. A
  second variant adds Z-shape patterns: 27.855% fewer shorts, but its kernel gains only 2.070x
  and the router 1.970x, because it weighs many more candidate paths. The GPU runs only the
  pattern stage; maze routing in rip-up and re-route stays on the CPU, sped up 2.501x on
  average by a task-graph scheduler.
  - **Fewer layers, smaller gain, and the journal's tables make it a controlled comparison.**
    The twelve ICCAD 2019 cases are six pairs with the same nets and the same grid, one of
    nine metal layers and one of five (Table III). From Tables VII and VIII:

    | L-shape version against CUGR | nine layers | five layers |
    |---|---|---|
    | whole router | 2.68x to 3.36x | 1.46x to 2.50x |
    | GPU pattern stage | 9.1x to 22.9x | 2.2x to 4.9x |
    | CPU maze stage (scheduler) | 1.74x to 4.14x | 1.62x to 3.93x |
    | pattern stage's share of CUGR's time | 35% to 67% | 5% to 14% |

    The CPU scheduler gains the same on both; the GPU stage gains about a quarter as much on
    five layers. Our arithmetic from Table VIII, not a figure of the paper's: on the five-layer
    cases the GPU stage accounts for about 18% of the time saved and the CPU scheduler for the
    rest; on nine layers about 75%. With the Z-shape variant the GPU pattern stage is slower
    than CUGR's CPU one on three of the six five-layer cases (0.57x, 0.77x, 0.76x). The
    authors' own remark is that designs now have more than five layers.
  - The earlier DATE 2022 paper (**[read]** in full, with its tables,
    <https://past.date-conference.com/proceedings-archive/2022/pdf/0440.pdf>), on one RTX 2080,
    shows the same split: 2.426x on average, 1.38x to 2.41x on five layers against 2.6x to
    3.3x on nine, the kernel 2.8x to 6.6x against 10x to 27x. So the larger GPU did not close
    the gap. The authors note the weakening; that the kernel works over pairs of layers (its
    candidate count grows as the square of the layer count) is our reading of why.
  - **For item 19:** a two- or four-layer board has fewer layers than any of their cases, and
    on their five-layer cases most of the gain was CPU scheduling, not the GPU. With GAMER's
    19.85x and 2.7x (item 19 above): a kernel's gain is several times the router's.

**Against the plan:**

- The architecture the report recommends first, A* under negotiated congestion with legality
  checked at commit, is what HyperRoute is.
- Its second, GPU sweeps, is item 19's question. Nothing here changes the order: CPU first.
- Its third is new: a coarse field, or a conductance network reinforced by a threshold rule, that
  proposes corridors for the exact search. It would compete with items 9 and 11. A wavefront run
  once without direction state gives an exact cost-to-goal on the static grid, which a field
  cannot; pcb-routing's two-pass search is reported to work that way (the plan, section 5; its
  source has not been read).
- If a field is tried, three things decide it. It must be deterministic: fixed iteration counts
  and integer or fixed-order arithmetic, or sessions will differ between machines. Its work must
  be counted, since the gate measures A* expansions and would not see it. And the search needs an
  unrestricted fallback, or a wrong corridor makes a routable connection fail.
- Several discharges grown at once do not solve congestion. In the review, streamers from one
  electrode push one another apart, and can be drawn to a channel that has already bridged
  the gap. The first spreads paths out without regard to which may use what, and the second is a
  short between nets. Negotiation stays.

The report's remaining sources were opened as abstracts or excerpts and add nothing to the
reading above: a 2008 workshop introduction on streamers and lightning; the Lightning Search
Algorithm survey (a metaheuristic proposed in 2015); a fast iterative eikonal solver for
triangulated surfaces (Fu et al., 2011); InstantGR's repository, paper and journal version;
PathFinder (McMurchie and Ebeling, 1995) and architecture-adaptive A* (Sharma and Hauck); a
routing-demand estimator for placement (Spindler and Johannes, DATE 2007); the Delaunay-mesh
conflict-based-search paper listed under item 14, whose abstract now opens; and KiCad 10's
manual. No figure in this section is from HyperRoute.

## Third round: five notes on search, hierarchy and hypergraph partitioning (2026-11-20)

Lee supplied five text notes and asked what speed they hold for us. They are kept as received in
`research/notes-2026-11-20-search-and-partitioning/`; their source is not stated and they cite
almost nothing, so each statement in them is a claim, not a finding. This section sets them
against the plan and the code of `main` at `13a9977`. Three of their suggestions were cheap
enough to try at once; the runs are in
[bench/sweeps/2026-11-20_vm-hypot-avx2-weight/](../bench/sweeps/2026-11-20_vm-hypot-avx2-weight/README.md)
(the 2-core VM, GCC, unmerged builds). Everything else here is reading.

**In one line:** most of the notes describe what HyperRoute already is or already plans. One
suggestion is worth a small change now, two are new candidates for the plan (fixed-point costs,
and multilevel routing for boards above a size threshold), and the two partitioning tools do
not fit.

### Measured (unmerged builds; nothing on `main` changed)

- **"Squared or plain Euclidean distance when only comparing" (note 1): `norm()` without `hypot`.**
  `norm()` in `include/kr/geometry.hpp` calls `std::hypot`; the exact clearance checks reach it
  through the distance functions of `src/geometry.cpp`. With `std::sqrt(x*x + y*y)` in its place, **StickHub-rules-sealed
  (synthetic) routes in 193 s against 272 s, 1.41x** (two interleaved rounds), with the same
  expansions and a byte-identical session on GCC and Linux, 0 new DRC violations, and `ctest`
  167 of 167. interf_u and coldfire do not move (under 2%). So the gain is where a wide or
  high-clearance class makes the exact checks dominate, which is item 10's case, and nowhere
  else that was measured. Not known from these runs: the session on MSVC and on macOS; any real
  board. **This repeats, independently, what pull request #42 measured the same evening**
  (the same one line, 1.44x on that board, draft), and #41 compares squared distances with no
  root at all (1.52x, draft). This session learned of both only after its own runs. Their
  `build-test` jobs, golden hashes included, were green on Linux, Windows and macOS when read
  at 22:56 UTC; Lee decides which lands. `src/router_internal.hpp` already explains why the grid router's
  own lengths avoid `hypot` (it need not be correctly rounded; `sqrt` must be), so the change
  moves the exact checks towards the gate's determinism rule, not away from it.
  **Since then (2026-11-21): #42 was merged** (`ccb96d9`), with a fallback to `hypot` where the
  sum of squares would overflow or vanish and a contact tolerance in the verifier and
  `pull_tight`, both asked for by review; #41 was closed. As merged it measures 1.38x on
  StickHub-rules-sealed (synthetic) against the `main` before it, with byte-identical sessions
  on ten boards; see [PERFORMANCE.md](PERFORMANCE.md), "`hypot` in the exact checks". The
  paragraph above is the measurement as it was made, before that.
- **"`-march=native`" (note 1).** With `-march=x86-64-v3` the sessions are identical and nothing
  is faster on interf_u, coldfire or StickHub-rules-sealed. Pull request #40's notes on item 10
  report that GCC's vectoriser accepts almost no loop of the hot files, which fits. Not worth a
  second release binary.
  Item 8 had already measured link-time optimisation (no change) and profile-guided
  optimisation (9.5% on interf_u, none on video, not adopted).
- **"Weighted A\*" (note 1).** `--astar-weight` exists. Above 1 the whole run costs more, not
  less: interf_u expands 6% more at 1.1 and 3.6 times as much at 2; StickHub twice as much at 1.1
  and loses six connections. A cheaper single search gives worse paths, and negotiation and the
  later phases pay for them. The README's "the sweep found no better setting" stands, now with
  figures above 1. (interf_u at 1.1 routes 197 of 200 with 101 vias against 67: one run, not a
  setting to adopt.)

### Already done, or measured and set aside

| the notes suggest | here |
|---|---|
| flat arrays indexed `y * width + x`, packed hot records, no allocation per node | item 8 (done): one 32-byte search record per node, one record per cell for the via memo |
| a heap of plain keys instead of `std::set` | item 8: 64-bit keys in a radix heap with a small exact 4-ary heap |
| an indexed heap with decrease-key | set aside in item 8: it changes which nodes the stale tolerance lets be expanded twice, so the output moves |
| neighbours computed on the fly | so it is |
| a spatial hash rather than a tree for clearance | `SpatialIndex` in `src/obstacles.hpp` is a bucket grid |
| prefetching, link-time and profile-guided optimisation | item 8: measured, not kept |
| rip-up and reroute with negotiated congestion; via and layer costs in the edge cost | the router's design |
| order nets by difficulty | negotiation starts in order of half-perimeter and then negotiates; item 28 is about its convergence |
| route independent nets in parallel | items 27, 12 and 13 |
| GPU | item 19 |

### Already in the plan under another name

- **Global then detailed routing; hierarchy; "search a small abstract problem first" (notes 2
  and 3).** Item 11 is this: a coarse graph with a capacity on every boundary, negotiated, then
  the detailed search inside the corridor with a fallback. Today's coarse corridors are the same
  idea without capacities.
- **The region-and-port graph of tscircuit's "hypergraph" autorouter (note 3).** Its regions are
  free space and its ports are the crossings between regions; search is A* over ports
  (<https://github.com/tscircuit/hg>, **[README only]**; the blog post the README points to,
  <https://blog.autorouting.com/p/hypergraph-autorouting>, was seen only as a search excerpt).
  Item 11's capacities on boundaries are the same object on a uniform coarse grid. What the
  note adds is regions of unequal size, so that open areas are one node. That would shrink a
  graph which is already small; no source gives a figure, and the coarse part of our expansions
  is already counted, so item 11 can say whether the coarse graph's size matters before anyone
  builds an irregular one. The note's "almost free" is the author's description of his own
  router, in TypeScript, on his own boards.
- **HPA\* and precomputed crossing costs; "jump tables" for static obstacles (notes 1 and 2).**
  A cached cost of crossing a cluster is stale as soon as negotiation changes a cell's cost,
  which is every pass. The part that survives is a distance on the static grid, and that is
  item 9: a backward pass on the coarse grid as an admissible look-ahead, cached per net tree,
  doubling as an exact failure test.
- **Bidirectional A\* (note 1).** Our search grows from a net's whole tree towards a set of goal
  cells with marks per net; a second frontier needs a meeting rule that stays exact under
  direction-dependent costs. Its best case is about half the expansions of a search that
  succeeds in the open. 12 of the 20 costliest searches on video and coldfire fail, and a search
  that fails floods from both ends. Item 9's backward pass gets the benefit on both kinds.
- **Escape first, then area routing (note 2).** Item 15.

### New: integer costs (item 30 of the plan since 2026-11-21)

- **Integer (fixed-point) costs (note 1).** Costs are `float` today. Item 8's result names two
  exact savings that float rounding blocks: a heap without stale entries (the open list is
  still about a quarter of the A* loop) and a cache of via ancestors (the parent-chain walk is
  about 10%). The second round found a bucket queue credited with 30% less processor time in
  pcb-routing and a bucket heap for small integer costs (Fereday and Hansen), both on this page
  and both set aside
  because they change the pop order. With costs as scaled integers, ties and re-parenting are
  exact, a bucket queue is an exact priority queue, and the result no longer rests on any
  platform's float behaviour. **This is our inference, not a source's claim, and nothing was
  measured.** What it costs: the output changes once (every baseline and golden hash); history
  and present-congestion costs are real multipliers today and would have to be quantised without
  changing how negotiation converges, which is the part most likely to fail; and the diagonal
  step needs a fixed ratio. Its ceiling is the cost per expansion, not the expansions: if half of
  the open list's quarter and all of the 10% went, about 1.3x on the plain boards, and less
  where exact checks dominate. That figure is a guess from item 8's shares.
  Item 9 lowers expansions and is worth more. Since 2026-11-21 it is item 30 of
  [PLAN.md](PLAN.md), after item 9 and second to item 11, because each moves every baseline.

### New: multilevel routing above a size threshold (item 31 of the plan since 2026-11-21)

**Corrected on 2026-11-21.** This section first put multilevel routing under "Does not fit",
because the largest board measured has 1,458 connections. Lee's correction: larger boards are
coming, so the size of today's sample boards is not a reason to rule it out. It is a candidate,
chosen at run time by a decision of the form "if connections > N, try multilevel".

- **What it is (note 2, unverified: no paper was read for it).** More than two levels of the
  hierarchy item 11 starts: cells are merged into larger cells level by level, local nets are
  routed and the remaining capacity is estimated on the way up, the smallest problem is solved
  at the top, and the result is refined level by level on the way down, with rip-up where a
  level is congested. The note names Cong and others, Lin and Chang, and MARS as the sources;
  none was opened, so its "very high" reduction and "excellent" quality are the note's words.
- **How it sits beside the plan.** Item 11 is its first two levels. If item 11's coarse stage
  takes a graph with capacities on its boundaries and a cell size as a parameter, and does not
  assume that the level below it is the fine grid, a third level is the same code applied to
  its own output. That costs item 11 little if it is asked for at the start and a rewrite if
  it is not. This is our inference.
- **The decision.** `N` is not known and must come from measurement, not from this page. No
  board in either corpus is large enough to show where two levels stop being enough. A count
  of connections is the simplest test; the number of nodes in item 11's coarse graph (board
  area and layers over the cell size) may predict the cost better, since a large sparse board
  and a small dense one can have the same count. Both should be recorded per board so the
  threshold can be chosen from data. Below `N` the router must behave exactly as it does
  without the option, so that today's baselines do not move.
- **What it needs before it can be judged.** Boards well above 1,458 connections (item 5's
  boards, or a synthetic stand-in made by tiling a demo, labelled synthetic); item 11 landed,
  with its coarse expansions and time reported per board; and the sources read in full.
- **Why it might fail.** The known weakness of every hierarchy: a level's answer may have no
  realisation one level down, and each extra level adds a place for that to happen. Item 11's
  fallback (search without the corridor) is the guard and would be needed at every level.
  Determinism at any thread count has to hold through the levels.
- **Where it goes.** Item 31 of [PLAN.md](PLAN.md), added on Lee's word on 2026-11-21, after the
  gap is closed. It is not before item 11 and not needed for the bar of decision 18, which is
  on today's eight boards.

#### Multilevel routing sources verified (2026-12-15, item 31 / Step S14)

The three classic multilevel schemes named by the unverified note above were checked against their
primary publications (no technique here was implemented in HyperRoute; every cited figure is the
source's own on its own benchmarks):

- **Cong, Fang, and Zhang, *Multilevel Approach to Full-Chip Gridless Routing*, ICCAD 2001**
  (pp. 396–403; **[abstract; benchmark table verified in Lin & Chang ICCAD 2002 / TCAD 2004]**):
  - *What it coarsens:* A finest-level routing-tile grid `G_0` whose tile-boundary capacities are
    estimated by a line-sweep algorithm over variable-width/variable-spacing obstacles, recursively
    merging `2 × 2` adjacent tiles into coarser tiles until tile count drops below a threshold.
  - *Way up vs. coarsest vs. way down:* On the way up (coarsening) it performs **resource
    estimation only and routes zero nets**. At the coarsest level it computes an initial global
    routing with a **multicommodity-flow** solver (avoiding net-ordering bias). On the way down
    (uncoarsening) it expands tiles level by level using a **modified constrained global maze
    router** (preferring the parent coarse-tile corridor, but permitted to detour outside it under
    local congestion) as local nets enter each level. After reaching `G_0`, tile-to-tile global
    paths are handed to a separate tile-by-tile gridless detailed router.
  - *Boards vs. chips:* Evaluated on **11 VLSI/MCM benchmarks** (9 standard-cell/macro-cell ICs
    `Struct`, `Prim1`, `Prim2`, `S5378`–`S38584` on 3 layers, plus 2 multi-chip modules `Mcc1`
    and `Mcc2` on 4 layers; **zero PCBs**). Claims 3×–75× speedup over wire-planning detailed
    routing (DUNE); in Lin & Chang's Table 3 comparison (440 MHz Sun Ultra-5, 384 MB RAM) it
    averages 96.5% completion (100% on 3 of 11 circuits; 2 of 11 in TCAD 2004 text).
- **MARS — Cong, Xie, and Zhang, *An Enhanced Multilevel Routing System*, ICCAD 2002** (pp. 51–58),
  extended as **Cong, Fang, Xie, and Zhang, *MARS: A Multilevel Full-Chip Gridless Routing
  System*, IEEE TCAD 24(3), 382–394, March 2005** (<https://doi.org/10.1109/TCAD.2004.842790>,
  **[excerpt: TCAD 2005 abstract, figures, and experimental notes; UCLA VAST project page]**):
  - *What it coarsens:* The same recursive `2 × 2` tile-grid coarsening with line-sweep capacity
    estimation, adding **resource reservation** during coarsening to hold back capacity for local
    nets that will appear at finer levels.
  - *Way up vs. coarsest vs. way down:* Coarsening still routes no detailed copper, performing
    capacity estimation plus local-net resource reservation. The coarsest level combines
    multicommodity-flow initial routing with a **congestion-driven graph-based Steiner tree
    heuristic** (replacing Manhattan MST). Uncoarsening applies **history-based multi-iteration
    constrained maze refinement** (PathFinder-style congestion history across iterations at each
    level, preferring parent corridors while allowing detours), followed by pin assignment and
    tile-by-tile gridless detailed routing (slit-tree + interval-tree connection graph).
  - *Boards vs. chips:* Same 11 IC + 2 MCM benchmarks (**zero PCBs**). Reports >10% higher
    completion and 11.7× speedup over the ISPD 2000 three-level DUNE flow, and 2×–18× fewer failed
    nets than Cong et al. 2001 (Sun Ultra-10 440 MHz). Notably, MARS observes that on the MCM
    cases (`Mcc1`, `Mcc2`) most nets span the substrate and are planned at the coarsest level
    rather than distributing smoothly across levels.
- **MR — Lin and Chang, *A Novel Framework for Multilevel Routing Considering Routability and
  Performance*, ICCAD 2002** (pp. 44–50, <https://cc.ee.ntu.edu.tw/~ywchang/Papers/iccad02-mr.pdf>,
  **[read]**), journal version **Chang and Lin, *MR: A New Framework for Multilevel Full-Chip
  Routing*, IEEE TCAD 23(5), 793–800, May 2004** (<https://doi.org/10.1109/TCAD.2004.826547>,
  **[read]**):
  - *What it coarsens:* Partitions the layout into level-0 tiles `G_0` (edges weighted by
    tile-boundary track capacity) and recursively merges `2 × 2` adjacent tiles into one coarser
    tile at level `i + 1` until tile count falls below a threshold.
  - *Way up vs. coarsest vs. way down:* **Integrates global routing, detailed routing, and exact
    resource estimation at every coarsening level.** Nets are decomposed into 2-pin MST
    connections; at level `i`, every local connection wholly inside a level-`i` tile is routed
    first by L-shaped then Z-shaped global pattern routing and immediately realized by **detailed
    maze routing** (with local refinement and SPVM simultaneous pathlength/via minimization),
    updating exact boundary channel densities before merging `2 × 2` tiles. Connections that
    overflow both L and Z patterns are deferred as failed nets (requiring no separate
    multicommodity-flow solve at the coarsest level). On the way down (uncoarsening), tiles expand
    back `1 -> 4` from level `k` to `0`, refining only failed (or timing-violating) nets with
    global maze routing + detailed rip-up/reroute.
  - *Boards vs. chips:* Same 11 IC/MCM circuits (`Mcc1`–`S38584`, 1,694–28,177 two-pin connections,
    3–4 layers; **zero PCBs**). Achieves 100% completion on all 11 circuits (7.7 s on `S9234` to
    7,203.3 s on `Mcc2`, 450 MHz Sun Ultra-60, 2 GB RAM; memory 14 MB on 2-layer `S9234` to
    744 MB on 3-layer `S38584`). A follow-up (**Ho, Chang, Chen, and Lee, ICCAD 2003**,
    <https://cc.ee.ntu.edu.tw/~ywchang/Papers/iccad03-cmr.pdf>, **[read]**) inserts an
    intermediate crosstalk-driven layer/track assignment stage between coarsening and uncoarsening
    and reports 6.7× speedup over MR on the 6 timing-annotated IC circuits.

**Where PCBs diverge from these IC/MCM multilevel schemes (ours):**
1. *Continuous clearances, mixed widths, and irregular pads vs. uniform HV track grids:* All three
   papers assume alternating preferred-direction (H/V) IC metal layers with regular track pitch
   and scalar channel-density capacities. PCBs allow 45° routing on every layer, mixed net-class
   widths and pairwise clearances, irregular SMD/TH pad shapes, keepouts, and board-edge rules; a
   tile boundary's scalar track count only approximates geometric feasibility, and committing
   detailed local routes bottom-up (as MR does) can lock fine-pitch escapes or wide-clearance
   corridors before cross-board nets arrive.
2. *Through-hole vias couple all layers:* IC vias link adjacent layers `k` and `k+1`, whereas a
   PCB through-hole via pierces every copper layer with an annular ring and drill-to-drill
   clearance, tightly coupling vertical congestion inside every coarse tile.
3. *Long board-level buses collapse to the coarsest level:* As MARS notes on the MCM cases
   (`Mcc1`, `Mcc2`), module- and board-level buses span large fractions of the outline rather than
   obeying standard-cell Rent's-rule locality — directly paralleling cross-board buses on real
   PCBs and on item 31's synthetic tiled-`video` suite.

### Does not fit

- **Jump Point Search (note 1).** It needs a uniform-cost grid. Ours has a cost per cell that
  negotiation changes every pass, per-class clearance, via and corner costs. On a non-uniform
  grid its pruning is not valid, and the note's "order of magnitude" is for open game maps.
- **Mt-KaHyPar and PaToH (notes 4 and 5), and netlist partitioning in general (note 3).** They
  divide a netlist into balanced blocks with few nets cut. That decides something when the parts
  are still to be placed. Ours are placed: which nets meet is fixed by where the pads are, not
  by the netlist's connectivity, and two nets with no pin in common contend whenever their
  windows overlap. What items 12 and 27 need is independence in space (ParaDRo's cut lines,
  above) or a conflict graph, whose connected components and a greedy colouring are a few lines.
  That holds at any board size: it is not an argument from today's small boards, and larger
  boards do not change it. And as dependencies:
  Mt-KaHyPar is MIT-licensed (<https://github.com/kahypar/mt-kahypar>, **[README]**) but brings
  TBB to three platforms and needs its deterministic preset for our gate; PaToH is distributed
  as binaries, not source. Its manual's licence section gives the binary free for
  non-commercial research use and sends commercial use to the author for a separate licence;
  it says nothing about redistribution (<https://faculty.cc.gatech.edu/~umit/PaToH/manual.pdf>,
  section 6, **[that section only, through a summarising reader]**; Zoltan's user guide,
  <https://sandialabs.github.io/Zoltan/ug_html/ug_alg_patoh.html>, **[read]**, says the same of
  use). A closed binary under those terms looks unsuited to shipping inside an AGPL release,
  but that is our reading and not a legal conclusion: it would need the author's terms and a
  licence review before anyone relied on it either way. The notes' speed and quality figures for
  both are for partitioning benchmarks and say nothing about routing time.
- **`restrict`, `inline`, templates for the cost function (note 1).** The profile is cache
  misses, the open list and the exact checks; none of these is a call the compiler fails to
  inline. Not measured.

### What this changes

No existing item of the order of work is moved; two items are added to its step "after the
gap is closed" (below). The way round `hypot` is the only gain found that is ready, and it is
already in hand as pull requests #41 and #42: this round adds a second, separate measurement
of #42's change and nothing more. It helps only boards with wide or high-clearance classes.
Fixed-point costs and multilevel routing above a size threshold became items 30 and 31 of
[PLAN.md](PLAN.md) on 2026-11-21, both after the gap is closed; the second adds one bullet to
item 11.

## Fourth round: speed techniques not covered before (2026-11-21)

Lee asked for further research into areas not considered before, in old literature as well as
new. Three generated reports are kept as received in
[research/parallel-deep-research-2026-11-21/](research/parallel-deep-research-2026-11-21/REPORT.md)
(one Parallel deep-research run and two chained follow-ups, processor `pro-fast`, with the
prompts; the first prompt listed everything in the rounds above as already covered). This
section is our reading of them against `main` at `6603df8`.

**Nothing in this round was built, run or measured on HyperRoute for it.** A figure given for a
paper or another program is the source's own, on its own benchmark, which is named. Where a
figure is HyperRoute's, it is an earlier measurement of ours and is said to be ours where it
stands (the costliest searches, the profile of StickHub-rules-sealed, the 1.14x of huge pages
on Linux). Evidence marks as above, with one addition: **[excerpt]**
means the paper or file was fetched and the passages that hold the quoted figures were read, not
the whole text.

**In one line:** no technique was found that is both new to the plan and backed by a
measurement on PCB detailed routing. The useful finds are evidence and method for items the
plan already has (13, 9, 11, 14), three cheap experiments for the PC, and several negative
results that close questions.

### The reports' suggestions that the router already has, or has already rejected

The reports were given a short description of the router, not its code, so some of their
ranked suggestions are not news:

- **"Compact hot search state plus deterministic heap variants"** (the first report's rank 1).
  Item 8 did this: the open list is a radix heap of 64-bit keys with a small 4-ary heap beside
  it (`src/astar_heap.hpp`), and a node's search state is one 32-byte record (`NodeRec` in
  `src/router_internal.hpp`). d-ary heaps,
  insert-only updates and generation stamps add nothing to that.
- **"Connection-local rip-up with whole-net escalation"** (rank 2). That is
  `--partial-negotiation`, measured and rejected: the endgame did much worse after partial
  passes, and "partial negotiation as the default" is on the ruled-out list of `AGENTS.md`.
  The source behind the suggestion does give new figures, below; they do not reverse our
  measurement.
- **Local pull-tight inside a fixed corridor.** `src/smooth.cpp` does it after export.
- **Searching a window first and the whole board on failure**, and the coarse corridor for
  large windows, are in the router already; so "adaptive guides" is item 11 under another name.
- **Bulk-synchronous batches of independent nets** (Dr. CU) is what a negotiation pass does
  today, with the mean batch of 1.43 nets on video that item 12 exists to fix.

### New evidence for items the plan already has

| plan item | source | what it adds | mark |
|---|---|---|---|
| 13 (and 27) | Moctar and Brisk, *Deterministic Parallel Routing for FPGAs based on Galois Parallel Execution Model* <https://infoscience.epfl.ch/server/api/core/bitstreams/76527363-19d6-49de-bb45-5bf2ce7a6236/content> | PathFinder in VPR 5.0 parallelised two ways, on one machine: nets in parallel, and the maze expansion of one net in parallel. At 8 threads the deterministic versions reach **1.84x and 3.67x**; without determinism 2.67x and 5.46x (ten IWLS 2005 circuits, 8 Xeon E5540 cores, against sequential VPR). | [excerpt] |
| 13 | fastroute, `docs/PERFORMANCE.md` <https://github.com/parisxmas/fastroute/blob/main/docs/PERFORMANCE.md> | Its parallel optimiser hands candidates to workers in order and **consumes results strictly in candidate order as soon as each is ready**, discarding everything after the stop point, so the result is the same at any thread count: interf_u 9.74 s to 7.93 s at 8 threads against fixed chunks with a barrier. The file says the output was checked identical at 1, 2, 3, 5 and 8 threads. | [excerpt] |
| 9 | Sturtevant, Felner, Barrer, Schaeffer and Burch, *Memory-Based Heuristics for Explicit State Spaces*, IJCAI 2009 <https://ijcai.org/Proceedings/09/Papers/107.pdf> | **Canonical heuristics**, the counterpart of the differential (landmark) heuristic already ranked: exact distances among k chosen states, and for each state its nearest one. On a 512 x 512 room map: octile distance expands 21,686 nodes on average, 10 canonical states 3,440, 125 canonical states 760. Game maps, uniform costs, no time or hardware seen. | [excerpt] |
| 11 | Qi et al., *High-Performance Detailed Routing With Route-Based ILP and Adaptive Global Guides*, TCAD 2026 <https://www.cse.cuhk.edu.hk/~byu/papers/J193-TCAD2026-DRoute.pdf> | Whether a search follows the global guide is decided **per region, not per design**: 19.5% shorter runtime and 9.2% fewer vias on ispd18_test10 against their own earlier version. Overall 3.6% faster than TritonRoute-WXL at 6 threads. VLSI detailed routing. | [excerpt] |
| 28 | Vercruyce, Vansteenkiste and Stroobandt, *CRoute*, FCCM 2019 <https://backoffice.biblio.ugent.be/download/8640095/8640096> | Rerouting only congested connections: **8.5x fewer rerouted connections, 6.2x fewer PathFinder iterations, 3.4x less routing runtime** than VPR 7.0.7 on Titan23 (Stratix IV). Their schedule: present factor 0.5 for two iterations, then doubled each iteration; history factor 1 throughout. | [excerpt] |
| 14 | Shin, *Two-Dimensional Routing and Compaction in Computer-Aided Design of Integrated Circuits*, PhD thesis, UCB/ERL M87/92 (the MIGHTY router is its chapter 2) <http://www2.eecs.berkeley.edu/Pubs/TechRpts/1987/Archive/ERL-87-92.pdf> | **Weak modification**: push part of an existing path aside while keeping its connection, tried before anything is ripped up, and tried when a path is merely bad (too many bends), not only when it is blocked. Strong modification rips up along a least-cost path. Details below. | [read: chapter 2 and section 4.1.1] |

What each means for us (our reading, not the sources'):

- **Item 13: the Moctar figures are the only measurement found of both kinds of parallelism in
  one PathFinder router, with determinism required.** Parallelism inside a search scaled twice
  as well as parallelism across nets, and determinism cost a third of the speed-up. That agrees
  with our own finding that batches of disjoint nets are small, and with the first round's
  MultiQueue paper. Their determinism is "the same parent for each vertex at any thread
  count"; ours also needs the same expansion count against a budget, which they do not address.
  Their queue is built on software transactional memory, which we would not copy.
- **Item 13: fastroute's ordered consumption is a pattern for the endgame, repair and
  clean-up**, where a list of candidates is tried in a fixed order and the first that passes
  is kept: evaluate candidates on workers against the board as it stands, take results in list
  order, and throw away everything computed after the first one that changes the board. It
  reproduces the serial result exactly; the cost is discarded work. This is the one concrete,
  measured mechanism in this round for work that is serial today.
- **Item 9: canonical states are a second way to hold static-grid distances.** The first
  round's caution holds and the second follow-up repeats it: such a table is a lower bound
  during negotiation only if it is built on a fixed relaxed metric (pads and keepouts, no
  congestion, no bend cost). A table built from negotiated costs is not.
- **Item 11: decide per region whether a search is held to its corridor**, not once per board.
- **Item 28: CRoute's figures are from an FPGA, where a legal routing has no endgame.** Our
  partial negotiation lost in the endgame. They are a reason to look at *why* ours lost when
  item 28 studies convergence, not a reason to turn it on. Their present-cost schedule is a
  data point for that item; single knobs stay ruled out.
- **Item 14: a bounded "push aside" operator before rip-up** is the one idea from the old
  literature that the plan does not have. KiCad's interactive router shoves tracks in the same
  spirit; that comparison is ours. Unmeasured anywhere we could read.

### Cheap experiments for the PC (all 8 demos, interleaved, as `AGENTS.md` says)

None has been run on this router, and none has a figure for it or for this processor. Each
is required to leave the output byte-identical, and that is not known until it is checked: the
session's hash against the base build's is the first check, and a variant that fails it is out
(a profile-guided build in particular may change floating-point results).

1. **mimalloc in place of the MSVC allocator.** fastroute reports bm05 15.22 s to 13.78 s and
   interf_u 17.15 s to 15.91 s from restoring mimalloc, 7 to 9% [excerpt]. Against it:
   jemalloc on the Linux VM showed nothing for us (#44), and our A* loop does not allocate.
2. **Profile-guided optimisation with link-time code generation** (MSVC `/GL`, `/LTCG`,
   `/GENPROFILE` then `/USEPROFILE`). fastroute has a PGO build script trained on several
   boards; its measured effect was not in the passages read. Train on some demos, measure on
   all, and compare the sessions: the build must not change floating-point results.
3. **Large pages on Windows.** Microsoft's procedure [excerpt,
   <https://learn.microsoft.com/en-us/windows/win32/memory/large-page-support>]: the account
   holds `SeLockMemoryPrivilege`, enabled in the token with `AdjustTokenPrivileges`; the size
   comes from `GetLargePageMinimum`; `VirtualAlloc` is called with `MEM_LARGE_PAGES` and a
   size that is a multiple of it. This needs code (an allocator for the grid arrays with a
   fallback when the request fails) and the right on Lee's account. The 1.14x on Linux (#44)
   is the reason to try; it is not a figure for Windows.
   "The gaps, searched again" below has two measurements from other programs on Windows.

### From the old literature

Three of these were read in full on 2026-11-21, after the first version of this section had
quoted them from the generated report alone. The report's figures for them were right.

- **Dion, *Fast Printed Circuit Board Routing*, DEC WRL 88/1**
  <http://bitsavers.trailing-edge.com/pdf/dec/tech_reports/WRL-88-1.pdf> **[read]**. The `grr`
  router: a rectilinear grid, one trace width, vias on a coarser grid, a preferred direction
  per layer. It routed all thirteen board types of the Titan workstation with no manual wiring.
  Its table: 1,184 to 5,937 connections on four or six signal layers in 2.2 to 28.5 minutes of
  VAX 11/785 time (about 1.5 MIPS), and one failure: a board on two layers, given up after
  about 30 minutes with about 80% of its connections made. What bears on us:
  - **Cheap patterns first.** Each connection is tried with no via on one layer, then with one
    via from a short list of candidates, best first; only then a maze search. "About 90%" of
    connections must route this way or the board has too few layers; the table's maze share is
    2 to 14%. **The remaining tenth takes "well over 90%" of the time.** That is the shape of
    our own profile (a few searches cost most of the run).
  - **The maze search is over vias, not cells:** a via's neighbours are the via sites one
    single-layer trace away, found by a recursive walk of free channel segments whose cost
    depends on the segments met, not the distance.
  - **Blocked connections are found from the congested end.** Wavefronts spread from both ends
    at once, and the search fails as soon as either is exhausted. His reason: usually one end
    is boxed in and reaches one or two free vias, while the other reaches most of the board,
    so a search from the free end marks a very large area before it fails.
  - **Rip-up is local and undone where possible:** the connections around the point that got
    nearest the target are removed, the new one is routed, and the removed ones are put back
    exactly where they were; only those that no longer fit are routed again.
  - **Order matters more than anything else he measured:** the same board with its pins chained
    at random took 50 minutes against 2. Connections are sorted by straightness
    (`min(dx, dy)`), then length.
  - **"Halved the running time on most problems"** is confirmed, and its context matters: each
    channel was a binary tree of segments, and became a doubly linked list with a moving head
    pointer, because accesses while routing one connection are local to a small part of the
    channel. He also says that of the many changes tried for speed, "only a few were
    beneficial, and these could not be predicted ahead of time".
- **Finch, Mackenzie, Balsdon and Symonds, *A Method for Gridless Routing of Printed Circuit
  Boards*, DAC 1985**
  <https://www.cs.york.ac.uk/rts/docs/DAC-1964-2006/PAPERS/1985/DAC85_509.PDF> **[read]**. A
  flood router with no cell size: each "cell" is the largest free rectangle, entered across an
  edge or through a via site, and the track is only placed on the way back. Obstacles are held
  in a four-dimensional binary tree after Lauther (DAC 1980), whose size follows the number of
  obstacles, not the grid. One board is reported: 285 connections, 96 nets, two layers,
  17.25 square inches, on a VAX 11/750. Single pass 96.8% in 13 minutes; multi-pass 95.1%
  valid after 15.0 minutes and 100% after a second pass of 13.6; two smoothing passes of 12.8
  and 11.8 minutes took vias from 93 to 83 and segments from 1,151 to 908. No comparison with
  a grid router on the same board. Two things worth knowing:
  - **"Least invalid routing" is negotiation, in 1985.** Every connection gets a path on every
    pass; where no legal one exists it takes the path that crosses others least, and a
    crossing costs more against a net already laid this pass than against one left from the
    last. Nets are ordered by their cost on the pass before, dearest first.
  - A different architecture from ours. Of interest only for boards far larger than today's,
    and the authors note that forcing a coarse grid on it makes it slower, not faster.
- **Shin's thesis (MIGHTY), chapter 2 and section 4.1.1** **[read]**; the compaction chapter
  was not read. A two-layer switchbox and channel router on a symbolic grid, for integrated
  circuits, not boards.
  - **The path search starts from every component of the net at once** and stops where two
    wavefronts meet; he proves the path found is a cheapest one joining any two components.
  - **A path is judged before it is kept.** One with too many "floating" segments (three to
    five) is a bad path, and weak modification is tried to get a better one, so that poor
    intermediate results are not built on.
  - **Weak modification** has three moves in four directions (push one grid step, jump over
    another net's segment, push with a change of layer at the blocked point), applied
    recursively to a stack of nets. A table of which move was last tried between each pair of
    nets stops it oscillating.
  - **Strong modification** rips up along the cheapest of the straight, L and Z paths between
    the blocked pins. A net's "difficulty" rises by a fixed amount each time it is ripped, so
    the same net is not ripped again and again: a history cost by another name.
  - **Figures**, on a VAX 11/785: Burstein's switchbox in 2.7 s plus 1.3 s of post-processing,
    in 22 columns where every other router listed needed 23 (39 vias, length 541; WEAVER 41
    and 531, and 1,390 s on a VAX 11/780, a different machine and a rule-based program);
    Deutsch's channel in 178 s with 27 weak and 16 strong modifications. Both kinds were
    needed: some examples were settled by weak modification alone, others hardly helped by it.
    Measured run time grew as the grid size to the power 1 to 1.5. No figure for either
    operator alone.
  - He expects the multi-layer successor to need a gridless structure, because pitches and
    widths differ by layer.
  - **Checked against a second source:** a Berkeley survey of 1999 (Khatri et al., UCB/ERL
    M99/15 <https://www2.eecs.berkeley.edu/Pubs/TechRpts/1999/Archive/ERL-99-15.pdf>
    [excerpt]) describes the same moves, the same history and the same difficulty index, and
    lists MIGHTY among several shove-aside routers; the journal paper's abstract (TCAD 1987)
    gives the same switchbox result.
- **Soukup 1978, Hightower 1969, Mikami and Tabuchi 1968, Hadlock 1977, Heyns et al. 1980,
  Rubin 1974**: known from the generated report only **[report]**. Line probes and detour
  ordering assume uniform costs. Under negotiated costs a long probe must still add up every
  cell's cost, so they do not replace the search.

What the three add for us (our reading):

- **A failed search could be found from its other end.** Twelve of our 20 costliest searches
  on video and coldfire fail, after flooding their window from the source. Dion's observation
  is that the boxed-in end is usually the cheap one to exhaust. Whether that holds here is a
  count, not a build: for each failed search, the number of cells reachable from its target
  inside the same window. If that number is usually small, a probe from the target with a
  small budget, before or beside the search, would end most failures early. It would change
  expansion counts, and so output wherever a budget binds. A candidate for the search lane
  beside item 9; third-round reading had set aside bidirectional search for *found* paths,
  which is a different use.
- **A cheap first try.** We wrote in the first version of this section that a pattern-first
  step saves little here, since A* with a consistent heuristic expands little more than the
  path on an open connection. That is still our inference and still unmeasured; Dion's 90% is
  evidence that most connections of a board are of that easy kind, not that a pattern step
  beats A* on them.
- **Pin order** (Dion) and **"push aside before rip-up"** (MIGHTY, and Dion's "put back where
  it was") are the two ideas the plan does not have. The first is cheap to count; the second
  is item 14's to weigh.

### The gaps, searched again (2026-11-21)

The three reports recovered nothing for these. A second search by hand found the following;
none of it is a measurement on a router like ours.

- **SPECCTRA (Cooper and Chyan, 1989).** No paper by its authors was found. Its own tutorial
  [excerpt, <https://www.eltm.ru/old/store/tutorial.pdf>] says only that it stores pins, pads,
  wires and vias as shapes and not as the grid points they cover, so memory follows the number
  of shapes, and each shape carries its own rules. Its method, from the tutorial and a
  magazine series: every connection is routed on the first pass whatever it crosses, and later
  passes cut the conflicts by rip-up and by pushing neighbours; after five passes only the
  connections in conflict are routed again. One published log (437 connections) shows crossing
  conflicts falling 400, 408, 214, 129, 85, 43, 30 over seven passes of one or two seconds.
  That is negotiation with a shove step, which is what we already do without the shove. No
  comparison with a grid router. A Cadence patent by Chyan on tessellation-based routing
  (US 7,222,322) was filed in 2003; its status was not checked, and none was read.
- **SURF, the rubber-band router (Dai, Dayan, Staepelaere, Santa Cruz).** Four phases: global
  routing, local routing into a rubber-band sketch over a constrained Delaunay triangulation,
  "spoke" creation that turns the sketch into one that meets the spacings, and geometric
  wiring [excerpt, UCSC-CRL-92-39 and 93-04]. The routability test is on the triangulation's
  cuts. No run time was found in what was read. A related measurement from package routing:
  Liu et al. (DAC 2008, TCAD 2009) [excerpt] route 6,100 nets of nine package substrates with
  a topological router and leave 212 unrouted where an industrial A* with rip-up left 936, at
  run times "in the same order of magnitude" (and several times longer on most cases). It
  buys completion, not speed.
- **TopoR.** No algorithm paper with a measurement was found, only the vendor's articles and
  claims. Still unknown.
- **Burstein and Pelavin, *Hierarchical Wire Routing*, TCAD 1983** [abstract]: split the area
  in two, solve a 2 x n problem exactly, recurse. The authors say it is "usually by an order
  of magnitude faster than the routers based on wave propagation", and that the result does
  not depend on net or pin order. Its conditions are a uniform gate array, one direction per
  layer, a via at every turn and no wrong-way wire, none of which a board meets. Shin's thesis
  gives the standing objection: each level decides without the information of the levels
  below. A hybrid that searches a pyramid of coarser grids as a third dimension of the maze
  (Lin, Hsu and Tsai, ICCAD 1989 [abstract]) claims a hierarchical router's speed with a maze
  router's quality. Both belong with multilevel routing (third round), for whoever takes it.
- **Large pages on Windows.** Two engines that live on random access to large tables report
  it: Stockfish's documentation gives 5 to 10% more nodes per second as typical and up to 30%
  measured, on Linux and Windows [excerpt,
  <https://official-stockfish.github.io/docs/stockfish-wiki/Advanced-topics.html>]; a shogi
  engine's author measured a little over 10% on Windows from putting its hash and evaluation
  tables on large pages [excerpt, <https://yaneuraou.yaneu.com/2020/05/31/all-about-large-page>].
  Both warn that after a long session Windows may not find the contiguous memory, and advise
  a fresh boot. Windows has no automatic large pages: the program must ask. These are game
  engines, not routers; with #44's 1.14x on Linux they make the experiment worth its cost.
- **Morton or Hilbert order, and prefetching.** Nothing was found for A* on a grid. Nearby
  results: for Floyd-Warshall, Morton and blocked layouts came within 15% of each other (Park,
  Penner and Prasanna, TPDS 2004 [excerpt]); a better node order gave a route planner 1.3x
  over its default and 1.7x over a random order (Jacob and Sachdeva, ETH TR 531, 2006
  [excerpt]); a hardware prefetcher that knows the graph's layout gave breadth-first search
  2.3x in simulation (Ainsworth and Jones, ICS 2016 [excerpt]), which is not software
  prefetching. Our grid is already stored row by row with a 32-byte record per node, so the
  gain of a reorder is bounded by what row order loses on vertical moves. Still a gap.

### What was checked twice, and what was not

Lee asked that claims be checked against a second source. Done for: MIGHTY (above); the
shortest-path negative result (two versions of the implementation study's abstract agree);
CRoute (the conference paper and the later journal abstract by the same group, which is not
independent). Not done, each resting on one source: the Moctar figures, the canonical
heuristics, fastroute's own measurements, Dion and Finch (single reports of their authors'
own programs, on machines and boards that no longer exist).

### Negative results

- **The 2025 shortest-path result that beats Dijkstra's bound** (Duan et al.,
  <https://arxiv.org/abs/2504.17033>) is no use here. An implementation study
  (<https://arxiv.org/abs/2511.03007>) finds Dijkstra with a binary heap 3 to 4 times faster
  on graphs of up to 10 million vertices, grids included [abstract]. It also computes all
  distances from a source, where we stop at a target.
- **Lifelong Planning A\* and D\* Lite** (reusing a search's labels when costs change): no
  router was found that does it, and no figure. Our own item 23 counted how much there is to
  reuse: exact repeats are 4.88% of video's expansions and nothing elsewhere. The labels would
  also multiply the memory. Not recommended.
- **Customizable route planning and contraction hierarchies** (metric-independent
  preprocessing, quick re-customisation): turn costs alone grow the hierarchy four to more
  than ten times on road networks, by the source's own account [report]; we have eight arrival
  directions, vias and per-class clearances, and costs that change within a pass. A
  larger-board idea at most; multilevel routing above a size threshold (third round) is the
  simpler form of it.
- **Hash-distributed A\*** (up to 6.6x on 8 cores, planning problems) [report] is
  asynchronous: which parent wins depends on message timing. It breaks determinism as it
  stands.
- **Multi-agent path finding (PIBT, LaCAM)**: agents share a cell at different times; copper
  occupies its whole route at once. No application to wiring was found. Scheduling ideas only.
- **3D LineExplore** (Scientific Reports, January 2026,
  <https://www.nature.com/articles/s41598-026-36925-0>) [excerpt]: a gridless one-shot router
  claiming over 98% success on 11 public boards in seconds on a laptop, against Freerouting,
  ELECTRA and DeepPCB. No rip-up, small boards, the authors' own comparison, no code seen. Not
  a speed technique we can take.
- **FLUTE in place of Prim**: obstacle-free rectilinear Steiner trees. Our searches already
  join a pad to any point of the net's tree, so Steiner points arise without it. Unmeasured.

### Leads not followed

- FCRoute is now followed up: see "FCRoute, read further" below.
- The Tao of PAO (pin-access precomputation) for item 15's escape candidates; RWRoute (4.9x
  against Vivado at a 10% quality cost, the whole router, not one technique) [excerpt]; VTR 8's
  lookahead maps; CUGR 2.0 (routing by dynamic programming over a DAG of patterns before any
  maze search).
- Still without a measured figure after the second search: software prefetching in A*,
  clang-cl against MSVC, learned admissible heuristics, via minimisation, incremental pour
  refill, and TopoR. These are gaps in the search, not negative results.

### FCRoute, read further (2026-11-21, later the same day)

Wang, Feng, Zhou, Hao and Zhang, *FCRoute: A Fast FPGA Connection Router Using Soft
Routing-Space Pruning Algorithm*, IEEE TCAD 42(3), 887 to 899, March 2023
<https://doi.org/10.1109/TCAD.2022.3188964>. **[abstract]: the full text is behind IEEE's
paywall and no open copy was found.** What follows is from its abstract, and from an
open-access paper that builds on it and criticises it: Liu and Xiong, *DeepRoute*, Electronics
14(23), 2025 <https://www.mdpi.com/2079-9292/14/23/4572> [excerpt].

- **What it does.** When a node is expanded its successors are sorted into high and low
  priority, and only the high-priority ones are explored ("fast maze search"). If that search
  runs dry before it reaches the sink, a backtracking step lets in the low-priority nodes that
  look promising, and the fast search starts again. DeepRoute's authors say the priority is
  geometric nearness to the target.
- **Its figures.** Fewer than half the routing-resource nodes explored on average, 38% less
  runtime, and 45% with a second change that simplifies the cost computation of a node, with
  quality "not sacrificed", against VPR 8's connection router. Benchmarks and hardware not seen.
- **What others say of it.** DeepRoute: the high-priority set is too narrow, so searches fail
  and backtrack often, which caps the gain; their own filter is about 10% faster again (51.31%
  against VTR 8, wire length up to 10% worse). A paper that cites FCRoute says the gain is
  against VPR 8 with its classic lookahead, not the stronger map lookahead (seen as a citing
  excerpt only).

**For us it is a bounded-greedy search, not an exact one**, and three things count against
taking it as it is. It gives up the shortest path, as a weight above 1 does, and our weighted
A* raised total expansions under negotiation (third round). Its gain comes from an FPGA's
routing graph, where a wire has many successors and the heuristic is loose; our grid has eight
neighbours and a via, and a consistent octile heuristic. And 12 of the 20 costliest searches
on video and coldfire fail, where a search that prunes and then backtracks does the pruned
work anyway.

**What it does point at, in our code (our reading of `src/router_search.cpp` at `6603df8`;
not built, not counted):** the A* loop tests a neighbour's legality (`static_ok`, `wire_ok`,
`exact_ok`, `edge_blocker`) *before* it tests whether the neighbour is already reached at no
greater cost (`ng < cx.nodes[nb].g`). The second test is a few loads; the first is the disk
loops and the exact geometry that are 86% of StickHub-rules-sealed's time. A neighbour that
fails either test is left alone, so the order does not matter to the result. The cost needs
the occupancy, which for a wide class is a disk loop of its own, but
`node_cost(nb, 0)` is a lower bound of it (`node_cost` grows with occupancy, and float
rounding is monotone), so "seen, and `gn + step * node_cost(nb, 0) + bend >= g[nb]`" rejects
only neighbours the loop would reject later, before any legality test. It does not catch all
of them: one rejected only because of the congestion on it passes the bound. That is FCRoute's saving (do not pay for
successors that cannot matter) without its pruning: same pops, same paths, same session.
Counters such as `edge_lookups` would fall, and the edge cache would hold fewer entries.

- **How much it saves is not known.** In an expanding wavefront roughly half of a node's
  neighbours were reached earlier at lower cost; that is a guess, not a count.
- **How to find out without building it:** count, per board, the legality tests whose
  neighbour then fails the cost test. That is a number of the same kind as expansions: the
  same on any machine, so the VM can give it, on all 8 demos and the synthetic rule boards.
- **Where it belongs:** item 10 (it is a saving on the exact checks of wide and
  high-clearance classes). On default-class nets the legality test is two loads and there is
  little to save.

### What we would do with this

Nothing here changes the order of work or any item's acceptance test.

1. Whoever takes item 13 reads the Moctar paper and fastroute's `stream_parallel` first.
2. The three PC experiments above, when a session next has the PC: each is an afternoon, and
   two of them need no code.
3. Count, in expansions, what a different deterministic pin order does on all 8 demos (Dion).
   Count too, for each failed search, the cells reachable from its target (Dion, above).
4. Count how many legality tests in the A* loop a cost test placed first would skip ("FCRoute,
   read further"): a counter, no change of output, and the VM can give it.

## Fifth round: five papers supplied by Lee (2026-11-21)

Lee supplied five PDFs and asked whether any of it applies. Four are distinct papers (two of
the files are the same PDF). This section is our reading of them against `main` at `d662942`.
All four were read in full, the fourth's reference list apart.

**Nothing in this round was built, run or measured on HyperRoute.** Every figure is the
source's own, on its own benchmark, which is named. A line marked "ours" is our inference and
no source's claim.

**Its verdict: none of the four gives a technique that is both new to the plan and usable under
the gates** (no new DRC violation; the same session on every machine and thread count). Two are
learned guidance for a search, one is a parallel FPGA router that does not guarantee a legal
result, and one is not usable as evidence.

### A parallel FPGA router by the sub-gradient method

Agrawal, Hoo, Ahuja and Kumar, *Parallel FPGA Router using Sub-Gradient method and Steiner
tree*, arXiv 1803.03885v2, 2018 <https://arxiv.org/abs/1803.03885>. **[read]** A follow-up to
ParaLaR (Hoo, Kumar and Ha, FPL 2015, **[not opened]**), from the group of ParaDRo (item 12,
above).

- **What it does.** Routing is written as a 0/1 linear program. The capacity of each edge is
  relaxed with a Lagrange multiplier, so that an edge costs its weight plus its multiplier.
  With the multipliers fixed every net is a Steiner-tree problem of its own, and all nets are
  routed in parallel. The multipliers are then updated and the pass is repeated, 50 times.
- **Its change to ParaLaR.** A multiplier grows only where the capacity is exceeded, by a step
  times the excess, and is otherwise left as it is. The step is `(1/k)` divided by the norm of
  the whole violation, `k` being the pass, in place of `0.01/(k+1)`.
- **Its figures** (19 MCNC circuits, a 4-core Xeon E5-1620 v3): 2.95x at 4 threads over its own
  single thread on average, 1.55x to 3.86x by circuit. At one thread 2.16x faster than VPR 7 on
  average, and slower than VPR on 6 of the 19. Channel width 22% under ParaLaR's and near VPR's
  (940 against 916 in total); wire length 20% under VPR's.
- **It does not guarantee a legal result, and says so:** its conclusion names the violated
  constraints as the open problem.

**For us.** The multiplier is our history cost: `add_history()` adds `hist_increment` to each
conflicting cell of each net in conflict after a pass, and a cell costs
`(1 + hist) * (1 + pres * occ)` (`src/router_internal.hpp`, `src/router_search.cpp`). Growing
only where there is overuse is therefore what we do. What differs is the step, which shrinks
with the pass and is scaled by the conflict left. `hist_increment` as a single knob is ruled
out in `AGENTS.md`; a schedule is not, and item 28 has one already (Zang et al., above). This
is a second one for that item to try, alone and on all 8 demos. It may well fail: the paper's
own runs still violate capacity after 50 passes, and item 28's finding is that our late passes
cost too much, not that history grows too fast.

A pass in which every net reads the same costs is item 12's snapshot batch at its limit, one
batch per pass. It does not depend on the order of execution, so it would meet the determinism
gate, and the 2.95x at 4 threads stands beside SPRoute's 4.3x at 8. Ours: a channel there holds
30 to 80 tracks and a grid cell here holds one, so nets that read the same costs will choose
the same cell far more often. That is SPRoute's livelock, and it is why item 12 keeps batches.

### Unet-Astar: a network that proposes the region to search

Yin, Jin, Chen, Gong, Mao and Lu, *Unet-Astar: A Deep Learning-Based Fast Routing Algorithm
for Unified PCB Routing*, IEEE Access 11, 2023 <https://doi.org/10.1109/ACCESS.2023.3323589>.
**[read]** Code: <https://github.com/Firesuiry/Unet-Astar-For-PCB-Routing> **[repository page
only]**.

- **What it does.** Before a connection is searched, a U-Net (nine levels and three dense
  layers) takes the board as an image, a channel of obstacles per layer and one for the two
  ends, and gives each cell a value `r` between 0 and 1: the "recommended region". A* then
  orders by `f = g + h - 800 * r`. The shortest 30% of the connections do not use the network.
- **What the network is trained on.** A generator makes random boards. Each is routed with A*,
  one route is taken out, and a Lee search from both ends marks every cell for which the
  distance from the start plus the distance to the end is within the shortest length plus 10%
  of the straight-line distance. The network learns that set.
- **Its figures** (200 generated two-layer boards, every pad through-hole; Python; an i7-7700K
  with an RTX 2080 Ti): mean runtime 302 down to 78, wire length 0.2% less, vias 22% fewer,
  every connection routed by both. The baseline is the authors' Python A* after Lin et al.,
  DAC 2021 (items 11 and 15, above). With the bias at 0 the network costs 1.7%.
- **Its own stated flaw:** where the region is predicted wrongly the route gains needless bends.

**For us.**
- **The set it learns is the one an exact cost-to-goal defines, and item 9 aims at the same
  knowledge from below** (ours). With the true cost-to-goal as its heuristic an A* search stays
  inside "distance from the start plus distance to the goal within a margin of the best"
  unaided. Item 9 does not compute that set: its backward pass is on the coarse grid, with
  layers projected, and gives a bound with slack that never overestimates. So it is related,
  not equivalent, and how much of a perfect region's saving it captures is for item 9 to
  measure (its **Done when** is 30% fewer expansions on coldfire and video). What it has that a
  network has not is that it is exact where it speaks, runs on the processor, and is the same
  on every machine.
- `f = g + h - 800 * r` does not overestimate: with `r` between 0 and 1 it is never above `h`,
  so where `h` is admissible it is too. It is therefore not a weight above 1, and what a weight
  above 1 did to us (third round) is no evidence about it. Its faults are others (ours, by
  reading). It is not consistent: the term can change by up to 800 between two neighbouring
  cells at the region's edge. Our search takes a cheaper path to a cell it has already expanded
  (`src/router_search.cpp`), so it would keep the cheapest path and pay in cells expanded more
  than once; a search that closes a cell for good would lose the cheapest path. And the estimate
  at the goal is below zero unless `r` is made 0 there. The paper's boards are sparse and are
  routed once in a fixed order; nothing in it bears on a congested endgame.
- A network in floating point on a graphics card does not give the same session on every
  machine. That alone fails a gate.
- A form without a network is in the router (`src/router_search.cpp`, `docs/ARCHITECTURE.md`):
  a grid of 250,000 cells per layer or more also gets a coarse grid. On such a grid a
  connection whose search window exceeds 250,000 cells tries a coarse corridor first and its
  window only if that fails; a smaller window is searched first and a corridor is tried after
  it fails. Last comes the wide fallback (`fallback_window()`), which is the whole grid
  during negotiation and, once sharing is no longer allowed (the endgame, the second chance
  and repair), a window bounded by the connection's span.
- Its 4x is over a Python A* with a plain distance heuristic and no corridor. It is no
  evidence about this router.
- Leaving the short connections out agrees with Dion (fourth round): most connections are
  simple, and guidance pays only on the long ones. The paper's own evidence for it is
  confounded, since the network was never trained on the short ones.
- **The generator is an idea for item 31**, which has no source of boards well above 1,458
  connections: boards of any size from a width, a height, a layer count, a pin density and an
  obstacle density. The repository's page shows no licence, so its code is not to be copied
  into this one, and its boards have through-hole pads only. A generator of our own would sit
  beside `tools/rule_corpus.py`, and its boards would be synthetic and a series of their own.

### DeepRoute, now read in full

Liu and Xiong, *DeepRoute: A Fast FPGA Routing Algorithm Using Graph Embedding for Node
Filtering*, Electronics 14(23), 4572, 2025 <https://www.mdpi.com/2079-9292/14/23/4572>.
**[read]** The fourth round had an excerpt of it, for what it says of FCRoute.

- **What it does.** An FPGA's routing-resource graph is fixed by the architecture. Once per
  architecture, random walks (15 nodes long, 10 from each node, altered to run from a source to
  a sink) train a skip-gram model that gives each node a vector of 5 numbers. In the search,
  before a node's children go on the heap, each gets a cheap score, its occupancy, present
  factor and history divided by one plus the cosine of its vector with the sink's. The best 65%
  are kept and only those are costed and checked in full. Nothing is filtered within distance 2
  of the sink, nor on connections whose timing criticality is over 0.95.
- **Its figures** (20 VTR benchmarks against VTR 8, an Intel Core i7): routing time 51.31% less,
  54.25% on circuits over 10,000 primitives; wire length 9.17% more; critical-path delay 0.31%
  more. On a second architecture 48.56% less time and 8.76% more wire. Keeping fewer than 65%
  takes the wire length past 10%.
- **Its figures for FCRoute**, which add to "FCRoute, read further" above: against VTR 8,
  routing time 41.53% less, wire length 0.16% more and delay 0.17% less, and 41.09% less time on
  the large circuits. These are FCRoute's results without its second change, as DeepRoute's table gives them
  (FCRoute's abstract says 38%; the two were not reconciled). DeepRoute itself
  says that change was aimed at the classic lookahead, which VTR 8's map lookahead has
  replaced; the fourth round had that only from a citing excerpt.

**For us it does not apply.** There is no fixed graph to embed: our grid is made for each board
from its outline, layers and rules, so the walks and the training would run on every board, over
millions of cells (ours). On a uniform grid there is also little for an embedding to learn that
the octile distance does not hold (ours); an FPGA's wires are of unequal length and its switches
sparse. And it is a lossy filter, like FCRoute's: it pays 9% in wire, and on a board extra
track takes cells that other nets need.

Its shape, a cheap test before the dear one, is that of the count in "FCRoute, read further"
(a cost test before the legality tests), which loses nothing where DeepRoute's filter does.

### Looked at and not usable

Chaudhry and Khanna, *Optimization of PCB Layout using AI in High-Speed Circuits*, Famous
Journal of Computer Science and Technology 2(7), 2025. **[read: the text; the reference list
skimmed]** It describes, in general terms, a reinforcement-learning agent with a graph network
that improves signal integrity on DDR4 and PCIe boards (eye height 23.5% better; a designer's
layout cycle of 15.5 hours down to 9.2). It gives no network, no data set and no experiment
that could be repeated; the five works its text cites are not in its reference list, whose
roughly 290 entries are almost all on other subjects. It is about signal integrity, not routing speed, and
no plan item has signal integrity as an objective. It is given no weight here.

### What we would do with this

Nothing here changes the order of work or any item's acceptance test.

1. Item 28: a history step that shrinks with the pass and is scaled by the conflict left, as
   one more candidate, run alone like the others.
2. Item 31 (if it is taken up): a board generator of our own for sizes above the demos'.
3. Item 9, optional and before it is built (ours): on a sample of searches, the share of the
   expansions that fall outside the set "distance from the start plus distance to the goal
   within 10% of the best". That share bounds one thing only: what confining the search to
   that band could save. It is not a ceiling for guidance in general, since a better heuristic
   also cuts expansions inside the band. It needs two whole Dijkstra passes for each sampled
   search, so it is a study, not a counter to leave in. Item 9's **Done when** does not depend
   on it.

## Placement and board thermals: a first look (2026-11-23)

Lee asked on 2026-11-23 for automatic placement that takes thermals and signal integrity into
account, and whether the finite element method can be used (the plan's section 1,
"2026-11-23", and items 42 to 49). This is what one web search found that day. **It is not a
survey: four sources, each seen by its abstract, its slides' opening or its project page, and
none read in full. Nothing here was built, run or measured on HyperRoute.** Every figure is the
source's own, on its own boards. Items 46 and 48 open by reading these properly.

- **Cypress: analytical PCB placement on a GPU** (Zhang, Agnesina, Shbat, Leader, Zhang and
  Ren, ISPD 2025; <https://www.csl.cornell.edu/~zhiruz/pdfs/cypress-ispd2025.pdf>,
  **[abstract]**; slides, <https://ispd.cc/ispd2026/slides/2025/protected/3_1_slides.pdf>,
  **[abstract]**; code, <https://github.com/NVlabs/Cypress>, **[read: the repository's front
  page]**). Built on DREAMPlace, a placer for chips. Its slides show gradients for wirelength,
  density and net crossings, a step for position and one for orientation, then legalisation,
  with the result handed to a router. Its authors report routed track lengths 1 to 19.7 times
  shorter and run times up to 492.3 times faster, against existing tools that the lines seen
  do not name, and placement of about 10,000 components in minutes; they also publish a
  benchmark suite taken from real designs. **For us:** it is the nearest published work to
  item 46 and the reason an analytical method is proposed there. No thermal term was seen in what was read. The repository's page
  showed Apache-2.0 on 2026-11-23, and a mirror of it showed BSD-3-Clause; the licence file
  itself was not read, the input format is not described on the page, and the benchmark's
  boards were not opened. It runs on a GPU; ours is CPU first (`AGENTS.md`).
- **Thermal placement by superposition** (a paper in IEEE Transactions on Components and
  Packaging Technologies, seen as a university's record of it:
  <https://researchwith.stevens.edu/en/publications/multidisciplinary-placement-optimization-of-heat-generating-elect-4/>,
  **[abstract]**; its authors, year and title were not taken down, and are to be when it is
  read). It places heat-generating components on a board under forced convection with a
  genetic algorithm, optimising junction temperature, wiring density and the length of
  high-frequency lines together, and predicts temperatures by neural networks and a
  superposition method much faster than a numerical solver. **For us:** the same pattern as
  item 48's kernel, in a different cooling regime and with a different optimiser.
- **A patent that sums precomputed thermal responses** (US 6,389,582, "Thermal driven
  placement"; <https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/6389582>,
  **[abstract]**). A part's junction temperature is its own plus the contributions of its
  neighbours, read from thermal response data computed beforehand, so that a placement can be
  tested against its limits quickly. **For us:** the same pattern again. It is a patent: whether
  it is in force, and what it claims, were not looked at, and would have to be before item 48
  is built in a way that resembles it.
- **A surrogate in place of the thermal simulator, for chiplets** (Zhang, Liang, Xu and Chen,
  "Fast Thermal-Aware Chiplet Placement Assisted by Surrogate";
  <https://arxiv.org/abs/2504.03808>, **[abstract]**). Simulated annealing over the placement
  of chiplets in a 2.5D package, with a radial-basis-function network predicting the peak
  temperature in place of a simulator. **For us:** a different field (a package, not a board),
  and a learned surrogate where item 48 proposes an exact superposition that the solver
  corrects.

**Not searched for:** the finite element method on boards specifically (which open solvers
exist, and what the commercial tools do); current-carrying capacity of traces and the
standards for it (item 17 names two and read neither); how the character of a board or a
region is inferred (item 47 is our proposal with no source behind it); validating a board's
thermal model without hardware; and placement in the open routers and tools other than what
pull request #83's page says of KiCad Routing Tools.

**What this changes:** nothing in the order of work. It is the reason items 46 and 48 are
written the way they are, and each begins by reading its sources in full.

### Functional-block floorplanning (2026-11-28)

Follow-up research triggered by Lee sharing Ryo Yashiro's (`@yashiro_ld`) EasyNMR rev8 post.
**Nothing here was built, placed or timed;** KRT's floorplan docs and our own corpus metadata
were read directly, while the two papers below were seen by summary/abstract only.

- **Yashiro (`@yashiro_ld`), EasyNMR rev8** (2026-11-28,
  <https://x.com/yashiro_ld/status/2126584187654443507>, **[read: post text and attached 222-footprint diagram]**).
  Organizes a 4-layer mixed-signal/RF board into 16 numbered functional blocks across three
  domains (Power & Control, RX, Clock & TX) drawn as soft organic regions over footprint
  outlines (marking back-side hatched parts, DNP outlines and mounting holes), captioned as
  placement guidelines rather than rigid boxes (block 16 spans two adjacent pockets). Shows
  that real mixed-signal placement needs signal-flow adjacency, domain isolation (e.g.
  separate ESP32 and analog LDOs, RX LNA/mixer away from PA drive), and a fast visual review
  artifact rather than flat wirelength alone.
- **KiCad Routing Tools `floorplan-intent` and `design-brief`** (`drandyhaas/KiCadRoutingTools`,
  `docs/floorplan-intent.md` and `docs/design-brief.md`, **[read: schema, keys, rules and brief compiler tables, 2026-11-28]**).
  Declares `blocks[]` (`refs` globs or `group: "sheet:..."`, `zone`, `side`, `exclusive`,
  `fence_mm`), `keep_away[]`, `proximity[]`, `links[]`, `edge_connectors[]` and `fixed_poses[]`
  in one strict JSON schema (rejecting unknown keys) that both drives `place_simple.py --intent`
  and grades the result with `check_floorplan.py` plus pre-placement feasibility checks
  (`plan_zone_overfull`, `plan_zone_exclusive_unsatisfiable`). Explicitly warns against
  self-emitting intent from a board being repaired or evaluated.
- **HiePlace** (Li, Zhuang, Liu, Sheng, Yu and Ho, *IEEE TCAD* 2026, **[summary/abstract only]**)
  and **Automatic Placement of PCB Functional Modules Based on Regional Division** (Chen, Chen
  and Xu, *ICCCAS* 2024, **[summary/abstract only]**). Both introduce hierarchical/regional
  module placement stages ahead of detailed PCB placement to handle irregular shapes and
  board-level constraints that flat VLSI-style placers miss.
- **Native KiCad grouping metadata check on `bench/corpus/krt` (measured 2026-11-28):** across
  all 21 `.kicad_pcb` boards in `bench/corpus/krt`, 0 contain KiCad `(group ...)` entries and
  10 contain multi-level sheet paths: 4 with multiple named sub-sheets (`glasgow_revC`,
  `rp2350_fpga_eensy_prePlane`, `haasoscope_pro_max_test`, `flat_hierarchy`), 4 `fb_t2q_*`
  variants with a single sub-sheet (`DDR3 16x1`), and 2 with multi-level UUID paths but no
  sheet names (`orangecrab_ext_pll`, `ulx3s`). Native hierarchy is therefore a useful seed
  (item 42) but cannot replace explicit floorplan input (item 46) or automatic clustering
  (item 47).

**What this changes:** nothing in the order of work (decision 40 keeps placement queued).
Folded into items 42, 46, 47 and 61 on 2026-11-28.

## A commercial router read as a source: TopoR (2026-11-23)

[TOPOR_COMPARISON.md](TOPOR_COMPARISON.md) records how Eremex's TopoR works, from its
developers' articles (Polubasov 2010 on the routing stage; Popov and Popov 2012 on the
geometry, read in full) and its manual. It was not run, and nothing in it is measured on this
router. What bears on the plan's items, each a hypothesis with its cost and why it might fail
on that page:

- **Items 11, 15 and 38:** a shortest path per net over a triangulation with the fewest
  crossings, and no layers or geometry, as a routability estimate in seconds.
- **Items 28, 14 and 16:** re-assigning the layers of a whole routed board without moving a
  path, to leave a stall. Exact for two layers; it cannot raise the via count.
- **Item 16:** four tests for a wire wrapped round another net's object (a "clinch"), and a
  test on pairs of neighbouring vias that removed 5 to 10% of vias on the developers' boards.
- **Item 16 and decision 4:** keep only the convex hull of results over length and vias, and
  show the via price at which each is best, in place of one default.
- **Items 15 and 29:** two sources find that fan-outs placed before routing raise vias and
  area except at ball arrays and power pins.
- **Any-angle output** (left out on purpose in the plan's section 5): the funnel method over
  circles of radius "pad plus the wires in between" turns a routed topology into the shortest
  legal any-angle geometry.

TopoR varies its cost weights, breaks ties at random and rations one pass by the clock: none of
that fits the rule that the same input gives the same session.

## TraceMaker, read as a source (2026-11-29)

[TraceMaker](https://github.com/DingoOz/TraceMaker) (GPL-3.0, C++20) is the open router closest to
this one in kind: a lattice A* with negotiated rip-up that reads and writes `.kicad_pcb`. Since
2026-11-29 the benchmark runs it ([OTHER_ROUTERS.md](OTHER_ROUTERS.md)). Its licence is not ours:
what follows are ideas to test, written here from scratch if built.

**[read: upstream `main` at `42304ec3`, PR #95 and #99, `src/route/router.cpp`,
`docs/06-failure-learning.md`, `docs/20-complete-routing.md`; the commit titles of a fork's
branch, `kaushikray2/TraceMaker` `tm-phase4-cpu`, not its code]**

- **A protected net is an obstacle during the search, not a reason to reject its result after.**
  Before PR #99 (merged 2026-11-29), TraceMaker refused in `commit()` a path that would rip a
  `--first-nets`, bus, bundle or transaction net, after A* had already spent its expansions
  crossing it. PR #99's `ScopedUnrippable` marks those nets' copper as hard during the search.
  Its synthetic case: a protected net `FIRST` on one layer, a rippable `WALL` on the other, and
  two crossing signals: 2 of 4 routed before, 4 of 4 after, with fewer expansions. HyperRoute's
  default repair also checks for locked-net conflicts after the search. Its optional
  `--repair-bar-locked` check bars locked copper during the search. In the
  [29-board test](../bench/sweeps/2026-11-29_repair-bar-locked/README.md), it routed 6,227
  connections against 6,229 by default. Keep the default; test the idea separately for
  items 14 and 53, where nets outside the repair region stay fixed.
- **Skip connections whose cause is structural before spending repair on them.** TraceMaker
  classifies each open connection (`bench/failure_causes.py`: `no_path_bare`, a path that does
  not exist even on the bare board; `pin_cannot_escape`, a pin walled in by fixed copper) and,
  in the fork's branch, orders its rip-up chains by cause and skips those classes. HyperRoute's
  `--explain-unrouted` already separates "no blocker" from "blocked". For items 14 and 53: a
  connection with no path on the bare board should not enter repair at all.
- **A pair is lifted whole or not at all** (fork's branch: "rip-limited lifts keep diff pairs
  whole"). A partial rip-up that takes one leg of a pair and leaves the other strands copper
  and splits the pair. For item 57, as a rule on its first repair.
- **Count pins that a repair walls in, not only connections it opens** (fork's branch: DR-22,
  `--finish-guard-walls`, opt-in there). A repair step can close one connection and leave
  other open pins with no way out. For items 14, 15 and 53, as a figure to report beside the
  routed count before it is used to accept or refuse anything.
- **Allocate the search state by pages on large boards** (fork's branch: `--paged-nodes`, a
  paged `NodeStore` with memory counted by touched blocks). For item 31, if the per-thread node
  arrays of `Ctx` limit memory on boards larger than today's.
- **Move tracks together when one at a time stalls** (`docs/20-complete-routing.md` §2.3, a
  Python prototype). On one board's final hand-over, linear programs with a trust region left 7
  conflicting pairs (2 with a wider box) where TraceMaker's one-at-a-time projection left 71: a
  ladder of parallel tracks has to shift together. For item 16, and only if HyperRoute's clean-up
  meets the same ladders.

## FTLC and the time to build HyperRoute (27 December 2026)

Rysana's Faster Than Light Compiler 0.4.28 builds C and C++ sources together.
[Source and benchmark checks](research/ftlc-2026-12-27/NOTES.md) found evidence of
faster clean builds on other projects. The evidence gives no estimate for routing.
FTLC cannot link our normal Windows libraries. It omits `_WIN32` and accepts
`-ffp-contract=off` without setting a contraction mode. Keep the current compilers.
Limit any trial to an isolated CPU test on x86-64 Linux. Check the time from an edit
to a passed test separately from route time. Item 32 covers earlier build experiments.
FTLC supplies no new PCB algorithm.

## A board as a field model, 27 December 2026

[KiCad EM FDTD](https://github.com/zrecore/kicad-em-fdtd/tree/816bc17520fc51a3d7d121d260cff816f0a971a9)
is a useful source for three checks. See the [source review](research/kicad-em-fdtd-2026-12-27/NOTES.md)
for the files, reported results and limits. These leads apply to items 537 to 546.

1. **Check the conductor graph twice.** Compare connected copper on the board and on the
   graded grid. A missed neck splits one conductor. A shared node can close a gap. Check
   the return and the active strips of a port as well as the signal. Inspect a feed against
   the antenna maker's reference layout before a field solve.
2. **Change the mesh before accepting a ranking.** The authors report a closed cavity within
   0.17% of theory. On a board antenna the resonance had 0.73% scatter from grid placement
   alone. Pair the layouts on identical grids. Vary spacing, origin, boundary distance and
   decay time separately. Two open lines of different lengths give a useful check on delay
   because the common end correction cancels. Check the cable and calibration plane before
   comparing a prediction with an instrument.
3. **Account for power.** The source drives one port and extracts S11. Its multiport note
   is a proposal. Measure incident and reflected waves at each terminal before deriving
   coupling. Check the integrated far field against the flux through a closed surface.
   A deep reflection minimum can also result from loss. Keep the EMC risk report separate.

The CPU and Vulkan implementations suggest a performance experiment. Compare separate absorber
passes with the same terms in the field updates. Include setup, capture and readback. A fast
kernel on one grid gives no speed result for this router.

## KouRoute, read as a source (2026-12-27)

The [source review](research/kouroute-2026-12-27/NOTES.md) covers the C99 router and placer at
[`10170372f1c07a463fe13bb1a7ac945bcac44322`](https://github.com/kouhei1970/KouRoute/tree/10170372f1c07a463fe13bb1a7ac945bcac44322).
A* and negotiated congestion already run here. These differences give us tests for [the plan](PLAN.md#4-the-items).

- **External check and repair (547, 548).** KiCad can identify the new via or track that caused an
  error after refill. Try removing just that object and its loose ends on a copy. Route the broken
  branch again. Keep a full record of the first failure. Never remove an existing error from the count
  to offset a new one.
- **Via history (549).** KouRoute averages history across the routing layers and sums the occupancy
  maxima for those layers. Test the two terms separately over the actual span of a via. Keep the
  current hard clearance check. A blind via must ignore congestion beyond its span.
- **Placement (550 to 552).** Keep mirrored parts together. Charge pad and via demand against local
  copper capacity. Use a short route to rank placements. In KouRoute the trial uses a coarse grid
  and substitutes board outlines for fills. Check the rank against full routes with real fills,
  including the original placement. A short wire can block the last exit from an IC.
- **Conflict locations (553).** The author illustrates the passes with maps. The router saves
  conflicts when it writes a best route. Keep a bounded sequence of locations for offline review
  here. The pass totals of item 28 cannot distinguish a moving conflict from a persistent one.

The [published comparison](https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/README.en.md#compared-with-other-tools)
used one layout that the author had improved with KouRoute. Its results do not establish an advantage
on our boards. Test dense power stages and large multilayer boards as well as the demos.

## Ceramic capacitors under load (27 December 2026)

The [model at 810f289a](https://github.com/neurois3/capacitor-mlcc-verilog-a-models/tree/810f289a52cc2905bd07c34743c2011da3937855)
calculates current from the change in charge. The [source checks](research/mlcc-veriloga-2026-12-27/NOTES.md)
show why this matters. At 9.5 V in the example, the slope of charge is 0.525 microfarad.
Charge divided by voltage gives 0.796 microfarad. Only the slope gives the local AC capacitance.
The three package models have no measured error limits for individual parts.

- **554.** Integrate a qualified differential capacitance curve in the CPU solver.
  Compare the rail minimum with a separate load step calculation. Keep the existing DC check in 342.
- **555.** Use measured complex impedance at the terminals for the AC sweeps in 343 and 407.
  Check the measurement planes before adding the board connections.
- **556.** Use the current and loss of each part at each frequency to calculate its heat input.
  Keep the DC rating, ripple loss and temperature limits separate.

Use local data with permission. The [Parallel report](research/mlcc-veriloga-2026-12-27/REPORT.md)
is a research record. The example plots do not establish accuracy on a board.

## Not recommended now

End-to-end learned routers (world-model reinforcement learning around Freerouting, diffusion
global routers, language-model routing). By their own reports they trail rule-based routers on
large boards, and none targets speed.

Learned guidance for the search (Unet-Astar's predicted region, DeepRoute's embeddings; fifth
round). Each speeds up a search that has a plain distance heuristic and no corridor, by telling
it where the obstacles are. Items 9 and 11 aim to give the search that knowledge as bounds and
capacities that are exact where they speak, on the processor, with the same session everywhere;
whether that is enough is theirs to measure. If the search still floods once item 9 is measured, the question
belongs to item 19, under the conditions set for a coarse field in "Physical analogies".

Simulating a discharge (streamer physics, dielectric breakdown growth) and the Lightning Search
Algorithm, a population metaheuristic that shares only the name. See "Physical analogies".

## Not covered

- Post-route optimisation (item 16) and pours (item 17) have only the two open routers of the
  second round as sources; no paper was searched for.
- Of the other routers' source, only part of pcb-routing's was read (listed in its entry);
  AutoRoute and fastroute are known from their READMEs.
- Thesis repositories were reached only through general search.
- Two conflict-based-search papers and one dissertation could not be opened.
- The fourth round's generated reports could not recover measurements for most of the 1960s to
  1990s routers they were asked about, nor for memory-layout and Windows-specific tuning; its
  section lists them.

## Backplane research (2026-12-27)

**[read: `BackplaneWorks/Backplane` at `0abb90ee52` (`v0.17.3`), `BackplaneWorks/Backplane_KiCad` `v10.99.0-bp.17.3`, `BackplaneWorks/kicad-blood` `6f6ee3b456`, PR #2830, PR #2837, and Parallel CLI `ultra` run `trun_a9856c0370424028ba6dd5ab944da752`]**

See [research/backplane-2026-12-27/NOTES.md](research/backplane-2026-12-27/NOTES.md) for full primary-source verification, licenses, and gap analysis. All upstream numbers below are self-reported by the project and were not reproduced here.

- **Exact integer-nanometre Gerber-to-netlist isomorphism (`formal/gerber_iso/`, `gerber/iso_verify.rs`, item 506).** Models copper shapes on the integer nanometre lattice with exact dark/clear polarity folding, half-plane-clipped strokes (`Prim.clip`), local component net-tie scope, spanning-forest point witnesses, and Farkas half-plane separation certificates. Eliminates the sampling blind spot of fixed-pitch raster comparison.
- **Exact integer interval-arithmetic layout and tolerance bounds (`formal/lean-eda/`, `kicad/formal/*.rs`, item 507).** Encloses all component, etch-width, delay, thermal, and mechanical stack-up tolerance corners in integer intervals `[lo, hi]`, and certifies PDN copper ampacity with max-flow/min-cut certificates.
- **Two-sided placement relation groups, placement UNSAT certificates, and covered-run legalization pruning (`bp-placement`, PR #2830, items 509 and 510).** Solves `same_side_as`, `opposite_side_of`, and `under_ic` face constraints as two-colored flip groups, emits deletion-minimal placement UNSAT certificates, and prunes obstacle-covered runs of candidate contact sites (self-reported 9x speedup at 300 generated parts with identical output).
- **Nearest-target-pad A* heuristic (`kroute.rs`, PR #2837).** Replaces net bounding-box distance with a per-search nearest-target-pad distance map. HyperRoute already computes multi-target exact and fine-backward bounds in `src/heuristic.hpp` (items 9, 207, 372).
- **Portable CPU/GPU 3D FDTD discontinuity extraction (`Backplane_KiCad` `bp.17.3`, `kicad-blood/pkg/kicad_opencl/fdtd_kernels.h`, item 515).** Runs full-wave 3D FDTD on CPU or OpenCL GPU for local PCB discontinuities, separate from quasi-static PEX (item 403) and SPICE acceleration (item 405).

## Backplane follow-up (2026-12-29)

The [source review](research/backplane-2026-12-29/NOTES.md) separates Backplane `6db0f2fb6b` from the Blood revision in the desktop build.
The [Blood release notes](https://github.com/BackplaneWorks/kicad-blood/releases/tag/backplane-kicad-v10.99.0-bp.18.2)
warn that a successful export can omit a sheet. Check the full set of sheet instances before a board update.

- [PR #3295](https://github.com/BackplaneWorks/Backplane/pull/3295) checks paths around a net tie and reads drill attributes for each tool.
  The proof covers the graph. The parser still needs an independent check.
  The item 506 tests confirm that HyperRoute rejects an extra bridge. A separate local test found a false certificate for a non-plated tool (595).
- A pad group center can reveal an offset in a position file. Only the specified pickup area can establish safe nozzle contact (596).
- [PR #3281](https://github.com/BackplaneWorks/Backplane/pull/3281) links the system schematic and the assembly view.
  Check the physical fit of both connector halves as well as the wire map (merged into item 614).
- The [Blood comparison](https://github.com/BackplaneWorks/kicad-blood/blob/cddb648fec478bd137f0f3a4453f9aafdf4b298b/PARITY_MATRIX.md)
  reports agreement on 4,426 edits. The separate comparison with KiCad has report limits.
  Compare all local clearance results with a full CPU check after each edit (597).

## KiRi and local Git history (2026-12-27)

[KiRi at `21ff94c`](https://github.com/leoheck/kiri/tree/21ff94c454d60d24b8a7561aafe64975eb57c8bb) lets a reviewer select two Git commits and compare their SVG images in one view.
The [source checks and tests](research/kiri-2026-12-27/NOTES.md) show why the sheet instance matters.
KiCad 10.0.9 wrote four separate plots for four uses of one child file. A file name alone cannot identify the plot.

HyperRoute already compares two boards. In a three-board test, a change of track width and its reversal each changed one net.
The two end boards had no difference. **Item 557** checks each step on one Git path and shows gaps in the evidence.
Use the existing comparison and review tools. Keep the software independent of KiRi and its plotting tools.
