# KiCad High-Performance Autorouter — Comprehensive Handover Package

**Purpose**: Self-contained context for continuing development in Claude (or any other AI / human engineer).  
**Date**: 2026-11-16  
**Target**: External high-performance C/C++ autorouter for KiCad (v10+), with multi-backend GPU support and Specctra DSN/SES interchange.

---

## 1. Project Goal & Constraints

Build a **super-high-performance external trace router** for KiCad that:

- Accepts a KiCad board (`.kicad_pcb`) or Specctra DSN.
- Creates a **temporary working copy**.
- Automatically routes it using a high-performance algorithm (persistent-thread Delta-Stepping + block stealing, zero-LDS where possible).
- Returns a fully routed board (SES or updated `.kicad_pcb`).
- Runs on all popular OS/architectures (Linux/macOS/Windows, x86_64/arm64), even if that means compiling platform-specific binaries.
- Dynamically selects the most performant device (CPU or specific GPU) per task/phase.
- Supports the superset of features from existing routers (full rules, pours, diff-pairs, length-matching, curved/any-angle, etc.).
- Multi-backend GPU: Metal, HIP/ROCm, CUDA, Vulkan, SYCL/AdaptiveCpp, OpenCL, plus CPU AVX.
- Comprehensive tests and a benchmark harness comparing against KiCad autorouting and other tools (freerouting, fastroute, etc.).

**User hardware**: AMD RX 9700 XT (RDNA, ROCm nightly + rdna-fast), MacBook Pro M5 Max 128 GB.

**Primary interchange**: Specctra DSN/SES for maximum compatibility and benchmarking.

**Critical constraints**:
- **Clean-room only** for Specctra and KiCad behavior (document observed behavior; never copy source).
- **Zero-LDS preferred** on RDNA (wavefront primitives / shuffles / ClusteredReduce over LDS).
- **Wave32 primary** on all RDNA; Wave64 native on GCN and emulated on RDNA.
- **MVP through-vias** by reusing padstack names already present in the DSN; partial-span (blind/buried/microvia) is a later upgrade.
- SES via entry is simply `(via "name" x y)` — type is inferred from padstack shapes.

---

## 2. Architecture Overview

### Heterogeneous Device Selection
- Inspect local system at runtime.
- Prefer RDNA Wave32 / HIP for large parallel pathfinding/congestion phases.
- Fall back to CPU+AVX2 for small boards, parsing, orchestration, post-processing.
- Documented in `artifacts/Heterogeneous_Device_Selection.md`.

### Portable Wavefront Abstraction (`wavefront.hpp`)
Thin, fully-inlined header providing:
- `exclusive_scan` / `exclusive_scan_and_total`
- `broadcast`
- `butterfly_reduce`
- Block-steal and compacted-enqueue helpers
- Zero-LDS hot path preferred (hierarchical ClusteredReduce / ShuffleXor)
- Backends: Metal, HIP/CUDA, host (AVX) fallback
- Located at `artifacts/kr-router/include/kr/wavefront.hpp` and `artifacts/kr-gpu/include/wavefront.hpp`.

### Specctra DSN/SES Path (Primary Interchange)
- Clean-room parser/writer.
- MVP: through-vias only, reusing padstack names already present in the DSN.
- Progressive: blind / buried / microvia by emitting padstacks with circle shapes only on the desired layer span.
- Layer mapping is physical top-to-bottom (Specctra index 0 = F.Cu).

### Algorithmic Core
- Persistent-thread Delta-Stepping SSSP with hierarchical queues and block stealing.
- Fixed-point distances, ROI bitmaps, settled bits, low-contention atomics.
- Adaptive Δ, EMA, degree-aware cooperative processing.
- Outer rip-up-and-reroute loop.
- Post-processing for any-angle / curved traces (polygonal expansion + arc refinement).

---

## 3. Current Implementation Status (`artifacts/kr-router/`)

**MVP skeleton (v0.1.0)** — research foundation + shippable CLI structure.

### What works today
- Cross-platform CMake (Linux/macOS/Windows, x86_64/arm64).
- CLI: accepts board → temporary copy → device selection → output.
- Heterogeneous `DeviceSelector` (prefers RDNA Wave32/HIP, falls back to CPU+AVX2).
- Portable `wavefront.hpp` (Metal + HIP/CUDA + host) with exclusive scan, butterfly reduce, block steal, compacted enqueue.
- Catch2 unit + smoke tests.
- Benchmark harness skeleton (Python).

### Progressive / planned
- Full Specctra DSN/SES and native `.kicad_pcb` parsers.
- Complete persistent-thread Delta-Stepping kernels.
- Full DRC, length matching, diff-pairs, curved/any-angle.
- Production multi-backend binaries.

**Key sources**:
- `include/kr/wavefront.hpp`
- `include/kr/device_selector.hpp`
- `include/kr/router.hpp`
- `src/main.cpp`, `router.cpp`, `device_selector.cpp`, `board_io.cpp`
- `docs/ARCHITECTURE.md`
- `tests/`, `benchmarks/`

---

## 4. Specctra / Via / Padstack Research Summary

### Layer Mapping (`buildLayerMaps`)
- Walks `layerset.CuStack()` → physical top-to-bottom order.
- Specctra index 0 = top copper (normally `F.Cu`), index \(N-1\) = bottom.
- `m_layerIds[pcbNdx]` = layer name string used as `layer_id` on shapes.
- Bidirectional maps: `m_kicadLayer2pcb` / `m_pcbLayer2kicad`.

### Padstack Shape Logic (`makeVia`)
- Emits one `CIRCLE` shape per Specctra layer index in the closed range `[top, bot]`.
- Diameter = copper (annular) diameter.
- Name encodes span + drill: `Via[top-bot]_diam:drill_um`.
- Importer recovers drill from name (after colon) and classifies type solely from min/max layer indices that have shapes.
- Only CIRCLE shapes are accepted for vias.

### Via Type Classification (Importer `makeVIA`)
| Condition | Type |
|-----------|------|
| Adjacent outer pair (0–1 or N-2..N-1) | MICROVIA |
| Inner-to-inner (`top > 0 && bot < N-1`) | BURIED |
| Outer-to-inner | BLIND |
| Full stack | THROUGH |

### Recommendations
- **MVP**: Emit only full-stack through-vias that reuse padstack names already present in the DSN. SES via entry is simply `(via "name" x y)`.
- **Later**: Emit padstacks with shapes only on the desired span; importer handles classification automatically.
- No special SES syntax is required beyond the padstack definition.

**Key artifacts**:
- `KiCad_Specctra_DSN_Layer_Mapping.md`
- `KiCad_Specctra_DSN_Via_Mapping.md`
- `KiCad_Specctra_Blind_Via_Handling.md`
- `KiCad_Specctra_Buried_Via_Support.md` / `..._Implementation.md`
- `KiCad_Specctra_Microvia_Handling.md`
- `KiCad_Padstack_Shape_Logic.md`
- `KiCad_Padstack_Layer_Mapping.md`
- `Specctra_DSN_Parser_Implementation.md`
- `KiCad_SPECCTRA_DB_Analysis.md`

---

## 5. GPU / Backend / Low-Level Research Summary

### RDNA / Wavefront
- Prefer **Wave32** on all RDNA (lock via HIP `-mwavefrontsize32` or Vulkan subgroup size control).
- Wave64 is native on GCN and emulated on RDNA.
- Zero-LDS hot path strongly preferred (128 KB physical / 64 KB usable LDS per workgroup, 32 banks).

### LDS Bank-Conflict Mitigation
Ranked techniques:
1. Consecutive / lane-id layouts
2. Padding (+1)
3. XOR swizzle (simple `col ^ (row & 31)`, bijection properties documented)

**Key artifacts**: `LDS_Usage_on_RDNA.md`, `RDNA_LDS_Bank_Conflict_Optimization.md`, `LDS_Bank_Conflict_Mitigation*.md`, `XOR_Swizzle_Patterns.md`, `Rocprof_Bank_Conflict_Counters.md`.

### ClusteredReduce / Subgroup Operations
- Hierarchical reductions (e.g. 4→16→32 cascade) shorter critical path than pure ShuffleXor.
- Maps cleanly to WGSL subgroup builtins, SPIR-V `OpGroupNonUniform`, Vulkan, Metal, HIP.
- Documented dependency chains, DPP sequences (for GCN fallback), row/bank mask interactions.

### Backend Ranking (for heterogeneous selection)
1. Native HIP (RDNA Wave32) / Metal / CUDA
2. AdaptiveCpp (SSCP preferred) / SYCL
3. wgpu / WGSL (via Naga) portable tier
4. OpenCL / others

**Key artifacts**: `AdaptiveCpp_HIP_Backend.md`, `SYCL_Backend_Support.md`, `WGSL_Shader_Interop.md`, `WGPU_Native_Integration.md`, `Naga_Shader_Compiler.md`, `WGSL_Subgroup_Operations.md`, `Vulkan_Subgroup_Operations.md`, `SPIR-V_*.md`, `ClusteredReduce_*.md`, `DPP_*.md`, `AMD_GCN_Wave64.md`, `RDNA_Wave32_Optimization.md`, `AVX_CPU_Mode.md`.

### CPU Path
- AVX2 baseline with AVX-512 dispatch.
- `cpu_simd.hpp` counterpart to `wavefront.hpp` for scans/reduces.

---

## 6. Artifact Index (Research Markdowns)

| Artifact | Content |
|----------|---------|
| `Feature_Matrix.md` | Survey of Zap!, fastroute, Freerouting, OrthoRoute, TraceMaker, etc. Target = superset + multi-backend GPU. |
| `Heterogeneous_Device_Selection.md` | Device detection, task affinity, hybrid model. |
| `Project_Skeleton.md` / `kr-router/` | CMake skeleton, CLI, tests, benchmark harness. |
| `wavefront.hpp` (multiple locations) | Portable zero-LDS helpers. |
| Specctra series (`KiCad_Specctra_*.md`, `Specctra_DSN_*.md`, `KiCad_Padstack_*.md`) | Layer/via/padstack mechanics, blind/buried/microvia classification, clean-room guidance. |
| GPU series (`LDS_*.md`, `XOR_Swizzle_*.md`, `ClusteredReduce_*.md`, `DPP_*.md`, `RDNA_*.md`, `AMD_GCN_*.md`) | RDNA banking, Wave32/64, reductions, DPP. |
| Backend series (`SYCL_*.md`, `AdaptiveCpp_*.md`, `WGSL_*.md`, `WGPU_*.md`, `Naga_*.md`, `Vulkan_*.md`, `SPIR-V_*.md`) | Portable compute tiers and subgroup mapping. |
| `AVX_CPU_Mode.md` | CPU SIMD fallback. |
| `Curved_Traces_Support_Analysis.md` | Hybrid GPU discrete guidance + topological/arc refinement. |
| `Topola_Navmesh_Analysis.md` | Navmesh reference. |
| `Delta_Stepping_Kernel_Optimizations.md` | Kernel ideas. |
| `GPU_Kernel_Ideas.md` | Persistent threads, block stealing. |
| `ADDS_Asynchronous_Bucketing.md` | Asynchronous delta bucketing. |
| Router analyses (`fastroute_analysis.md`, `OrthoRoute_analysis.md`, etc.) | Per-router deep dives. |

All research Markdowns live under `/home/workdir/artifacts/` (or the project root).

---

## 7. Open Items & Recommended Next Steps

1. **Implement clean-room Specctra DSN parser** (minimal viable subset: structure, layers, padstacks, placement, network) into `board_io.cpp`. Store via padstack table (name + span).
2. **SES writer** that reuses existing through-via padstack names (MVP). SES via entry is simply `(via "name" x y)`.
3. **Native `.kicad_pcb` reader/writer** (or round-trip via Specctra for MVP).
4. **Flesh out DeviceSelector** with real HIP/Metal/CPU detection and scoring.
5. **Implement persistent-thread Delta-Stepping kernel** on HIP Wave32 using `wavefront.hpp` helpers (zero-LDS).
6. **CPU AVX path** for small boards / post-processing.
7. **Benchmark harness** against freerouting / fastroute / KiCad autorouter (use `kicad-cli pcb drc` for scoring).
8. **Progressive features**: length matching, diff-pairs, curved/any-angle, blind/buried/microvia emission, full DRC.

**Immediate implementation priority**:
1. Complete clean-room DSN parser for structure layers + library padstacks + network.
2. SES writer that references existing padstack names.
3. Wire first pathfinding kernel using `wavefront.hpp` helpers.
4. Round-trip test: DSN → route → SES → KiCad import.

---

## 8. Clean-Room Guidelines

- **Specctra**: Implement a clean-room parser/writer. Use KiCad’s behavior (layer order, padstack naming, via classification) as a behavioral reference only. Do not copy source.
- **KiCad internals**: Same principle. Document observed behavior; reimplement independently.
- **GPU kernels**: Use public ROCm/HIP/Metal documentation and the portable `wavefront.hpp` contract. Avoid proprietary microcode details.
- **License**: Research prototype. Keep third-party code out of the core; use only open-source dependencies with compatible licenses.

---

## 9. Quick Start for the Next Engineer / AI

```bash
cd artifacts/kr-router
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/kicad-router --list-devices
```

Read in this order:
1. This document
2. `kr-router/docs/ARCHITECTURE.md` and `README.md`
3. `Heterogeneous_Device_Selection.md`
4. Specctra series (layer mapping → padstack shape logic → via types)
5. `wavefront.hpp` and related GPU research as needed for kernel work

---

**End of handover package.**  
The executable skeleton is under `kr-router/`. All research artifacts are Markdown files in the project root. This package is designed to be self-contained for import into Claude or any other development environment.
