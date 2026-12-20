# TraceMaker Architecture & Code Structure Analysis

**Repository:** https://github.com/DingoOz/TraceMaker  
**License:** GPL-3.0-or-later  
**Language:** C++20 (CMake)  
**Focus:** High-quality native KiCad autorouter + placer with optional GPU heuristics

## Overview
TraceMaker prioritizes clean (DRC-oracle) results on real boards, direct `.kicad_pcb` fidelity, and modern C++ modularity. GPU is used for cost-to-go fields and selected placement/routing helpers, with bit-identical CPU fallbacks.

## Repository Structure
- `src/route/` – Search-based router (octilinear lattice, portfolio variants, negotiation)
- `src/gpu/` – CUDA + Metal implementations
- `src/io/kicad/` – S-expression parse/write (byte-roundtrip of untouched content)
- `src/place/`, `src/drc/`, `src/model/`, `src/geom/`, `src/crules/`, `src/analysis/`
- `kicad_plugin/` – KiCad 10 IPC-style plugin
- Extensive `docs/` (including 07-gpu.md), `tests/`, `bench/`

## Core Architecture & Algorithms
- Fine octilinear lattice (typically 25–100 µm)
- Bidirectional A* with GPU-accelerated cost-to-go heuristics
- Portfolio of search variants under a work budget
- Exact legality / DRC checks before commit
- Escape planning, bus/diff-pair, SI rules, rescue phase
- Integer fixed-point costs for determinism

## GPU Details (from docs/07-gpu.md)
Accelerated workloads:
- Cost-to-go fields (GAMER-style line sweeps + via relaxation)
- Placement density (bin scattering + cuFFT)
- Some global pattern/maze routing sweeps
- Free-space BFS, conservative rasterization, DRC broad-phase (LBVH)

**CUDA:** sm_60/sm_70, integer atomics, CUB/Thrust, cuFFT, memory pools, deterministic fixed-point.  
**Metal:** Native MSL on Apple Silicon; optimized segmented prefix-min scans. Field computation on M4 Pro improved dramatically with better kernels (e.g. 41 s → 10 s).  

Important: Detailed A* remains on CPU because priority queues parallelize poorly. Every kernel has a CPU reference and produces identical results.

## KiCad Integration
Direct `.kicad_pcb` I/O that only adds its own tracks/vias. Plugin for in-editor use. Judged exclusively by `kicad-cli pcb drc`.

## Strengths for Novel Research
Modern C++ structure, excellent documentation and decision records, proven GPU heuristic pattern, high quality focus, native file fidelity. Strong template for hybrid CPU search + GPU fields.

## Limitations
GPU currently secondary (heuristics only). Linux-primary (macOS Metal contributed).

## Code Quality Notes
Very high. Modular, heavily tested, well-documented design decisions.
