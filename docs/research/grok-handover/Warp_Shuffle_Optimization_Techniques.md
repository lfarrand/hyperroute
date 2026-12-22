# Warp Shuffle Optimization Techniques

**Scope**: Practical techniques for minimizing the cost of cross-lane data movement  
inside a Wave32 (RDNA) or SIMD-32 (Metal) group. Builds on the earlier  
`Warp_Level_Shuffle_Optimizations.md` and the helpers now present in `wavefront.hpp`.

## Core Principles

1. **Prefer native primitives** when they match the operation  
   - Metal: `simd_prefix_exclusive_sum`, `simd_sum`, `simd_broadcast_first`  
   - HIP: ballot + popc for 0/1, `__reduce_add_sync` (when available) for pure sums

2. **Keep everything in registers**  
   A pure wavefront shuffle never touches LDS. Spilling intermediate levels  
   destroys the advantage.

3. **Full unroll + power-of-two offsets**  
   Allows the compiler (and SCALE on RDNA) to pattern-match DPP and fuse  
   the shuffle with the subsequent ALU operation.

4. **Specialize the common case**  
   Binary 0/1 votes → ballot + popc (already in `enqueue`).  
   Integer addition → inclusive-then-subtract for exclusive scans.

## Technique Catalogue

### 1. Butterfly (XOR) reduction
Already implemented as `butterfly_reduce`.  

```cpp
uint total = wf.butterfly_reduce(contrib);   // sum in every lane
```

- Dependency chain is often shorter than an up-shuffle tree when only the  
  aggregate is needed.
- On RDNA the compiler can lower regular XOR offsets to DPP.
- On Metal `simd_shuffle_xor` has very high bandwidth.

### 2. Broadcast from an arbitrary lane
Already implemented:

```cpp
T v = wf.broadcast(val, src_lane);
```

Used for base indices after a leader atomic, last-lane totals, etc.

### 3. Inclusive → exclusive by subtraction
```cpp
uint exclusive = inclusive - original;
```
Saves one shuffle versus a pure up-shift. Used in the existing `exclusive_scan`.

### 4. Multi-item per lane
When a lane must exchange or reserve several values:

```cpp
// Each lane owns N consecutive items
uint local[N];
// ... fill local[] ...

// Sequential scan of the N items, then warp scan of the partials
uint partial = local_scan(local);
uint off = wf.exclusive_scan(partial);
// scatter using off
```

Amortizes the shuffle cost across multiple items. Useful for variable-degree  
edge packing if profiling shows the single-item path is hot.

### 5. Logical warps smaller than the hardware width
CUB-style: perform the scan/reduction only on the lower K lanes (K power of two).  

```cpp
// Example: 8-lane logical warp
uint logical_lane = lane() & 7;
if (logical_lane < 8) {
    // run 3-step tree instead of 5-step
}
```

Reduces latency when the cooperative group is naturally smaller. Adds a little  
mask arithmetic; only worth it if the reduction is on the critical path.

### 6. Fused shuffle + ALU (RDNA DPP)
On RDNA many VALU instructions can take a DPP source operand:

```
v_add_u32_dpp vdst, vsrc0, vsrc1 row_shr:1
```

The compiler / SCALE will emit this automatically for simple patterns such as:

```cpp
val += __shfl_up_sync(mask, val, 1);
```

Manual DPP is possible but non-portable. Prefer writing clear power-of-two  
shuffle trees and letting the toolchain fuse them.

### 7. Early-exit on zero total
```cpp
if (group_total == 0) return;   // skip the atomic and all subsequent writes
```
Already recommended in the enqueue path. Saves more than any shuffle  
micro-optimization when the wavefront is sparse.

### 8. Register-cache style exchange
For stencil-like or sliding-window patterns inside a wavefront, publish values  
via shuffle instead of LDS:

```cpp
T neighbor = wf.broadcast(my_val, (lane() + offset) & (size - 1));
```

Useful if a future cooperative processing stage needs neighbor data without  
leaving the register file.

## Cost Hierarchy (width 32)

| Technique | Relative cost | Best use |
|-----------|---------------|----------|
| Ballot + popc | Lowest | Binary votes |
| Native Metal prefix / sum | Hardware | Any integer on Metal |
| Butterfly XOR reduction | Very low | Pure sums |
| Unrolled up-shuffle tree + subtract | Low | General exclusive scan |
| DPP-fused row shift | Lowest on RDNA | Regular shifts (compiler-emitted) |
| Multi-item local + warp scan | Amortized | Variable-size reservations |
| LDS round-trip | Highest | Avoid for pure wavefront work |

## Integration with Existing Helpers

| Need | Recommended call |
|------|------------------|
| 0/1 enqueue compaction | `wf.enqueue(...)` |
| Arbitrary integer exclusive prefix | `wf.exclusive_scan(contrib)` |
| Exclusive prefix + total | `wf.exclusive_scan_and_total(contrib)` |
| Pure sum (no offsets) | `wf.butterfly_reduce(contrib)` |
| Value from specific lane | `wf.broadcast(val, src_lane)` |
| Value from leader | `wf.broadcast_first(val)` |

All of the above are fully inlined, zero-LDS, and parameterized on the actual  
wavefront width.

## Recommendations for the PCB Router

1. Keep the specialized binary path as the default for queue compaction.
2. Use `butterfly_reduce` when only the aggregate is required.
3. Use the existing exclusive-scan helpers for variable-size reservations.
4. On RDNA rely on the compiler / SCALE to emit DPP; do not hand-write DPP  
   unless a specific hot loop shows the compiler is missing the optimization.
5. Fully unroll every shuffle tree.
6. Further gains will come from reducing how often cross-lane communication  
   is required (settled bits, better Δ selection, hierarchical queues), not from  
   additional shuffle micro-optimizations.

## Summary

The practical ceiling for warp-level shuffle performance at width 32 has already  
been reached by the combination of:

- binary specialization,
- native Metal primitives,
- unrolled Hillis–Steele / butterfly trees with integer specialization,
- compiler-driven DPP fusion on RDNA.

The helpers now in `wavefront.hpp` expose these techniques cleanly.  
No further algorithmic complexity is justified for the persistent kernel.
