# Topola Navmesh Implementation Analysis

**Context:** Detailed exploration of Topola’s navigation mesh for any-angle / topological / freeform PCB routing. Topola is a MIT-licensed, work-in-progress Rust topological (rubberband) router. Official repo: [Codeberg](https://codeberg.org/topola/topola), GitHub mirror: [mikwielgus/topola](https://github.com/mikwielgus/topola). Relevant for Phase 3 freeform modes in the KiCad Router project.

## 1. High-Level Architecture

Topola separates concerns cleanly:

- **Layout model**: Dots (pads/vias), bands (traces), bends, polygons.
- **Prenavmesh / triangulation**: Constrained Delaunay of obstacle primitives (via `spade`).
- **Navmesh**: Directional graph built from the triangulation (or Voronoi dual).
- **Search**: Theta* (enhanced A*) on the navmesh graph.
- **Tracer / Navcord**: Width-aware rubberband band drawing along the found path.
- **Geometry**: Exact lineocircular kernel (`Cyrk`) for robust arcs; supporting crates for planar incremental embedding.

The navmesh is rebuilt (or incrementally updated) before/during routing of a connection. It is not a fixed grid; it encodes free-space topology around obstacles.

## 2. Navmesh Construction

### Primary Path (Delaunay-based)
1. Collect obstacle vertices (FixedDots, FixedBends, polygon vertices, existing bands, etc.).
2. Build a constrained Delaunay triangulation (`spade` crate) → **Prenavmesh** (`src/router/prenavmesh.rs`).
   - Vertices: FixedDot + FixedBend centers (filleted bends skipped unless origin/destination).
   - Constraints from loose/fixed segments with intersection checks.
3. Post-process into the actual navmesh (`Navmesh::new`):
   - Each triangulated vertex (“trianvertex”) is expanded into one or two **navnodes**.
   - Most nodes get a CW/CCW pair (`RotationSense`) so the search can choose which side of an obstacle to route around.
   - Origin and destination nodes are unique (`maybe_sense = None`).
   - UnionFind merges overlapping or collinear nodes.
   - Graph is a `petgraph::UnGraph<NavnodeWeight, (), usize>`.
   - Triangulation edges expanded into “quadrinavedges” (up to 4 connections between CW/CCW pairs) with heuristics for joins, tangents, and hierarchical constraints.
4. Edges connect navigable regions while respecting tangency, joins, and barriers.

This produces the gray-line visualizations commonly shown in Topola debug overlays.

### Alternative Path (Voronoi-based)
- Navmesh derived from the Voronoi diagram of the same sites (dual of the Delaunay).
- Visualized as yellow lines.
- Implemented in the `planar-incr-embed` crate and exposed as an alternative routing method.
- Voronoi edges naturally form corridors equidistant from obstacles — ideal for taut rubberband paths.

### Topological Navmesh (`planar-incr-embed` crate)
- Merges **primal** (obstacle sites / holes) and **dual** (Voronoi / free-space) graphs.
- Supports incremental planar embeddings modulo homotopy equivalence (paths that wind around holes the same way are considered equivalent).
- Explicit barrier / hole handling (FixedDots, polygons, vias).
- Uses LIFO/stack discipline on path crossings around a point to enforce planarity (non-crossing etched paths).
- `RelaxedPath` enum distinguishes strict etched paths (`Normal`) from soft guidance (`Weak`).
- Generation entry point: `NavmeshSer::from_triangulation` (and related dual construction).

Key types (simplified):
- `NavmeshIndex` = Primal or Dual (Inner/Outer).
- Nodes carry neighbor lists, positions, and optional open directions.
- Edges carry etched-path history and gap comments.

## 3. Pathfinding and Band Drawing

- **Theta*** (or A*) runs on the navmesh graph (`src/router/thetastar.rs`).
  - Heuristic is typically Euclidean distance.
  - Enhanced with conditional repeated backtracking and a Strategy trait for line-of-sight (LOS) probes.
  - State machine: Scanning → VisitFrontier → BacktrackAndProbeOnLineOfSight → Probe.
  - Allows paths that shortcut navmesh edges when clear line-of-sight exists.
  - PathTracker reconstructs the final any-angle path.
- On success, a `Tracer` / `Navcord` walks the path and draws a width-aware rubberband band.
  - The band “hugs” the constraints and can later be pulled tight or unwrapped interactively.
- Debug visualization splits navmesh vertices into CW/CCW pairs (shifted up/down) and shows probes, clearance violations, and bounding boxes.

## 4. Geometry and Curved Support

- **Cyrk** (separate WIP crate): exact lineocircular 2D geometry kernel using quadratic numbers.
  - Exact intersections of lines, segments, circles, and arcs.
  - Boolean operations on convex lineocircular polygons.
  - Critical for robust fillet / arc handling without floating-point failures.
- Bends, gears, and wrapping logic allow traces to curve around obstacles while remaining taut.
- Current focus is still largely unilayer; multilayer and via placement are earlier-stage (separate autoplacer grant).

## 5. Strengths, Limitations, and Relevance

**Strengths**
- True any-angle / topological freedom (no 45° or Manhattan restriction).
- Rubberband interactive model + exact geometry → high visual and electrical quality potential.
- Modular Rust crates (layout, navmesh, search, geometry) that map cleanly onto our skeleton.
- MIT license; patterns are reusable without forking the whole project.
- Dual CW/CCW nodes and homotopy awareness are elegant solutions to “which side of the obstacle” and multi-path consistency.

**Limitations**
- Still WIP; large-board and high-density performance not yet proven at the level of Freerouting or PathFinder-style systems.
- Multilayer support is incomplete.
- Navmesh rebuild cost can become significant if done naïvely for every net on a dense board.
- Exact geometry is powerful but adds complexity.

**Relevance to the KiCad Router**
- Excellent candidate for an optional **Topological / Freeform mode** (Phase 3).
- Hybrid strategy fits our existing GPU work:
  - GPU cost fields / Delta-Stepping / PathFinder on a discrete lattice for coarse guidance and congestion.
  - Topola-style navmesh + Theta* for high-quality any-angle or arc-refined detailed routing of selected nets.
- Geometry model in `kr-model` can adopt similar dual-node and exact-arc ideas.
- Tracer pattern maps to the post-processing / optimizer stage (`kr-optimizer`).

## 6. Recommendations for the Project Skeleton

1. **Pluggable geometry / search modes** (already sketched):
   - `Octilinear` / `AnyAnglePolygonal` (Freerouting / Theta* on lattice)
   - `TopologicalNavmesh` (optional, Topola-inspired)
2. **New optional crate or module**:
   - `kr-navmesh` or feature flag inside `kr-search` that can generate a Delaunay/Voronoi navmesh from the board model.
   - Keep the interface narrow: input = obstacle primitives + source/target; output = graph usable by the existing search traits.
3. **Reuse patterns, not code**:
   - Dual CW/CCW navnodes for side choice.
   - Separate Tracer step after discrete search.
   - Exact or robust geometry for arc intersections (study Cyrk; consider `geo` or a thin exact wrapper).
4. **Hybrid pipeline**:
   - GPU discrete guidance → candidate corridors or cost field.
   - Navmesh refinement only inside promising regions (ROI extraction).
   - Arc post-processing and length/diff-pair compensation remain in `kr-optimizer`.
5. **Incremental / caching**:
   - Prefer incremental updates (inspired by `planar-incr-embed`) over full rebuilds when only a few nets change.

## 7. Concrete Next Steps

- Study `src/router/navmesh.rs` and `crates/planar-incr-embed/src/navmesh/` (especially `generate.rs`) on the GitHub mirror for implementation details.
- Prototype a minimal Delaunay → navmesh → Theta* path in a test harness using only the public board model.
- Measure rebuild cost on a representative multilayer board; decide whether ROI extraction or incremental updates are required before scaling.
- Keep the GPU cost-field path as the default high-performance route; treat the topological navmesh as a quality-oriented alternative.

**Summary:** Topola’s navmesh (Delaunay/Voronoi dual, CW/CCW nodes, Theta* with LOS backtracking, rubberband Tracer, exact lineocircular geometry via Cyrk, and homotopy-aware planar embedding) is one of the strongest open-source examples of true any-angle topological PCB routing. It fits naturally as an optional freeform mode in our modular Rust skeleton and pairs well with the existing GPU discrete-guidance strategy. The highest immediate value is the architectural pattern rather than a direct port. 

This analysis should be read alongside `Curved_Traces_Support_Analysis.md` and `Project_Skeleton.md`.
