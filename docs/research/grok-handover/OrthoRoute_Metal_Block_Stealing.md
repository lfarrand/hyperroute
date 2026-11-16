# OrthoRoute-Metal SIMD Block Stealing

**Source**: ParkWardRR/OrthoRoute-Metal (Apple Metal GPU backend for OrthoRoute)  
**Primary kernel**: `wavefront_expand_all` (persistent SPFA + Delta-Stepping)  
**Documentation**: `docs/metal_kernel_internals.md`

## Threading Model

```
Grid:         8,192 persistent threads
Threadgroup:  512 threads
Groups:       16 threadgroups
SIMD width:   32 (Apple GPU)
```

Launched **once** via `dispatch_threads(8192, threadgroup_size=512)`.  
Threads remain resident and loop until the frontier is empty or `max_iters` is reached.  
Apple Silicon does not preempt compute threadgroups; 16 groups of 512 is the practical limit to avoid watchdog timeouts (tuned for M4-class GPUs).

## SIMD Block Stealing Algorithm

**Problem**: With 8,192 threads contending on a single queue head, per-thread `atomic_fetch_add` creates severe serialization.

**Solution**: Steal work in blocks of 32 (one full SIMD group).

```metal
uint base_idx = 0;
if (simd_is_first()) {
    base_idx = atomic_fetch_add_explicit(steal_index, 32, memory_order_relaxed);
}
base_idx = simd_broadcast_first(base_idx);
uint idx = base_idx + lane_id;
```

- Only **lane 0** of each SIMD group performs the atomic.
- The base index is broadcast to the entire group via `simd_broadcast_first`.
- Each lane computes its own work item: `base_idx + lane_id`.
- **Contention reduction**: 32× fewer atomics on the steal index.

## Integration with Persistent SPFA + Delta-Stepping

The kernel uses dual ping-pong frontiers (`f0`/`f1` with sizes `qs0`/`qs1`).

### Processing loop (simplified)
1. SIMD group steals a block of 32 nodes from the current frontier.
2. For each node, load its current distance.
3. **Delta-stepping filter**:
   - If `dist_u > bucket_max` → defer to next frontier.
   - Else → relax all outgoing edges.
4. Deferred nodes are written with a second SIMD-level compaction (see below).
5. Software grid barrier synchronizes all 16 threadgroups.
6. If nothing was processed, advance the current bucket using the minimum deferred distance.
7. Swap frontiers and repeat.

### SIMD Prefix-Sum Queue Compaction (write side)

Deferring nodes would normally require many atomics. OrthoRoute-Metal batches them:

```metal
inline uint simd_enqueue(
    device atomic_uint* frontier,
    device atomic_uint* queue_size,
    uint node_id, bool wants_to_push
) {
    uint contribution = wants_to_push ? 1u : 0u;
    uint local_offset = simd_prefix_exclusive_sum(contribution);
    uint group_total  = simd_sum(contribution);
    uint base = 0;
    if (group_total > 0) {
        if (simd_is_first())
            base = atomic_fetch_add_explicit(queue_size, group_total, memory_order_relaxed);
        base = simd_broadcast_first(base);
    }
    if (wants_to_push)
        atomic_store_explicit(&frontier[base + local_offset], node_id, memory_order_relaxed);
    return base + local_offset;
}
```

- One atomic per SIMD group for the entire batch of deferred nodes.
- Contiguous writes into the next frontier.
- Combined with block stealing, both **read** and **write** sides of the frontier are reduced by up to 32× in atomic traffic.

## Grid Barrier (zero-dispatch synchronization)

A 5-element atomic array enables inter-threadgroup synchronization without CPU round-trips:

| Index | Purpose                    |
|-------|----------------------------|
| 0     | Threadgroup arrival count  |
| 1     | Generation counter         |
| 2     | Current bucket index       |
| 3     | Nodes processed            |
| 4     | Min deferred distance      |

Protocol: work → threadgroup barrier → last group resets and advances generation → all spin on generation → final barrier → next iteration.

## Performance Context

- On a ~400 k-node / 2 M-edge graph: **111.4 billion edges/s**.
- Effective bandwidth ~831 GB/s (≈6.9× the DRAM ceiling) due to cache reuse from delta-stepping locality and the persistent model.
- Bottleneck transitions:
  - Small graphs (<10 k): launch/dispatch overhead
  - Medium (10–100 k): atomic contention (mitigated by the 32× reduction)
  - Large (>100 k): DRAM bandwidth (mitigated by cache-friendly bucket processing)

## Why It Works Well on PCB Lattices

- Regular Manhattan/octilinear grids have bounded degree and excellent spatial locality once ROI extraction is applied.
- Delta-stepping keeps the active working set inside L1/L2, turning a bandwidth-bound problem into a cache-bound one.
- Persistent threads + SIMD block stealing eliminate launch overhead and queue contention that would otherwise dominate repeated PathFinder iterations.
- The pattern is simple enough to port to HIP (wave64 equivalent) while remaining the recommended first high-performance baseline for the KiCad router.

## Key Takeaways for `kr-gpu`

1. Prefer **persistent threads** over per-iteration launches.
2. Steal work in SIMD/wavefront-sized blocks (32 on Metal, 64 on RDNA).
3. Pair it with SIMD/wavefront prefix-sum compaction on the write side.
4. Use a lightweight software grid barrier so the entire PathFinder iteration stays on-device.
5. Combine with integer fixed-point distances and ROI bitmaps for maximum effect on real boards.

This is the concrete, battle-tested pattern already proven on Apple Silicon for PCB routing graphs.
