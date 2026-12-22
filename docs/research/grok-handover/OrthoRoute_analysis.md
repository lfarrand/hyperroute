# OrthoRoute Architecture & Code Structure Analysis

**Repository:** https://github.com/bbenchoff/OrthoRoute  
**License:** MIT  
**Language:** Python + CuPy/CUDA (Metal available via forks/contributions)  
**Focus:** GPU-accelerated PathFinder on Manhattan lattices for extreme-density boards

## Overview
Specialized autorouter for large regular multilayer backplanes and BGA escapes. Demonstrates that PathFinder-style negotiation can be made practical on huge graphs via GPU SSSP.

## Repository Structure
- `orthoroute/` package (algorithms, domain, infrastructure, application, presentation)
- `kicad_plugin.py`, `main.py`, `build.py`
- Custom headless formats (`.ORP` / `.ORS`)
- Tests and benchmarks

## Core Architecture & Algorithms
- Manhattan lattice: alternating H/V layers connected by blind/buried vias
- PathFinder (negotiation-based): iterative greedy routing → congestion cost update → rip-up/reroute until no oversubscription
- Nets processed sequentially on a shared congestion map
- Parallelism lives *inside* each net’s shortest-path search (GPU wavefront / parallel Dijkstra)

## GPU Implementation Details
- CUDA/CuPy kernels for:
  - Wavefront expansion / parallel edge relaxation (`wavefront_expand_all`)
  - Via capacity hard-blocking, penalty application, barrel conflict detection
- Optimizations: bit-packed frontiers, atomic 64-bit cost+parent keys, ROI extraction (route on 5k–50k node subgraphs instead of full millions of nodes), shared CSR
- Reported speedups: via blocking ~6000×, wavefront ~127×, etc.
- Metal backends exist (e.g. OrthoRoute-Metal fork with persistent-thread SPFA, Delta-Stepping, SIMD block stealing). Unified memory is a big advantage on Apple Silicon.

## KiCad Integration
Native KiCad 10 plugin using the IPC API to extract board data and commit geometry. Real-time visualization. Headless export/import path also available.

## Strengths for Novel Research
Proven GPU PathFinder pattern, clean IPC plugin example, excellent reference for extreme multilayer density, and concrete Metal kernels already exist. Ideal inspiration for generalizing beyond strict Manhattan lattices.

## Limitations
Poor on ordinary irregular boards. Sequential net processing. High VRAM for large grids. Specialized domain.

## Code Quality Notes
Functional research-grade with solid testing and packaging. Python orchestration + GPU kernels is accessible for experimentation.
