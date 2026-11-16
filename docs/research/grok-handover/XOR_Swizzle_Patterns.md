# XOR Swizzle Patterns for RDNA LDS Bank-Conflict Avoidance

**Context**: Focused analysis of XOR swizzle (preshuffle) patterns used to eliminate LDS bank conflicts on RDNA (Wave32, 32 banks). Complements earlier mitigation and strategy artifacts. Emphasizes mathematical properties, practical variants, RDNA-specific trade-offs, and applicability to potential staging or tile structures in the persistent Delta-Stepping kernel.

## Why XOR Works (Mathematical Foundation)

XOR is a bijection (permutation) on any power-of-two domain:

- For fixed constant \(c\), \(f(x) = x \oplus c\) is invertible (\(f^{-1} = f\)).
- Distinct inputs map to distinct outputs.
- Therefore, when consecutive rows apply different \(c\) values (derived from the row index), a column-wise access that would have hit the same bank now hits distinct banks.

**Proof sketch** (simple case):  
Assume two different columns \(x \neq y\) and fixed row-derived constant \(c\).  
If \(x \oplus c = y \oplus c\), then \(x = y\) (contradiction).  
Hence the mapping is injective (and therefore bijective on a finite domain).

This guarantees conflict-free column reads while preserving a one-to-one mapping (no aliasing, no out-of-bounds if the tile size is compatible).

## Common Patterns

### 1. Simple Column XOR (Most Useful for Modest Tiles)

```cpp
__device__ __forceinline__ uint32_t swizzle(uint32_t row, uint32_t col) {
    return col ^ (row & 31);          // or (row % 32)
}

// Usage
tile[row][swizzle(row, col)] = value;
uint32_t v = tile[row][swizzle(row, col)];
```

- Sufficient for many RDNA Wave32 cases (32 banks).
- Extremely cheap (one XOR + mask).
- Invertible by applying the same function.

### 2. CK-Tile Multi-Step Coordinate Transform

CK-Tile generalizes the idea for larger, vectorized tiles (especially GEMM):

1. Split K into \(K_0, K_1\) (where \(K_1\) is the vector pack size).
2. XOR: \(K_0' = K_0 \oplus (M \bmod \text{period})\).
3. Unmerge / re-merge into a new 2-D physical layout \((M', K')\).

This produces a conflict-free physical index while keeping the logical tile shape unchanged. All steps are compile-time for fixed tile sizes.

### 3. Bit-Field / CuTe-Style Swizzle

```cpp
// Conceptual form (CuTe / CUTLASS style)
// apply(addr) = addr ^ ((addr & yyy_mask) >> shift)
```

Selective bit XOR between row bits and column/chunk bits.  
Useful when element size, vector width, and bank width interact (e.g., 128-bit loads).

## Invertibility and Correctness

Because the transformation is a bijection, the same function (or its inverse, which is itself for pure XOR) can be used on both store and load paths.  
Mismatched store/load transforms produce incorrect results.  
For non-power-of-two sizes the pattern simply wraps; care is still needed at tile boundaries.

## Performance Trade-offs on RDNA3/4

| Aspect | Simple XOR | Padding (+1) | Notes |
|--------|------------|--------------|-------|
| Capacity | Zero extra | ~3 % | XOR wins when 64 KB limit is tight |
| Address arithmetic | Low–medium | None | XOR can increase VGPR pressure if offsets become non-constant |
| Vector load friendliness | Good | Excellent | Padding preserves constant stride → better VGPR reuse |
| Latency (empirical) | Excellent when scheduled well | Often equal or better on 16-bit paths | RDNA3/4 studies show padding frequently wins on latency for f16/bf16 due to scheduling; XOR can win on pure capacity or 8-bit cases |
| Compiler friendliness | Good | Excellent | Constant offsets are easier for the backend |

**Key observation from RDNA studies**:  
XOR reliably drives bank-conflict counters to near zero. On some RDNA3/4 backends, however, the extra address math can interact with scheduling (`s_wait_dscnt` etc.) and make padding faster for certain data types. Always measure wall-clock time, not just the bank-conflict counter.

## Applicability to the Autorouter Kernel

| Structure | Suitability of XOR | Recommendation |
|-----------|--------------------|----------------|
| Hierarchical private queue (1-D) | Low | Prefer consecutive / lane-id indexing |
| Multi-item edge staging (modest) | Medium | Start with consecutive or +1 pad; XOR if capacity becomes tight |
| Larger 2-D node/edge tiles | High | XOR is the natural choice (zero capacity overhead) |
| Shared thresholds / small tables | Low | Broadcast or consecutive |

## Concrete Helper Sketch

```cpp
// Thin, inlinable helper for Wave32
template <int BANKS = 32>
__device__ __forceinline__ uint32_t xor_swizzle(uint32_t row, uint32_t col) {
    return col ^ (row & (BANKS - 1));
}

// Example usage for a 2-D staging buffer
__shared__ uint32_t staging[ROWS][COLS];
staging[row][xor_swizzle(row, col)] = edge_id;
__syncthreads();
uint32_t id = staging[row][xor_swizzle(row, col)];
```

## Validation

1. Apply the swizzle on both store and load.
2. Profile with `SQ_LDS_BANK_CONFLICT` / Bank Conflicts/Access (target ≤ 1.1).
3. Compare wall-clock kernel time against a padded baseline.
4. Check occupancy and VGPR usage (XOR can trade capacity for registers).

## Recommendations

- Prefer **consecutive / lane-id indexing** or **simple +1 padding** for the structures we are most likely to introduce first (queues, modest staging).
- Adopt **XOR swizzle** when a larger 2-D tile appears and the 64 KB usable LDS budget becomes the limiter.
- Keep the hot path zero-LDS; XOR is only relevant once cross-wavefront shared state is required.
- Always measure both bank-conflict counters and end-to-end latency; the mathematically perfect layout can still lose to scheduling effects.

## Summary

XOR swizzle is a zero-capacity, invertible permutation that reliably eliminates bank conflicts by mixing row and column indices. The simple `col ^ (row & 31)` form is sufficient for most RDNA Wave32 needs. CK-Tile-style multi-step transforms generalize it for complex vectorized tiles. On RDNA, it is an excellent capacity-preserving tool, but padding remains competitive (and often simpler) for modest structures. Use it when LDS budget is the constraint; otherwise start with consecutive layouts or padding.

**Sources**: CK-Tile / Composable Kernel LDS index-swapping documentation, ROCm bank-conflict blogs, IREE XOR-vs-padding studies on RDNA3/4, CuTe/CUTLASS swizzle formalization, mathematical bijection properties of XOR.
