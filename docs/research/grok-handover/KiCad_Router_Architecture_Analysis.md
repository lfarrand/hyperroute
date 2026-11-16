# Detailed Architecture and Code Structure Analysis of Open-Source High-Performance PCB Routers for KiCad

**Date:** November 2026  
**Project Context:** KiCad Router – research into novel efficient routing methods for complex multilayer boards (up to 20 layers), implemented as a high-performance external tool.

This document provides an in-depth analysis of the architecture, code structure, algorithms, integration methods, and suitability as baselines or inspiration for novel high-performance routing research. Focus is on routers relevant to KiCad 10 with strong performance or specialized techniques.

---

## 1. fastroute (Rust port of Freerouting)

**Repository:** [https://github.com/parisxmas/fastroute](https://github.com/parisxmas/fastroute)  
**License:** GPL-3.0  
**Primary Language:** Rust (Cargo workspace)  
**Status:** Actively developed, mature port with enhancements.

### Overview
fastroute is a high-performance, low-memory Rust reimplementation of the classic Freerouting autorouter. It maintains Specctra DSN → SES compatibility while delivering 4–5× speedups and dramatically lower memory usage. It includes bug fixes, length matching, differential pairs, and controlled impedance support. Excellent baseline for pure CPU speed on general boards.

### Repository Structure
- `crates/` – Cargo workspace
  - `fr-dsn` – Specctra DSN parser and typed model
  - `fr-geom` – Planar geometry utilities (port of Java `geometry.planar`)
  - `fr-jcompat` – Bit-exact Java library behavior emulation for parity
  - `fr-settings` – Settings, defaults, CLI/DSN configuration
  - `fr-engine` – Core: board model, search trees, autorouter, optimizer, DRC, scoring, pipeline
  - `fr-io` – DSN loader, post-processing, SES writer/reader
  - `fastroute` – CLI binary
- `integrations/kicad/` – KiCad plugin (DSN export/import wrapper with gap-filling)
- `docs/` – PERFORMANCE.md, PORTING.md, IMPROVEMENTS.md
- `scripts/` – Build, cross-compile, PGO, parity testing

### Core Architecture & Algorithms
- Faithful port of Freerouting’s maze-based autorouter + pull-tight/shove optimizer.
- **Autorouter:** Multi-pass, multi-start, parallel threads, stagnation detection, fanout control.
- **Optimizer:** Greedy parallel passes with unclamped scoring; time-budgeted.
- Deterministic for a given thread count. `--parity` mode produces byte-identical SES to Freerouting’s deterministic single-threaded mode.
- Enhancements: length tuning (`--tune`), differential pairs, controlled impedance from stackup.
- Live view via local web UI.

### Data Structures
- Board model and search trees in `fr-engine`.
- Geometry primitives in `fr-geom`.
- Typed DSN model in `fr-dsn`.
- Java compatibility layer ensures exact floating-point and library behavior where needed for parity.

### KiCad Integration
- Plugin in `integrations/kicad/` uses KiCad’s native Specctra export/import.
- Fills Specctra gaps (zones, rule areas, copper texts, `.kicad_dru` rules: clearances, widths, length/skew, diff-pair gaps, copper-to-edge).
- Post-import zone refill.
- Bundled binary packaging for Windows/macOS/Linux via `package.sh`.
- Optional impedance helper script.

### Performance / GPU Aspects
- Full pipeline (autorouter + optimizer) on 20 Freerouting benchmarks:  
  Freerouting Java ~2102 s → fastroute ~510 s → +PGO ~420 s (≈5×).  
- Peak memory: 20–300 MB vs 1–2 GB.
- Parallel optimizer gives additional 1.5–3× on most boards.
- No GPU support. Pure high-quality CPU implementation with PGO and careful parallelism.

### Strengths for Novel Research
- Clean modular crate structure ideal for studying or extending a battle-tested maze/shove router.
- Proven high performance and low memory on general boards.
- Excellent Specctra baseline and parity testing methodology.
- Good starting point for hybrid approaches (e.g., replace search core).

### Limitations
- Specctra interface loses some KiCad-native information (affects pours and certain rules).
- Weaker on post-edit incremental reroutes compared to direct-file routers.
- Classic algorithms; limited novel techniques beyond optimizations.

### Code Quality Notes
- High: modular workspace, strong determinism and parity focus, good documentation of porting process, CI, cross-compilation support. Suitable for deep study.

---

## 2. TraceMaker

**Repository:** [https://github.com/DingoOz/TraceMaker](https://github.com/DingoOz/TraceMaker)  
**License:** GPL-3.0-or-later  
**Primary Language:** C++20  
**Status:** Release 0.12.1, actively developed, production-oriented quality focus.

### Overview
TraceMaker is a modern C++ autorouter and component placer that reads and writes `.kicad_pcb` files directly. It emphasizes clean results (no new KiCad DRC errors), multilayer support, dense package handling, and optional GPU acceleration of heuristics. Strong performance and quality on real boards.

### Repository Structure
- `src/` – Core
  - `route/` – Router logic (search, portfolio variants)
  - `place/` – Component placer
  - `drc/` – Design-rule checking
  - `io/kicad/` – KiCad S-expression parse/write
  - `gpu/` – CUDA and Metal cost-to-go fields
  - `model/`, `geom/`, `core/`, `crules/`, `analysis/`, `advice/`
  - `server/`, `viewer/` – Live visualization
- `kicad_plugin/` – KiCad 10 plugin
- `bench/`, `tests/` (428 tests), `docs/` (MkDocs), `skills/`
- CMake-based build with presets (cpu-only, macos-metal, etc.)

### Core Architecture & Algorithms
- Search-based autorouter with configurable work/time budgets.
- Portfolio of parallel router variants (`--variants`, `--threads`) exploring different strategies.
- Escape planning for dense packages, bus/diff-pair support, SI rules.
- Optional rescue phase (`--relax`) with reduced clearances.
- Advisor system and knowledge base for guiding decisions.
- Component placer with routability-aware modes.
- GPU accelerates cost-to-go field computation (results identical to CPU).

### Data Structures
- Board model and geometry in dedicated modules.
- S-expression I/O with careful round-tripping (preserves untouched content byte-for-byte).
- Cost fields and search structures; GPU variants of heuristics.

### KiCad Integration
- Direct `.kicad_pcb` read/write: only adds tracks/vias it created; never modifies existing copper.
- KiCad 10 plugin for in-editor use (single commit, undoable).
- Validation exclusively via `kicad-cli pcb drc`.
- Supports multilayer boards, inner planes, via stitching, layer costs, soft zones, via-in-pad.

### Performance / GPU Aspects
- Strong clean-pass rates on PCBench-style real boards (often superior to Freerouting on medium/hard tiers).
- GPU (CUDA 12.x or Metal on Apple Silicon) speeds cost-to-go fields; CPU fallback is bit-identical.
- Metal backend contributed and tested on M-series Macs.
- Higher via count than Freerouting in some comparisons; focuses on DRC-clean completion.

### Strengths for Novel Research
- Excellent modern C++ architecture with clear separation of concerns.
- Direct file I/O and DRC-oracle approach are strong patterns.
- Existing GPU hooks for heuristics provide a template for deeper acceleration.
- High quality focus and extensive testing make it a solid quality baseline.
- Multilayer and dense-package support relevant to 20-layer goals.

### Limitations
- GPU currently limited to heuristics rather than core search.
- Windows support limited (WSL).
- Still evolving; some dense BGA cases remain challenging.

### Code Quality Notes
- High: modular design, extensive unit tests, decision records, documentation, CMake presets, agent skills. Very suitable for architectural study.

---

## 3. OrthoRoute

**Repository:** [https://github.com/bbenchoff/OrthoRoute](https://github.com/bbenchoff/OrthoRoute)  
**License:** MIT  
**Primary Language:** Python (with CuPy/CUDA or Metal)  
**Status:** Specialized tool, proven on extreme boards.

### Overview
OrthoRoute is a GPU-accelerated autorouter specialized for extremely large, dense, highly regular multilayer backplanes and BGA escape patterns. It uses a Manhattan lattice + PathFinder (negotiation-based) algorithm. Not a general-purpose router, but demonstrates dramatic speedups on its target domain via GPU pathfinding.

### Repository Structure
- `orthoroute/` – Core package
  - `algorithms/`, `domain/`, `infrastructure/`, `application/`, `presentation/`
- `kicad_plugin.py`, `main.py`, `build.py` – Plugin and packaging
- `tests/`, `benchmarks/`, `TestBoards/`, `docs/`
- Supports headless/cloud via custom `.ORP` / `.ORS` formats.

### Core Architecture & Algorithms
- **Manhattan lattice:** Components on top layer; lower layers alternate horizontal/vertical traces connected by blind/buried vias.
- **PathFinder:** Adapted from FPGA routing. Graph of nodes (via points) and edges (trace segments). Iterative greedy routing → congestion cost update → rip-up and reroute until no oversubscription.
- Nets processed sequentially on a shared congestion map; parallelism inside each net’s SSSP/pathfinding via GPU.
- Checkpointing and resume support.

### Data Structures
- Graph representation of the lattice (nodes/edges as shared resources).
- Congestion maps and cost fields.
- Board export/import formats for headless operation.

### KiCad Integration
- Native KiCad 10 plugin using the **IPC API** (requires API server enabled).
- Extracts geometry/pads/nets and commits traces/vias.
- Real-time visualization; Tools → External Plugins entry.
- Alternative headless workflow with `.ORP` export / `.ORS` import.

### Performance / GPU Aspects
- CUDA (CuPy) on NVIDIA or Metal on Apple Silicon for parallel Dijkstra / SSSP.
- Dramatic speedups on target boards (e.g., thousands of nets on large backplanes that defeat traditional routers).
- VRAM scales with board size, layers, and grid pitch (not net count). Example large boards used tens of GB.
- CPU-only fallback available but much slower.
- Proven on Apple Silicon; no native ROCm/HIP backend.

### Strengths for Novel Research
- Clear demonstration of GPU-accelerated PathFinder / negotiation on multilayer boards.
- IPC plugin pattern is modern and clean.
- Strong for extreme density / regular 20-layer cases.
- Modular enough to inspire hybrid or generalized versions.

### Limitations
- Highly specialized (poor on ordinary irregular boards).
- Sequential net processing limits full parallelism.
- High memory requirements for large grids.
- Not suitable as a general-purpose baseline.

### Code Quality Notes
- Solid for a specialized research/prototype tool: good tests, documentation, packaging. Python + GPU kernels make experimentation relatively accessible.

---

## 4. KiCadRoutingTools (drandyhaas)

**Repository:** [https://github.com/drandyhaas/KiCadRoutingTools](https://github.com/drandyhaas/KiCadRoutingTools)  
**License:** MIT  
**Primary Language:** Python + Rust core  
**Status:** Mature, actively maintained, strong community use.

### Overview
A practical suite of tools for routing and placement in KiCad, centered on a fast Rust-accelerated grid-based octilinear A* router. Excels at incremental/edit workflows and includes plane, differential-pair, and length-matching support. Available as both CLI and full KiCad plugin.

### Repository Structure
- `py_router/` – Python orchestration, CLI entry points (`route.py`, `route_diff.py`, `route_planes.py`, etc.), obstacle handling, net ordering, rip-up/reroute, length matching (~130 modules)
- `rust_router/` – Rust A* core (PyO3 Python extension)
  - Key files: `router.rs`, `obstacle_map.rs`, `pose_router.rs`, `dubins.rs`, etc.
- `kicad_routing_plugin/` – Full GUI plugin
- `py_placer/`, `py_tools/`, `tests/`, `docs/`
- Build via `build_router.py` (prebuilts or Cargo)

### Core Architecture & Algorithms
- Hybrid: Python manages board I/O, configuration, net ordering, and pipeline; Rust handles high-performance pathfinding.
- **Octilinear A*** (H/V/45°) on a grid with automatic vias.
- Incremental obstacle caching for batch efficiency.
- Rip-up and reroute with progressive blocker analysis.
- Specialized modes: differential pairs (Dubins heuristic), planes (pours-first chain with taps), length/time matching with meanders.
- Net ordering strategies (MPS, inside-out, bus-first).

### Data Structures
- `GridObstacleMap` and `GridRouter` in Rust (bitmaps, FxHashMaps, reference-counted).
- Python-side board model and S-expression handling.
- Pose-aware structures for differential pairs.

### KiCad Integration
- Direct `.kicad_pcb` parse/write.
- Full KiCad plugin with GUI tabs (routing, placement, AI assistance).
- CLI for scripting/automation.
- Compatible with KiCad 9 and 10.
- Prebuilt binaries for major platforms; falls back to local Cargo build.

### Performance / GPU Aspects
- Rust core ~10× faster than pure Python A*.
- Strong on edit/reroute tasks in independent comparisons.
- No GPU support. Efficient CPU implementation with good incremental behavior.

### Strengths for Novel Research
- Clean hybrid Python/Rust pattern (high-level control + fast kernel).
- Excellent incremental/edit support and plane/diff-pair features.
- MIT license is research-friendly.
- Practical pipeline and testing approach.

### Limitations
- No push-and-shove, blind/buried vias, or full area-scoped width rules.
- Grid-based octilinear approach has inherent geometric constraints.
- Pure CPU.

### Code Quality Notes
- High practical quality: extensive tests, documentation, plugin maturity, prebuilt distribution. Good model for hybrid systems.

---

## 5. Freerouting (Baseline Reference)

**Repository:** [https://github.com/freerouting/freerouting](https://github.com/freerouting/freerouting)  
**Primary Language:** Java (with some C++ builds)  
**Notes:** The classic open-source Specctra autorouter. Most modern routers (especially fastroute) are measured against it. Architecture is a traditional maze router with optimizer/shove phases. Useful historical and algorithmic reference, but superseded in performance and memory by fastroute and others.

---

## Cross-Cutting Observations for Novel Research

| Aspect                  | Best Current Examples                  | Opportunities for Novel Work |
|-------------------------|----------------------------------------|------------------------------|
| **Speed (CPU)**         | fastroute                             | Further low-level optimization, better parallel search |
| **Quality / Clean DRC** | TraceMaker                            | Hybrid search + better heuristics |
| **GPU Acceleration**    | OrthoRoute (PathFinder), TraceMaker (heuristics) | HIP/ROCm kernels, generalized (non-Manhattan) GPU negotiation, Metal on M-series |
| **KiCad Integration**   | Direct `.kicad_pcb` (TraceMaker, KiCadRoutingTools), IPC (OrthoRoute) | High-perf external tool with efficient IPC or direct parse |
| **Incremental / Edits** | KiCadRoutingTools                     | Fast incremental modes for complex boards |
| **Extreme Density**     | OrthoRoute                            | Generalize GPU PathFinder beyond regular lattices |
| **Language**            | Rust (fastroute, KiCadRoutingTools core), C++ (TraceMaker) | Rust or C++ preferred for max performance; GPU via Metal/HIP |

**Recommended starting baselines for this project:**
1. **fastroute** – for architecture and pure speed reference.
2. **TraceMaker** – for quality, direct file I/O, and existing GPU hooks.
3. **OrthoRoute** – for GPU PathFinder patterns (especially relevant to 20-layer and your Metal/ROCm hardware).

These analyses are based on public repository structure, documentation, and available source organization as of November 2026. For the deepest code-level study, cloning the repositories and examining the core modules listed above is recommended.
