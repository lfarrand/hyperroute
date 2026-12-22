# Supporting Curved / Any-Angle Traces in a High-Performance KiCad Router

**New requirement:** The router should support curved traces, not limited to straight, 45°, or 90° (octilinear) routing.

This document analyzes what “curved” means in practice, existing support (with deeper coverage of Freerouting, Topola, and 3D LineExplore), algorithmic approaches, GPU implications, KiCad integration, and concrete recommendations for the project skeleton.

## 1. What “Curved Traces” Means

There are several levels of freedom:

| Level | Description | Examples | KiCad Support |
|-------|-------------|----------|---------------|
| **Octilinear** | H/V + 45° | Most autorouters (fastroute default, TraceMaker, KiCadRoutingTools) | Excellent |
| **Any-angle (polygonal)** | Straight segments at arbitrary angles | Freerouting any-angle mode, many commercial tools | Good (free-angle + segments) |
| **Arc-based** | Circular arcs + straight segments | KiCad fillets, microwave tools, RF layouts | Good in KiCad 8–10 (arcs as track segments) |
| **True freeform / spline** | Bezier, clothoid, continuous curvature | Artistic / flexible PCBs, some RF | Limited / emerging (graphical + conversion) |

For a high-performance autorouter targeting complex 20-layer boards, **any-angle polygonal** is the practical first target. True continuous curves (arcs/splines) can be a post-processing or specialized mode. Hybrid strategies (lattice guidance + continuous refinement) are the highest-ROI path for performance.

## 2. Existing Support in Open-Source Routers

### Freerouting / fastroute
- Shape-based, gridless. Modes: 90° (axis-aligned rectangles), 45° (octagons), **any-angle** (general convex polygons).
- Free-space expansion rooms generated from Minkowski-inflated obstacles. A* over rooms/doors.
- Any-angle keeps the straight step between entry points; later chamfer and pull-tight.
- Not native arcs, but unrestricted angles. Excellent, production-proven baseline for any-angle polygonal work.
- Documentation: freerouting.org on angle modes and shape-based rooms. Architecture is modular (expansion, maze, geometry.planar).

### Topola (Rust, topological/rubberband, WIP)
- Topological (rubberband) router: not grid-constrained. Aims for denser layouts, lower EMI.
- Navmesh via Delaunay triangulation (or Voronoi alternative) of free space → Theta* pathfinding → Tracer draws width-aware rubberband band.
- Exact geometry kernel **Cyrk** (WIP, MIT): quadratic arithmetic for line + circle/arc intersections and boolean ops on lineocircular polygons. Critical for robust arc handling.
- Specctra DSN/SES support. Modular crates (planar-incr-embed, specctra-core).
- Currently more unilayer-focused; multilayer/via is earlier stage (separate autoplacer grant for vias). Strong inspiration for Rust skeleton geometry and freeform modes.
- Ideal reference for true any-angle / arc-capable topological routing, though less mature on large-board congestion negotiation than Freerouting or PathFinder-style systems.

### 3D LineExplore (2026 Scientific Reports paper)
- Gridless continuous-space geometric method for multi-layer PCBs.
- Radar-inspired scanning to generate exploration points from obstacle vertices (with cross-layer projections).
- Heuristic path optimization (A*-like with inter-layer costs) on the implicit graph of explorable points.
- Post-processing: multi-pin repair + wire-shape optimization to 135° via parallelograms.
- Claims: >98% success on PCBBenchmarks, shorter wires (~15% vs ELECTRA), faster than Freerouting/DeepPCB/Optimized-3D-A* in many cases (one-pass heuristic).
- Produces polylines (arbitrary then constrained angles), not native arcs. Strong evidence that continuous geometric exploration can beat grid methods on multi-layer boards.

### Others
- **OrthoRoute**: Strict Manhattan lattice. Not suitable without major redesign.
- **TraceMaker / KiCadRoutingTools**: Primarily octilinear lattices/grids. Extendable with post-smoothing.
- **Interactive KiCad**: Free-angle mode + Fillet Tracks + Round Tracks plugin. Arcs are first-class track segments (PCB_TRACK arc type) in recent versions. DRC and connectivity improved in v9/v10.

## 3. Algorithmic Approaches for Any-Angle / Curved Routing

### Any-Angle Pathfinding (Polygonal)
- **Theta\* / Lazy Theta\***: A* with line-of-sight checks to parent, producing any-angle paths on grids or navmeshes (used by Topola).
- **Anya**: Optimal any-angle on grids by searching intervals (very fast in practice).
- **Visibility graphs / sparse visibility**: Precompute or on-the-fly connections around obstacles.
- **Shape-based / line-expansion** (Freerouting style): Expand free-space convex rooms; any-angle is a natural mode.
- **3D LineExplore style**: Radar scanning + continuous exploration points + heuristic search (strong multi-layer results).
- **Topological / rubberband** (Topola): Navmesh + taut band drawing with exact clearance.

### True Curves
- Post-process any-angle or octilinear polylines into arcs (Chaikin smoothing, fillet with min radius, clothoid fitting).
- Continuous optimization (quasi-Newton on control points) with DRC constraints — computationally heavy.
- Hybrid: global any-angle or lattice search + local curve optimization for length matching / impedance / aesthetics / flex.
- Exact lineocircular geometry (Cyrk-style) for robust arc intersections and boolean operations.

### PathFinder / Negotiation Adaptation
- Grid-based PathFinder (OrthoRoute) is hard to generalize to continuous space.
- Hybrid is practical: coarse grid or region graph (or navmesh) for negotiation and congestion, fine continuous/any-angle refinement for final geometry.
- Cost fields (TraceMaker style) computed on a fine grid remain excellent heuristics for continuous search.

## 4. GPU Acceleration Implications

Pure grid kernels (Delta-Stepping on lattice, GAMER sweeps) work best with discrete directions.

**Practical strategies for curved/any-angle:**
1. **Grid for heuristics / cost-to-go fields** (Metal/HIP) + continuous or any-angle detailed search on CPU or hybrid. Highest immediate value.
2. **Fine discretization**: Treat any-angle as high-resolution multi-direction grid (more memory, but GPU-friendly).
3. **Post-processing GPU**: Generate polygonal routes, then GPU-accelerated smoothing / arc fitting / length matching / collision checks.
4. **Continuous kernels** (harder, research): Distance transforms, free-space fields, or level-set style methods; higher risk for first version.
5. **Hybrid PathFinder**: Discrete lattice or region graph on GPU for congestion negotiation, continuous embedding / arc post-process on CPU.

**Recommendation:** Keep GPU focused on cost fields, multi-source distance, and PathFinder-style wavefronts (as in current GPU_Kernel_Ideas.md and Delta_Stepping notes). Detailed any-angle extraction and arc fitting can start on CPU and move selected parts later. Delta-Stepping remains highly useful for the discrete guidance layer even when final geometry is any-angle or arc-based.

## 5. KiCad Integration Considerations

- `.kicad_pcb` supports arc track segments natively (PCB_TRACK with arc type; improved in v8–10).
- Free-angle segments are standard.
- IPC API and direct S-expression file I/O can emit both segments and arcs.
- DRC: Clearance and length rules apply to arcs; impedance calculation may need arc-aware models (or approximate with segments).
- Diff pairs and length matching: More complex with curves (different radii for pairs, meander style changes). Still largely manual in KiCad today; opportunity for the optimizer.
- Specctra SES can carry free-angle results; arcs may need conversion or direct file write for full fidelity.

For an external tool: Output any-angle segments first; optionally convert high-curvature corners to arcs (with min-radius constraints) before writing the file. Round-trip validation via `kicad-cli` DRC is essential.

## 6. Recommendations for the Project

### Architecture Updates
- Make the search engine **angle-mode / geometry-mode pluggable**:
  - Octilinear (fast baseline, GPU-friendly lattice)
  - Any-angle polygonal (shape-based rooms, Theta*/Anya, or LineExplore-style exploration)
  - Optional topological/rubberband mode (Topola-inspired, for freeform quality)
  - Optional arc post-process (fillets, smoothing, min-radius)
- Geometry model (`kr-model`) should support general polygons and arcs from the start (even if early versions only emit segments). Consider exact or fixed-point arithmetic for robustness.
- Cost and clearance checks must be continuous-geometry aware (or hybrid discrete + exact checks). Exact intersection tests needed for arcs (line-arc, arc-arc); consider robust geometry (inspired by Cyrk, or geo-rust / fixed-point).
- Optimizer crate (`kr-optimizer`) owns pull-tight, chamfer, arc insertion, length matching, and diff-pair skew correction (concentric arcs, min-radius-aware meanders).
- Diff-pair / length matching on curves is a first-class requirement: GPU cost fields can incorporate length targets; post-process handles geometric compensation.

### Phased Approach
1. **Phase 1**: High-performance octilinear + any-angle (straight segments at arbitrary angles). Study Freerouting rooms + Theta*/Anya. GPU cost fields for guidance. Prioritize arc primitives + post-smoothing over true freeform (NURBS/Bezier rare in PCB; arcs + any-angle cover ~95% of HF/flex/density needs).
2. **Phase 2**: Post-processing to insert arcs (fillets with configurable min radius, Chaikin or clothoid smoothing) where beneficial (length, impedance, aesthetics, flex, RF). Exact clearance for arcs (line-arc, arc-arc intersections). Diff-pair support: concentric arcs + serpentine compensation that respects min radius. Validate with kicad-cli DRC.
3. **Phase 3**: Native curve-aware or topological search (Cyrk-style exact geometry, rubberband) for specialized nets, plus continuous optimization for high-speed/diff-pair constraints. Multilayer navmesh or region-graph hybrids. Treat full topological as optional high-quality mode (may not scale like lattice GPU on 20-layer boards).

### Performance Notes
- Any-angle increases computational cost (more complex intersection tests, larger search space) but often reduces total wire length and via count.
- For 20-layer dense boards, hybrid is necessary: GPU cost fields / Delta-Stepping / PathFinder on discrete guidance + selective any-angle or topological detailed routing.
- 3D LineExplore shows continuous geometric methods can be competitive or faster than grid routers on multi-layer boards when well engineered.
- Topola-style exact geometry is valuable for quality but currently less proven at scale; treat as research/optional mode.

### Research Opportunities
- Adapting Anya or Theta* to multilayer PCB with via costs and capacity.
- GPU-accelerated visibility or free-space distance fields for any-angle heuristics.
- Curve optimization that preserves length matching and differential-pair skew while staying DRC-clean.
- Hybrid PathFinder on a region graph or coarse navmesh + continuous embedding.
- Reusable exact lineocircular kernel (inspired by Cyrk) in Rust for robust arc handling.
- Integration of LineExplore-style radar scanning as a GPU-friendly exploration primitive.

## 7. Impact on Existing Deliverables

- **Project_Skeleton.md**: Updated below to include geometry-mode abstraction, arc support in the model, and post-process stages.
- **GPU_Kernel_Ideas.md** / **Delta_Stepping_Kernel_Optimizations.md**: Current kernels remain central for heuristics and negotiation. Note that detailed path extraction may be any-angle or arc-refined; GPU stays on the discrete guidance layer initially.
- Baseline routers: Freerouting’s any-angle mode and Topola’s topological + exact geometry are the most relevant existing implementations to study.

**Summary:** Supporting curved traces is feasible and valuable. The highest-ROI path is robust **any-angle polygonal routing** (proven in Freerouting; promising continuous variants in LineExplore) plus optional arc post-processing, while preserving GPU acceleration for cost fields and global guidance. True continuous freeform / topological curves (Topola/Cyrk style) are a strong longer-term research direction that fits the Rust skeleton naturally. This keeps the project focused on performance for complex multilayer boards while meeting the new requirement.
