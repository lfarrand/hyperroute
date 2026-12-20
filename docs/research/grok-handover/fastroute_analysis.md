# fastroute Architecture & Code Structure Analysis

**Repository:** https://github.com/parisxmas/fastroute  
**License:** GPL-3.0  
**Language:** Rust (Cargo workspace)  
**Focus:** High-performance Specctra-compatible autorouter (port of Freerouting)

## Overview
fastroute is a carefully engineered Rust port of Freerouting that prioritizes exact algorithmic parity (when requested) while delivering major speed and memory wins. It is an excellent reference for modular high-performance CPU routing and Specctra I/O.

## Repository Structure
- `crates/` workspace:
  - `fr-dsn` – Specctra parser + typed model
  - `fr-geom` – Planar geometry
  - `fr-jcompat` – Bit-exact Java behavior emulation
  - `fr-settings` – Configuration
  - `fr-engine` – Core routing (board, search trees, autorouter, optimizer, DRC, scoring, pipeline)
  - `fr-io` – DSN/SES I/O
  - `fastroute` – CLI
- `integrations/kicad/` – Plugin that wraps Specctra with KiCad-specific gap filling
- `docs/` – PORTING.md, PERFORMANCE.md, IMPROVEMENTS.md

## Core Architecture & Algorithms
Bottom-up port aiming for parity first, then performance improvements that do not change results.

Key flow (from PORTING.md):
- `RoutingPipeline.run` → `BatchAutorouter` → `AutorouteBatchLoop` → single-threaded `AutoroutePassRunner`
- Per connection: `AutorouteEngine.autorouteConnection` → `MazeSearchEngine` → locator/inserter + pull-tight
- Optimizer: parallel candidate evaluation on worker boards, single best apply
- Stagnation handling and history restore

Enhancements on top of classic maze + shove: length matching, differential pairs, controlled impedance.

## Data Structures (Code-Level)
- Items: slot-map + `ItemId(i32)` with descending-ID iteration via `BTreeMap<Reverse<ItemId>, ItemKey>`
- Search trees: arena-allocated, side tables for leaves/shapes; exact ordering to match Java
- Expansion rooms/doors: per-connection arena + spatial index
- Maze queue: emulated Java TreeSet behavior with `BinaryHeap` + present-key set
- Undo: cheap board clones (arenas + Arc) or journal of changed items for optimizer
- Float handling: preserve operation order, `libm` for trig, compensated summation

## KiCad Integration
Plugin exports DSN (patching zones, rule areas, `.kicad_dru` rules), runs fastroute, imports SES, and refills zones. Live web view optional.

## Performance
~4–5× faster than Java Freerouting on the 20-board suite with far lower memory. PGO and parallel optimizer provide further gains. No GPU.

## Strengths for Novel Research
Clean modular crates, excellent parity methodology, high-quality maze/shove implementation, low memory. Ideal base for experimenting with alternative search cores while retaining I/O and optimizer.

## Limitations
Specctra intermediate; single-threaded autorouter core in parity mode; no GPU.

## Code Quality Notes
Exceptionally high. Detailed PORTING.md, careful determinism, arena usage, and incremental techniques make it a strong study target.
