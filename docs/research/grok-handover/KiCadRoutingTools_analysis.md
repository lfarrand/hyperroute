# KiCadRoutingTools Architecture & Code Structure Analysis

**Repository:** https://github.com/drandyhaas/KiCadRoutingTools  
**License:** MIT  
**Language:** Python orchestration + Rust core (PyO3)  
**Focus:** Practical, incremental-friendly octilinear A* router with planes, diffs, and length matching

## Overview
Mature hybrid system. Python handles board I/O, pipeline, and high-level decisions; Rust provides the fast grid A* engine. Strong on edit/reroute workflows and feature completeness for everyday boards.

## Repository Structure
- `py_router/` – CLI tools, obstacle maps, net ordering, rip-up/reroute, length matching, planes, diffs
- `rust_router/` – PyO3 extension (`GridRouter`, `GridObstacleMap`, pose router, Dubins heuristic, etc.)
- `kicad_routing_plugin/` – Full GUI plugin
- Prebuilt binaries distributed; `build_router.py` handles local Cargo fallback

## Core Architecture & Algorithms
- Octilinear (H/V/45°) grid A* with automatic vias
- Incremental obstacle caching
- Rip-up/reroute with progressive blocker analysis
- Differential pairs via pose-aware A* + Dubins heuristic
- Pours-first plane handling with taps and stitching
- Length/time matching with meanders
- Net ordering strategies (MPS, inside-out, bus-first)

## Data Structures
Rust side: reference-counted obstacle maps, bitmaps, FxHashMaps, packed state keys, multi-source/multi-target search.  
Python side: full board model and S-expression handling.

## KiCad Integration
Direct `.kicad_pcb` parse/write. Mature plugin with GUI. CLI for automation. Compatible with KiCad 9/10.

## Performance
Rust core ~10× pure Python. Excellent incremental behavior. No GPU.

## Strengths for Novel Research
Clean hybrid language pattern, MIT license, strong practical features (planes, diffs, length matching), easy to experiment with high-level strategies while keeping a fast kernel.

## Limitations
No push-and-shove, no blind/buried vias, grid constraints, pure CPU.

## Code Quality Notes
High practical quality with extensive tests, documentation, and distribution support.
