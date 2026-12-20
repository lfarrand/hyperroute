# Recommended Project Skeleton for a High-Performance External KiCad Router

Inspired by the strongest patterns from fastroute (modular crates / clean engine), TraceMaker (native file fidelity + GPU heuristics), OrthoRoute (GPU PathFinder + IPC), and KiCadRoutingTools (hybrid control + fast kernel).

## Goals
- External high-performance tool (Rust or C++ preferred)
- Efficient KiCad interaction (direct `.kicad_pcb` + optional thin IPC plugin)
- Research-friendly for novel algorithms
- GPU acceleration path for Metal (M5 Max), HIP/ROCm (RX 9700 XT), and multi-backend support (Vulkan, CUDA, oneAPI/SYCL, OpenCL)
- Strong testing and benchmarking harness

## Proposed Directory Layout (Rust primary example)

```
kicad-router/
├── Cargo.toml                  # Workspace
├── crates/
│   ├── kr-io/                  # KiCad S-expression + Specctra I/O (inspired by TraceMaker + fastroute)
│   ├── kr-model/               # Board, nets, stackup, constraints, geometry (polygons + arcs, exact/fixed-point)
│   ├── kr-search/              # Core search / negotiation engine (pluggable: octilinear, any-angle, topological)
│   ├── kr-gpu/                 # Pluggable GPU backends: Metal, HIP/ROCm, CUDA, Vulkan, oneAPI/SYCL, OpenCL (cost fields, PathFinder wavefront, Delta-Stepping, etc.)
│   ├── kr-optimizer/           # Post-route optimization: pull-tight, chamfer, arc insertion/fillet, length matching, diff-pair skew
│   ├── kr-drc/                 # Local legality + interface to kicad-cli DRC
│   └── kr-cli/                 # Command-line tool + batch benchmark runner
├── plugins/
│   └── kicad-ipc/              # Thin KiCad 10 IPC executable plugin (Rust or C++)
├── benches/                    # Complex multilayer test boards + scoring scripts
├── docs/
│   ├── architecture.md
│   ├── algorithms.md
│   └── gpu.md
├── tests/
└── README.md
```

## Core Design Principles
1. **Clear separation** – I/O, model, search, GPU, optimizer (like fastroute crates + TraceMaker modules).
2. **Deterministic by default** – Fixed-point costs, CPU reference for every GPU kernel.
3. **Pluggable geometry & search modes** – Octilinear baseline, any-angle polygonal (Theta*/Anya/shape-based or LineExplore-style), optional topological/rubberband, and arc post-processing. Geometry model supports polygons + arcs from day one.
4. **GPU as accelerator, not requirement** – Cost fields, multi-source distance, congestion negotiation, and via checks on GPU (Delta-Stepping / SPFA / GAMER); detailed any-angle or arc refinement can stay CPU or move selectively. Hybrid discrete-guidance + continuous-refinement is the primary strategy for curved traces. Multi-backend abstraction so kernels can target Metal, HIP/ROCm, CUDA, Vulkan compute, SYCL, and OpenCL.
5. **KiCad fidelity** – Prefer direct `.kicad_pcb` round-trip (including arc track segments) for research; add thin IPC plugin for interactive use. Specctra DSN/SES as secondary path.
6. **Benchmark-driven** – Integrate with existing suites (PCBWorld / PCBench style, KiCad demos, custom 10–20 layer boards). Score with `kicad-cli` DRC and length/diff-pair metrics.

## Language Recommendation
- **Primary: Rust** – Safety + performance, excellent for complex algorithms, good Metal/HIP bindings available, matches fastroute and KiCadRoutingTools core.
- Alternative: C++20 if you want closer CUDA/HIP experience and TraceMaker-style control.

## Initial Milestones
1. Minimal board model + `.kicad_pcb` load/save (segments + arcs) + simple grid A* baseline + any-angle mode stub.
2. Benchmark harness that scores with `kicad-cli pcb drc` (clearance, length, connectivity).
3. First GPU kernel (cost-to-go field on Metal or HIP) usable as heuristic for both octilinear and any-angle search.
4. Thin IPC plugin that can trigger routing and commit results (including free-angle / arc tracks).
5. Any-angle polygonal detailed routing (inspired by Freerouting rooms or Theta*) + arc post-processing in `kr-optimizer`.
6. Novel algorithm experiments (LineExplore-style exploration, topological navmesh, hybrid PathFinder) on top of the solid base.

This skeleton lets you move fast on research while inheriting the best engineering patterns from the current SOTA open-source routers.
