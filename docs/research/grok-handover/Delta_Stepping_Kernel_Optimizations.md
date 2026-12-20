# Delta-Stepping Kernel Optimizations for GPU-Accelerated PCB Routing

**Context:** High-performance external KiCad router research. Focus on Metal (MacBook Pro M5 Max 128 GB) and HIP/ROCm (AMD RX 9700 XT). Builds on OrthoRoute-Metal’s use of Delta-Stepping + persistent-thread SPFA.

## 1. What is Delta-Stepping?

Delta-Stepping (Meyer & Sanders, 2003) is a parallel SSSP algorithm that sits between Dijkstra (work-efficient but low parallelism) and Bellman-Ford (high parallelism but more redundant work).

- Vertices are placed into **buckets** of width \(\Delta\).
- Bucket \(i\) contains vertices with tentative distance in \([i\Delta, (i+1)\Delta)\).
- Within a bucket, edges are relaxed in a Bellman-Ford-like fashion (especially “light” edges of weight \(<\Delta\)).
- Long edges (\(\ge\Delta\)) are handled more carefully.
- \(\Delta = 1\) recovers Dijkstra; \(\Delta = \infty\) recovers Bellman-Ford.

**Why it matters for PCB routing:**  
Routing lattices (Manhattan or octilinear grids, multi-layer) produce large, relatively regular graphs with millions of nodes. PathFinder-style negotiation repeatedly solves many SSSP problems. Delta-Stepping offers a practical way to get high GPU occupancy while controlling redundant work.

## 2. GPU-Friendly Variants

### Near-Far (Davidson et al.)
Simplification of Delta-Stepping for GPUs:
- Only two buckets (Near and Far).
- BSP supersteps with barriers.
- Avoids dynamic memory management.
- Fast but less work-efficient than multi-bucket approaches.

### ADDS – Asynchronous Dynamic Delta-Stepping (Wang, Fussell, Lin – PPoPP 2021)
Addresses Near-Far limitations:
- Multiple dynamically sized buckets.
- Asynchronous concurrent access (no full BSP barriers).
- Dynamic \(\Delta\) selection at runtime.
- Manager Thread Block coordinates memory and scheduling.
- Reported ~2.9× average speedup over best Near-Far on RTX 2080 Ti across 226 graphs.

### OrthoRoute-Metal Approach
Community Metal backend for OrthoRoute:
- Persistent-thread SPFA combined with Delta-Stepping bucket frontier.
- Converts DRAM-bandwidth-bound problem into cache-bound on Apple Silicon.
- SIMD block stealing (32 work items per atomic) to reduce contention.
- Zero-copy unified memory.
- Claimed 3.7× faster than RTX 3060 on 400 K-node graphs, with very high effective bandwidth via cache reuse.

## 3. Key Optimization Techniques for Kernels

### Bucket Management
- **Multiple buckets** improve work efficiency vs. pure Near-Far.
- **Bucket fusion** and adaptive \(\Delta\) reduce sensitivity to parameter choice.
- **Light vs. heavy edge classification** (weight \(<\Delta\) vs. \(\ge\Delta\)) avoids unnecessary re-relaxations.
- On GPU: prefer fixed or slowly growing bucket arrays with atomic counters rather than fully dynamic allocation.

### Frontier and Work Distribution
- **Persistent threads** (single kernel launch that loops until done) eliminate repeated launch overhead.
- **SIMD / wavefront block stealing** (Metal `simd_broadcast_first`, HIP wavefront equivalents) reduces atomic contention on the frontier queue.
- **Bit-packed frontiers** (1 bit per node) dramatically cut memory traffic.
- **ROI extraction** (only process a subgraph relevant to the current net) keeps working sets in cache/L2.

### Synchronization and Atomics
- Asynchronous designs (ADDS-style) outperform pure BSP on many graphs.
- Atomic min on distances (CAS loop for floats if native atomic min is unavailable, as in some Metal versions).
- Device-side software barriers for persistent grids (careful with watchdog timeouts on Apple GPUs).

### Memory Hierarchy
- Structure data for coalesced access (struct-of-arrays for node/edge properties).
- Prefer shared memory / LDS for bucket or frontier hot data.
- On Apple Silicon: unified memory + careful access patterns can turn the problem cache-bound (OrthoRoute-Metal reported ~7× effective bandwidth amplification).
- On RDNA (RX 9700 XT): leverage large wavefronts (64) and LDS; watch bank conflicts.

### Adaptive Parameters
- Dynamic \(\Delta\) selection based on current frontier size or graph degree.
- Switch to pure Bellman-Ford-style when the remaining graph is sparse.
- Graph-type aware tuning (road-like / lattice vs. scale-free).

## 4. Applicability to PCB Routing Lattices

PCB routing graphs (grid or octilinear lattice, multi-layer with via edges) have favorable properties for Delta-Stepping:
- Relatively regular structure and bounded degree.
- Many short edges (local grid steps) and fewer long edges (vias or jumps).
- Repeated SSSP solves (one per net, or per PathFinder iteration) with similar graph structure.

**Recommended starting kernels:**
1. **Cost-to-go field** via multi-source Delta-Stepping or GAMER-style sweeps (easier, high reuse).
2. **Single-source PathFinder wavefront** using persistent Delta-Stepping on an ROI subgraph.
3. Later: multi-net batched version.

These remain highly relevant even with curved/any-angle final geometry: they provide the discrete guidance layer; detailed path extraction and arc fitting are handled separately (CPU or hybrid).

## 5. Hardware-Specific Recommendations

### Metal (M5 Max 128 GB)
- Start from OrthoRoute-Metal’s persistent SPFA + Delta-Stepping design.
- Exploit unified memory for zero-copy board/graph data.
- Use threadgroup + SIMD-group primitives heavily.
- Keep persistent grid size moderate to avoid watchdog issues.
- Cache-aware bucket frontiers are especially effective here.

### HIP / ROCm (RX 9700 XT)
- Port the same algorithmic structure (HIP is CUDA-like).
- Use wavefront-sized work stealing and LDS for bucket metadata.
- Integer fixed-point distances for determinism and better atomics.
- Begin with simple Near-Far or fixed-bucket Delta-Stepping before full ADDS-style dynamic management.
- Your existing ROCm nightly + source build is a strong foundation; rdna-fast kernel tuning ideas (occupancy, memory access) transfer.

## 6. Practical Implementation Path

1. **CPU reference** Delta-Stepping on a small synthetic multilayer lattice (validate correctness).
2. **Metal prototype** of a persistent Delta-Stepping kernel on the same graph (measure bandwidth and occupancy).
3. **Add light/heavy edge split** and simple adaptive \(\Delta\).
4. **HIP port** once the Metal version is solid.
5. **Integrate** as an optional SSSP backend inside a PathFinder or A* heuristic pipeline, with CPU fallback.

## 7. Research Opportunities

- Generalizing OrthoRoute-style Delta-Stepping beyond strict Manhattan lattices to octilinear or free-angle graphs.
- Hybrid: Delta-Stepping for global/cost fields + more precise search for detailed routing.
- Multi-net parallel Delta-Stepping with careful congestion map updates.
- Adaptive \(\Delta\) and bucket management tuned specifically for PCB lattice degree and via costs.

Delta-Stepping (especially the GPU-optimized variants demonstrated in ADDS and OrthoRoute-Metal) is one of the most promising algorithmic foundations for high-performance pathfinding kernels on both your M5 Max and RX 9700 XT.

---

**References for further reading**
- Meyer & Sanders, “Δ-stepping: a parallelizable shortest path algorithm” (2003)
- Davidson et al., Near-Far GPU SSSP
- Wang, Fussell, Lin, “A Fast Work-Efficient SSSP Algorithm for GPUs” (ADDS, PPoPP 2021)
- ParkWardRR/OrthoRoute-Metal (Metal implementation details)

## 8. Multi-Backend Mapping

Target backends from the feature matrix: Metal, Vulkan, ROCm/HIP, CUDA, oneAPI/SYCL, OpenCL.

| Backend | Priority | Key Advantages | Recommended Starting Point | Notes |
|---------|----------|----------------|----------------------------|-------|
| **Metal** | High (M5 Max) | Unified memory, excellent SIMD primitives, proven OrthoRoute-Metal | Persistent SPFA + Delta-Stepping buckets + SIMD block stealing | Zero-copy, cache-bound on Apple Silicon |
| **HIP/ROCm** | High (RX 9700 XT) | CUDA-like, large wavefronts (64), LDS, mature nightly builds | Port Metal structure; wavefront stealing + LDS buckets | Leverage rdna-fast experience; integer costs |
| **CUDA** | Medium | OrthoRoute baseline, mature ecosystem | ADDS or OrthoRoute wavefront + multi-bucket | Reference for correctness |
| **Vulkan** | Medium | Cross-platform, compute shaders | Near-Far or simple persistent SPFA | Portable; use subgroup operations |
| **SYCL / oneAPI** | Lower | Portability, Intel/AMD | GraphBLAS-style or Near-Far | Good for research abstraction |
| **OpenCL** | Lower | Broad support | Basic parallel Bellman-Ford / Near-Far | Fallback |

**Shared design principles across backends:**
- Integer or fixed-point costs (deterministic, better atomics).
- Persistent kernel where supported (avoid launch overhead).
- ROI extraction + bit-packed frontiers.
- CPU reference path always present.
- Specialized via capacity / barrel kernels (independent of SSSP).

## 9. Concrete Kernel Patterns (Metal / HIP)

### Persistent Delta-Stepping Sketch (inspired by OrthoRoute-Metal)

```metal
// Metal-style (HIP is nearly identical)
kernel void wavefront_expand_delta(
    // CSR graph, distances (atomic), frontiers (ping-pong), steal_index, grid_barrier, delta, ...
) {
    // Persistent loop
    while (/* frontier not empty && iters < max */) {
        // SIMD / wavefront block stealing
        uint base = 0;
        if (simd_is_first()) {  // or wavefront equivalent in HIP
            base = atomic_fetch_add(steal_index, simd_size);
        }
        base = simd_broadcast_first(base);
        uint idx = base + lane_id;

        if (idx < frontier_size) {
            uint u = frontier[idx];
            float dist_u = load_distance(u);
            float bucket_max = (current_bucket + 1) * delta;

            if (dist_u > bucket_max) {
                // Defer via SIMD-compacted enqueue
                simd_enqueue(next_frontier, u);
            } else {
                // Relax light (and selected heavy) edges
                for (edge e in neighbors(u)) {
                    atomic_min_float(&distances[v], dist_u + weight(e));
                    // Optionally enqueue if improved and in range
                }
            }
        }
        // Grid barrier / software sync across threadgroups
        grid_barrier_sync();
        // Advance bucket if nothing processed
        if (processed == 0) advance_bucket_to_min_deferred();
    }
}
```

**HIP equivalents:**
- `simd_is_first` / `simd_broadcast_first` → wavefront vote or `__shfl` + lane 0.
- Wavefront size 64 on RDNA → steal 64 items per atomic.
- Prefer LDS for small bucket metadata or local frontier segments.
- Use `atomicMin` on integer distances (or CAS loop for float).

### Additional High-Impact Kernels
1. **Via capacity hard-block** — spatial conflict mask (OrthoRoute reports up to 6000×).
2. **Barrel conflict detection** — multilayer via overlap.
3. **ROI extractor** — distance or bounding-box based subgraph.
4. **Bit-packed frontier update** — 1 bit per node.

## 10. Prioritized Optimizations for kr-gpu

1. **Persistent threads + block/wavefront stealing** — eliminate launch overhead and reduce atomic contention 32–64×.
2. **Multi-bucket or adaptive Δ** (ADDS-inspired) — better work efficiency than pure Near-Far.
3. **Bit-packed frontiers + ROI subgraphs** — keep working sets in L1/L2; route on 5K–50K nodes instead of full graph.
4. **Integer/fixed-point costs + atomic min** — determinism and faster atomics.
5. **Specialized via kernels** — capacity, pooling, barrel conflicts (independent huge wins on 10–20 layer boards).
6. **Dynamic Δ** based on frontier size, average degree, or remaining graph density.
7. **Cache-aware bucket frontiers** — especially powerful on unified-memory Apple Silicon.
8. **Light vs. heavy edge classification** — avoid unnecessary re-relaxations.

## 11. Integration with Hybrid Any-Angle / Curved Routing

Delta-Stepping remains the discrete guidance engine:
- Cost-to-go / multi-source fields on octilinear or multi-direction lattices.
- PathFinder-style negotiation for congestion on regular graphs.
- Detailed any-angle path extraction (Theta*/Anya or shape-based) and arc post-processing stay outside the kernel (CPU or secondary geometric kernels in `kr-optimizer`).
- Later research: free-space distance fields or continuous cost maps that still feed into a discrete Delta-Stepping layer.

This preserves the performance wins already demonstrated while supporting the curved-trace requirement.

## 12. Next Concrete Steps

1. Implement a small Metal persistent Delta-Stepping kernel on a synthetic multilayer lattice; measure against CPU Dijkstra and OrthoRoute-Metal numbers.
2. Add adaptive Δ and light/heavy split.
3. Port the same kernel to HIP for the RX 9700 XT; profile with rocprofv3.
4. Integrate as an optional SSSP backend inside the PathFinder / A* heuristic path of the router, with full CPU fallback.
5. Benchmark on PCBWorld-style or custom 10–20 layer boards (completion rate, wire length, runtime).

**References (updated)**
- Meyer & Sanders (2003)
- Davidson et al. (Near-Far)
- Wang, Fussell, Lin – ADDS (PPoPP 2021)
- ParkWardRR/OrthoRoute-Metal kernel internals
- Recent adaptive Δ / bucket-fusion papers (FastCode / IPDPS workshops)

## 13. HIP/ROCm Specific Optimizations (RX 9700 XT / RDNA)

- **Wavefront size**: Prefer designing around 32 (native RDNA wave32) or support both 32/64. Use wavefront-level broadcast and prefix sums for block stealing (steal 32 or 64 items per atomic).
- **LDS**: 128 KB per WGP. Store hot bucket counters, small deferred lists, or partial reductions. Watch 32-bank conflicts; pad arrays.
- **Atomics**: Wavefront reduction + single global atomic (or LDS atomic for local work). Float distances via CAS loops on unsigned. Integer fixed-point preferred.
- **Persistent threads**: Same single-launch loop as Metal. Device-side barriers with care for timeouts.
- **Memory & profiling**: Coalesced CSR (SoA). Profile early with `rocprofv3` for occupancy, LDS banks, atomic throughput, and whether the design becomes cache-bound. Unified memory available but measure vs. explicit transfers on discrete GPU.
- **rdna-fast synergy**: Occupancy, memory access patterns, and kernel launch tuning experience transfers directly.

## 14. Multi-Backend Abstraction Sketch

In `kr-gpu`:
- Thin interface: `enqueue_compacted(frontier, node, wants)`, `atomic_min_distance(dist, val)`, `advance_bucket()`, `persistent_loop_control()`.
- Backend specializations:
  - Metal: `simd_*` + shared UMA buffers.
  - HIP: wavefront ops + LDS.
  - CUDA: warp intrinsics.
  - Vulkan/SYCL/OpenCL: subgroup + shared memory.
- Common: fixed-point costs, bit-packed frontiers, ROI, via kernels.

This keeps the algorithmic core (Delta-Stepping buckets + persistent SPFA) portable while maximizing hardware-specific wins on Metal and HIP.

## 15. ADDS Asynchronous Bucketing (Detailed Investigation)

A focused deep dive is available in `artifacts/ADDS_Asynchronous_Bucketing.md`.

**Summary of the asynchronous bucketing mechanism:**
- 32-bucket circular approximate priority queue (much finer than Near-Far).
- Dedicated Manager Thread Block (MTB) reads completed segments and assigns work to Worker Thread Blocks via Assignment Flags.
- Workers write asynchronously using atomic reservation pointers (`resv_ptr`) + per-segment Write Completed Counters (WCC) + memory fences → MRMW functionality with SRMW efficiency.
- Dynamic block-based memory (64 K-word blocks) and runtime Δ adjustment based on utilization.
- Average 2.9× over best Near-Far on RTX 2080 Ti (226 graphs).

**Recommendation for the KiCad router:** Use OrthoRoute-Metal-style persistent threads + simple buckets as the initial implementation. Add multi-bucket and (optionally) an MTB-style coordinator later if profiling shows benefit on denser lattices or cost-to-go fields. The ADDS patterns are fully portable to Metal and HIP.

