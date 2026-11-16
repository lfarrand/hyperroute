# LDS Bank Conflict Mitigation Strategies (RDNA Wave32)

**Context**: Practical strategy guide for eliminating LDS bank conflicts on RDNA (RX 9700 XT and similar). Complements earlier artifacts (`LDS_Bank_Conflict_Mitigation.md`, `RDNA_LDS_Bank_Conflict_Optimization.md`, `Rocprof_Bank_Conflict_Counters.md`). Focused on decision criteria and concrete applicability to persistent Delta-Stepping kernels.

## Strategy Taxonomy (Ranked for Our Use Cases)

| Rank | Strategy | Capacity Cost | Address Math | VGPR Impact | Best For | Typical Conflicts/Access |
|------|----------|---------------|--------------|-------------|----------|--------------------------|
| 1 | **Avoid LDS entirely** | 0 | 0 | Lowest | Hot path (steal, enqueue, scan, reduce) | N/A |
| 2 | **Consecutive / lane-id indexing** | 0 | None | Minimal | 1-D queues, bitmaps, per-lane staging | ≈ 1.0 |
| 3 | **Simple padding (+1)** | Low (~3 %) | None | Low (constant offsets) | Modest 1-D / 2-D, vector loads | ≈ 1.0–1.1 |
| 4 | **XOR swizzle / preshuffle** | 0 | Low | Medium | Larger 2-D tiles, tight LDS budget | ≈ 1.0 |
| 5 | **Phase-aware / vector-width layout** | 0 | Medium | Medium | Heavy `ds_read_b64`/`b128` use | ≈ 1.0–1.2 |
| 6 | **Broadcast exploitation** | 0 | None | Minimal | Shared scalars, flags, thresholds | Free (broadcast) |
| 7 | **Software serialization** | 0 | None | Higher | Rare residual hotspots | Forced low |

## Decision Flow

1. Can the data stay inside pure wavefront primitives (`wavefront.hpp`)?  
   → **Yes**: do that. No LDS, no conflicts, lowest latency.
2. Is the structure 1-D (queue, bitmap, small table)?  
   → Use **consecutive / lane-id indexing**.
3. Is occupancy or LDS budget tight?  
   → Prefer **XOR swizzle**.  
   → Otherwise use **+1 padding** (simpler, often better latency).
4. Using wide vector loads (`b64`/`b128`)?  
   → Verify phase groups; apply padding or XOR as needed.
5. Always profile after the change.

## Strategy Details & Patterns

### 1. Avoid LDS (Preferred Default)

Current steal/enqueue/scan/reduce helpers already follow this.  
Use shuffles, ballots, and register-only communication whenever possible.

### 2. Consecutive / Lane-ID Indexing

```cpp
__shared__ uint32_t queue[64];
queue[lane_id] = item;                          // conflict-free
// or
uint32_t off = exclusive_scan(has_item);
if (has_item)
    queue[base + off] = item;                   // consecutive stores
```

Ideal for hierarchical private queues and settled-bit bitmaps.

### 3. Simple Padding

```cpp
__shared__ uint32_t tile[ROWS][COLS + 1];       // breaks 32-bank period
tile[row][col] = val;
```

- Preserves constant offsets → better for vector loads and VGPR reuse.
- Often wins on latency for modest sizes (observed in RDNA3/4 studies).
- Cost is usually negligible for queues and staging buffers.

### 4. XOR Swizzle / Preshuffle

```cpp
__device__ __forceinline__ uint32_t swizzle(uint32_t row, uint32_t col) {
    return col ^ (row & 31);
}
tile[row][swizzle(row, col)] = val;
```

CK-Tile generalizes this with multi-step coordinate transforms (XOR → unmerge → merge).  
Zero capacity overhead; preferred when approaching the 64 KB usable limit.  
Invertible, so load and store paths stay consistent.

### 5. Phase-Aware Layout

RDNA hardware splits wider accesses into phases (e.g., 8-lane groups for some `b128` patterns).  
Ensure that within each phase group lanes hit distinct banks.  
Consecutive or properly swizzled layouts usually satisfy this automatically; pure power-of-two column strides do not.

### 6. Broadcast

All lanes reading the **identical** address is free.  
Useful for shared thresholds, flags, or small lookup tables:

```cpp
__shared__ uint32_t threshold;
if (lane == 0) threshold = compute();
__syncthreads();
uint32_t t = threshold;                         // free broadcast
```

### 7. Software Serialization (Last Resort)

Manually split a conflicting access into sequential conflict-free phases.  
Rarely needed once padding or XOR is applied. Prefer redesigning the layout.

## Application to Persistent Kernel Structures

| Structure | Recommended Strategy | Rationale |
|-----------|----------------------|-----------|
| Hierarchical private queue | Consecutive / lane-id | Naturally conflict-free, minimal size |
| Multi-item edge staging | Consecutive after scan, or +1 pad | Low overhead, easy to verify |
| Shared ROI / settled bitmap | Lane-id or consecutive | Broadcast free for common bits |
| Larger 2-D node/edge tiles | XOR swizzle | Zero capacity cost |
| Block-level reduction | Sequential pattern or pad | Already low conflict |

## Verification Checklist

```bash
# Quick PMC
rocprofv3 --pmc SQ_LDS_BANK_CONFLICT SQ_LDS_IDX_ACTIVE SQ_LDS_ADDR_CONFLICT \
          -o check.csv -- ./kernel

# Richer view
rocprof-compute profile -b lds --name run -- ./kernel
rocprof-compute analyze -b lds -k <kernel_id>
```

**Target**: Bank Conflicts/Access ≤ 1.1 and near-zero `SQ_LDS_BANK_CONFLICT` relative to kernel duration.

Also monitor:

- Occupancy change (LDS allocation reduces waves per CU).
- VGPR pressure (XOR can increase address arithmetic).
- Wall-clock kernel time (conflict-free layout can still lose if registers spill).

## Practical Recommendations

1. **Default**: pure wavefront path. Introduce LDS only when cross-wavefront sharing is required.
2. First LDS structures (queues, modest staging): start with consecutive indexing or +1 padding.
3. Move to XOR only when the 64 KB budget becomes the limiter.
4. Always `__syncthreads()` after cooperative writes.
5. Prefer CU mode for small workgroups.
6. Profile every new LDS structure; do not assume.
7. Keep total LDS modest (≤ 16–32 KB) to protect occupancy.

## Summary

The effective strategy set on RDNA Wave32 is small and well-understood:

- Avoid LDS when possible.
- Use consecutive / lane-id indexing for 1-D structures.
- Use simple padding or XOR swizzle for 2-D structures.
- Verify with `SQ_LDS_BANK_CONFLICT` and Bank Conflicts/Access.

For the autorouter’s persistent Delta-Stepping kernel these strategies are sufficient. The current zero-LDS hot path remains optimal; the techniques above apply only when hierarchical queues or cooperative staging buffers are introduced.

**Sources**: CK-Tile / Composable Kernel LDS documentation, ROCm bank-conflict blogs, IREE padding-vs-XOR studies, empirical RDNA phase-group measurements, RDNA Performance Guide.
