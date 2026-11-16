# GPU Kernel Ideas for High-Performance PCB Routing

Target hardware:
- **Apple Silicon**: MacBook Pro M5 Max 128 GB (Metal, unified memory)
- **AMD**: RX 9700 XT with ROCm nightly + source build (HIP)

Existing proof points: OrthoRoute (CUDA/Metal PathFinder wavefront), TraceMaker (CUDA/Metal cost-to-go fields), OrthoRoute-Metal fork (persistent SPFA, Delta-Stepping).

## High-Value Kernel Targets

### 1. Cost-to-Go / Multi-Source Distance Fields (Highest Priority)
**Why:** Used as A* heuristics or global guides. Embarrassingly parallel sweeps. Already proven in TraceMaker and useful for almost any search-based router.

**Metal (M5 Max):**
- GAMER-style alternating H/V/diagonal line sweeps with segmented prefix-min (SIMD-group / threadgroup).
- Unified memory → zero-copy board data.
- Batch multiple nets or layers.

**HIP/ROCm (RX 9700 XT):**
- Same sweep structure using hipcc / ROCm libraries.
- Leverage wavefronts (64-wide on AMD) for prefix operations.
- Your existing ROCm build and rdna-fast experience transfer well to custom kernels.

### 2. PathFinder Negotiation / Congestion Wavefront (High Impact for 20-layer)
**Why:** OrthoRoute shows massive speedups on large regular graphs. Generalizing beyond strict Manhattan is a research opportunity.

**Metal ideas:**
- Persistent-thread SPFA or Delta-Stepping (see OrthoRoute-Metal).
- Bit-packed frontiers + atomic cost/parent updates.
- ROI extraction so each net only processes a relevant subgraph.
- Via capacity / barrel conflict kernels (huge speedups reported).

**HIP/ROCm ideas:**
- Port the same wavefront expansion using HIP atomics and shared memory.
- AMD’s large wavefronts can be advantageous for bulk relaxation.
- Start with a simple parallel Dijkstra / Bellman-Ford on the lattice graph.

### 3. Obstacle Rasterization & Free-Space BFS
Bit-parallel wavefront or conservative rasterization into bit-planes. Useful for rapid reachability and clearance maps. Works well on both Metal and HIP.

### 4. Placement Density / Global Routing Helpers
Bin scattering + FFT-style density (cuFFT equivalent in ROCm or Metal). Lower priority for pure routing but useful if you add placement.

## Recommended Implementation Path

1. **Start on Metal (M5 Max)**  
   - Faster iteration, excellent unified memory, existing OrthoRoute-Metal and TraceMaker Metal code to study.
   - Write a small MSL kernel for a 2D/3D cost field and validate against CPU.

2. **Parallel HIP port**  
   - Once the algorithm is solid, port the same kernels to HIP.
   - Use your ROCm nightly stack. Structure kernels to share logic where possible (or use a thin abstraction).

3. **Integration pattern**
   - GPU kernels produce integer fixed-point results.
   - Always keep a CPU reference path for correctness and small boards.
   - Expose via a simple `kr-gpu` crate/module that the search engine can call optionally.

4. **Curved / any-angle hybrid**
   - Use GPU cost fields and Delta-Stepping / SPFA wavefronts for discrete guidance (octilinear or multi-direction lattice).
   - Detailed any-angle path extraction and arc post-processing (fillets, pull-tight) remain CPU-first in `kr-optimizer` / `kr-search`.
   - Later: GPU-accelerated geometric post-processing or free-space distance fields if profiling shows the need.

## Practical Tips
- Use integer arithmetic and deterministic reductions for reproducibility.
- Memory admission control (check free VRAM / recommended working set).
- Profile early: pathfinding is often memory-bandwidth bound; good coalescing and shared memory matter.
- For the RX 9700 XT, start with simple HIP kernels before reaching for more advanced ROCm features.

## Next Concrete Step
Prototype a Metal cost-to-go field kernel on a small synthetic multilayer grid and measure against a CPU baseline. This gives immediate feedback and a foundation for both PathFinder-style and A*-heuristic work.

These ideas directly leverage patterns already proven in OrthoRoute and TraceMaker while targeting your specific hardware.
