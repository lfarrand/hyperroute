# KiCad Autorouter Feature Matrix & Superset Target

**Purpose:** Survey of open-source and commercial/AI KiCad routing tools (as of late 2026). Goal is for the high-performance external KiCad Router to support the **superset** of useful features across these tools, while remaining research-friendly, high-quality (clean KiCad DRC), and GPU-acceleratable on Metal, Vulkan, ROCm/HIP, CUDA, Intel oneAPI/SYCL, and OpenCL.

Tools surveyed (from user links + related):
- **Zap!** (Mutual Solutions) — AI/hosted, strong rule fidelity
- **fastroute** (parisxmas) — Rust port of Freerouting + enhancements
- **KiCadRoutingTools** (drandyhaas) — Python/Rust A*, plugin + CLI
- **Freerouting** — classic shape-based Specctra router
- **OrthoRoute** (bbenchoff) — GPU PathFinder Manhattan lattice
- **TraceMaker** (DingoOz) — C++20 + CUDA/Metal, placement + routing
- **ProtoFlow** — desktop AI-assisted
- **Cherry Blossom** — browser + AI agent
- **PCB Auto Router** (pcbautorouter.top) — Local desktop, GPU (Vulkan 1.2 + OpenGL), AI/RL claims, diff pairs + length matching (Pro), KiCad plugin
- **Koppar** — hosted AI/learned + negotiated
- Others: tscircuit, DeepPCB, Quilter (context only)

## 1. Feature Matrix

| Feature Category | Feature | Freerouting | fastroute | KiCadRoutingTools | OrthoRoute | TraceMaker | Zap! | ProtoFlow / Others | Target (Superset) |
|------------------|---------|-------------|-----------|-------------------|------------|------------|------|--------------------|-------------------|
| **I/O & Integration** | Specctra DSN/SES | Yes | Yes | Limited | No | Optional | Yes | Yes | Yes |
| | Direct `.kicad_pcb` read/write | Via plugin | Via plugin | Native | Via IPC | Native | Yes | Yes | Native + round-trip |
| | KiCad IPC API plugin | Yes (v2.5+) | Plugin | Yes | Yes | Yes | API/MCP | Desktop | Thin IPC + CLI |
| | Custom `.kicad_dru` rules | Partial | Yes | Yes | Partial | Yes | Full | Varies | Full |
| | Net classes, widths, clearances | Yes | Yes | Yes | Yes | Yes | Full | Yes | Full |
| | Keepouts / rule areas | Approx | Yes | Yes | Yes | Yes | Full | Yes | Full |
| | Copper pours / planes awareness | Limited (v2.5+) | Partial | Yes (dedicated) | Limited | Yes | Full | Varies | Full + stitching |
| **Routing Geometry** | Octilinear (H/V/45°) | Yes | Yes | Yes | No (Manhattan) | Yes | Yes | Yes | Yes |
| | Any-angle polygonal | Yes | Yes | Limited | No | Limited | Yes | Varies | Yes |
| | Manhattan lattice (H/V layer pairs) | No | No | No | Yes | No | No | No | Optional mode |
| | Arc / curved tracks | Post / fillet | Partial | Post | No | Cleanup | Yes | Varies | Yes (post + native) |
| | Blind / buried / micro vias | Yes | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| **High-Speed / Constraints** | Differential pairs (coupling + length) | Limited | Yes | Yes (pose/Dubins) | Limited | Yes | Full | Yes | Full |
| | Length matching / meanders / trombones | Limited | Yes | Yes | No | Yes | Yes | Yes | Yes |
| | Impedance control (width from Z) | No | Yes | Yes | No | Yes | Yes | Varies | Yes |
| | Skew / phase matching | No | Partial | Yes | No | Yes | Yes | Varies | Yes |
| **Advanced Routing** | Fanout (BGA / QFN escape) | Basic | Yes | Yes (dedicated) | Portal escape | Yes | Yes | Yes | Yes |
| | Rip-up & reroute / negotiation | Yes | Yes | Yes | PathFinder | Yes | Yes | Yes | Yes |
| | Power/GND plane pours + stitching | Limited | Partial | Yes | Limited | Yes | Full | Varies | Yes |
| | Placement / ECO movement | No | No | Yes | No | Yes | Partial | Yes (some) | Optional |
| | Net ordering strategies | Yes | Yes | Yes (MPS etc.) | PathFinder | Yes | Yes | Yes | Yes |
| **Quality & Validation** | Clean KiCad DRC pass | Medium | High | Medium-High | Low-Medium (specialized) | High | High | High | Primary goal |
| | Manufacturability checks (e.g. JLC) | No | Partial | No | No | Partial | Yes | Varies | Optional |
| | Scoring / metrics | Yes | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| **Performance & Acceleration** | CPU multi-thread | Yes | Yes (parallel opt) | Yes (Rust) | Yes | Yes | Yes | Yes | Yes |
| | GPU acceleration | No | No | No | CUDA / Metal | CUDA / Metal | No | Vulkan (PCB Auto Router) / others | Yes (Metal, Vulkan, ROCm/HIP, CUDA, SYCL, OpenCL) |
| | Live visualization | GUI | Yes (web) | Yes | Yes | Yes | Yes | Yes | Yes |
| **Interfaces** | CLI / headless | Yes | Yes | Yes | Yes | Yes | API | Desktop | Yes |
| | Plugin GUI | Yes | Yes | Yes | Yes | Yes | Web | Yes | Yes |
| | API / MCP / AI agent | Yes (MCP) | No | AI tab | No | Agent interface | Yes | Yes | Optional |
| **Other** | Deterministic / parity mode | Yes | Yes (`--parity`) | Partial | Partial | Partial | No | No | Yes |
| | Checkpoint / resume | Limited | No | Plans | Yes | Partial | Yes | Varies | Yes |

## 2. Key Observations by Tool

- **Freerouting / fastroute**: Mature shape-based (rooms → octagons → any-angle polygons). Excellent baseline. fastroute adds speed (4–5×), lower memory, length matching, impedance, better KiCad rule carry-over, live view, and Rust. Strong any-angle support.
- **KiCadRoutingTools**: Practical hybrid Python/Rust. Strong on differential pairs, planes, fanout, placement helpers, AI-assisted plans, and native KiCad I/O. Good for iterative workflows.
- **OrthoRoute**: Specialized GPU PathFinder on Manhattan lattice. Extremely fast on huge regular backplanes/BGAs (thousands of nets). Not general-purpose. Excellent reference for GPU wavefront / Delta-Stepping / persistent SPFA kernels.
- **TraceMaker**: High clean-pass rates on real boards, native I/O, placement + routing, CUDA/Metal, live viewer. Strong competitor on quality.
- **Zap!**: Best rule fidelity (pours, full .kicad_dru, diff pairs). AI/hosted. Low unrouted + errors on benchmark set. Good privacy claims.
- **Others**: ProtoFlow and Cherry Blossom emphasize AI agents + placement. PCB Auto Router adds another GPU option. Koppar shows strong benchmark results with learned + negotiated hybrids.

## 3. Superset Target for the KiCad Router

**Must-have (Phase 1–2)**
- Native high-fidelity `.kicad_pcb` + Specctra round-trip + thin IPC plugin
- Full rule support: net classes, custom `.kicad_dru`, keepouts, pours/planes, clearances
- Octilinear + any-angle polygonal routing
- Differential pairs (coupling + length), length matching, basic impedance
- Fanout, rip-up/reroute / negotiation, multi-layer vias (including blind/buried)
- High clean-pass rate judged by `kicad-cli pcb drc`
- Deterministic mode + strong benchmark harness
- Live visualization
- GPU acceleration path (start with Metal + HIP/ROCm)

**High-value (Phase 2–3)**
- Arc post-processing / native arc emission (min-radius, fillets)
- Advanced length/skew/phase matching and meander styles
- Plane stitching + GND return vias
- Optional Manhattan lattice mode (OrthoRoute-style) for extreme density
- Optional topological / rubberband mode (Topola-inspired)
- Placement ECO / limited component movement
- Multi-backend GPU: Metal, Vulkan, ROCm/HIP, CUDA, oneAPI/SYCL, OpenCL
- Checkpoint/resume, scoring, manufacturability reports

**Research / Later**
- Continuous freeform / spline optimization
- Learned guidance (hybrid with classical)
- Full AI agent orchestration (MCP)

## 4. GPU Backend Strategy

Target hardware already includes AMD RX 9700 XT (ROCm nightly + rdna-fast) and MacBook Pro M5 Max (Metal). Expand to:

| Backend | Priority | Notes |
|---------|----------|-------|
| **Metal** | High | M5 Max primary; OrthoRoute-Metal patterns (persistent SPFA, Delta-Stepping, unified memory) |
| **HIP / ROCm** | High | RX 9700 XT; port from Metal or CUDA kernels |
| **CUDA** | Medium | OrthoRoute / TraceMaker reference; useful for cloud/A100-class |
| **Vulkan** | Medium | Cross-vendor compute; good long-term portability |
| **Intel oneAPI / SYCL** | Lower | Future Intel GPUs |
| **OpenCL** | Lower | Broadest fallback |

Recommended approach (consistent with existing GPU_Kernel_Ideas.md and Delta-Stepping analysis):
1. Core kernels (cost-to-go fields, wavefront / PathFinder, multi-source distance) written against a thin abstraction.
2. First implementations: Metal (fast iteration) + HIP/ROCm.
3. Always keep a deterministic CPU reference path.
4. Integer/fixed-point where possible for reproducibility.

## 5. Recommendations for Project Skeleton Updates

- Expand `kr-gpu` to support pluggable backends (Metal, HIP, CUDA, Vulkan compute, SYCL, OpenCL) behind a common interface.
- Keep geometry modes pluggable: Octilinear, AnyAngle, ManhattanLattice, optional Topological.
- Add explicit modules or flags for: pour/plane awareness, diff-pair constraints, length matching, fanout strategies, and DRC validation harness.
- Benchmark suite should include the public boards used by Zap!, TraceMaker, OrthoRoute, and Freerouting comparisons, scored strictly by KiCad DRC.

**Summary:** The strongest open-source baselines are fastroute (speed + any-angle + rules), KiCadRoutingTools (practical features + native I/O), TraceMaker (quality + GPU), and OrthoRoute (GPU PathFinder for extreme density). Zap! sets a high bar for rule fidelity. The superset is achievable by combining shape-based / A* / PathFinder cores with pluggable geometry modes, full KiCad rule support, and multi-backend GPU acceleration for cost fields and wavefronts. This keeps the project focused on high clean-pass performance on complex multilayer boards while covering the feature set users expect from the current ecosystem.

This document should be read with `Curved_Traces_Support_Analysis.md`, `Topola_Navmesh_Analysis.md`, `Project_Skeleton.md`, and the GPU kernel notes.