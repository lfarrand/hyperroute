# Shuffle-Tree General Scan

**Context**: Exclusive / inclusive prefix sum for arbitrary integer (or floating-point) values  
inside a single wavefront / SIMD group.  
**Contrast**: Binary ballot+popc (covered in `SIMD_Prefix_Sum_Optimizations.md`) is preferred  
when the values are only 0/1. This document covers the general case.

**Targets**: Apple Metal (SIMD-32) and AMD RDNA (Wave32 on RX 9700 XT).  
Width is fixed at 32 on both current target platforms.

## Algorithm

The classic **Hillis–Steele** (inclusive) scan implemented with register shuffles:

```
for offset = 1, 2, 4, ..., 16:
    other = shuffle_up(val, offset)
    if lane >= offset:
        val += other
```

After 5 steps (log₂ 32) every lane holds the inclusive sum of all preceding lanes  
plus itself. An exclusive scan is obtained by subtracting the original contribution  
(or by a final shift).

This is O(log N) latency and O(N log N) work, but for N = 32 the constant is tiny  
and the data stays entirely in registers.

## HIP / RDNA Implementation

```cpp
// Inclusive scan of arbitrary uint values. Returns the inclusive result.
__device__ inline uint warp_inclusive_scan(uint val) {
    const int lane = threadIdx.x % warpSize;
    unsigned long long mask = __activemask();

    #pragma unroll
    for (int offset = 1; offset < warpSize; offset <<= 1) {
        uint other = __shfl_up_sync(mask, val, offset);
        if (lane >= offset)
            val += other;
    }
    return val;
}

// Exclusive scan
__device__ inline uint warp_exclusive_scan(uint val) {
    uint inclusive = warp_inclusive_scan(val);
    return inclusive - val;
}
```

Notes:
- Use `__shfl_up_sync` with the active mask.
- On RDNA Wave32 the high 32 bits of the 64-bit mask are unused; this is fine.
- DPP can sometimes fuse the add, but the explicit shuffle form is portable and already very fast.
- For Wave64 the same code works (6 iterations); just use `warpSize`.

## Metal Implementation

```metal
// Inclusive scan
inline uint simd_inclusive_scan(uint val) {
    uint lane = thread_index_in_simdgroup;

    #pragma unroll
    for (uint offset = 1; offset < 32u; offset <<= 1u) {
        uint other = simd_shuffle_up(val, offset);
        if (lane >= offset)
            val += other;
    }
    return val;
}

// Exclusive scan
inline uint simd_exclusive_scan(uint val) {
    uint inclusive = simd_inclusive_scan(val);
    return inclusive - val;
}
```

Notes:
- Prefer `simd_shuffle_up` (or `simd_shuffle_and_fill_up` on older Apple GPUs if inactive lanes can produce garbage).
- On M3/M4/M5 the plain shuffle is reliable inside a full SIMD group.
- Metal also offers `simd_prefix_exclusive_sum` for the binary (0/1) case; use that when applicable.
- Apple Silicon has high shuffle bandwidth (~256 B/cycle per core), so the tree is inexpensive.

## Latency and Cost

| Platform | Steps | Approximate cost | Notes |
|----------|-------|------------------|-------|
| Metal SIMD-32 | 5 shuffles | Very low | High shuffle bandwidth |
| RDNA Wave32 | 5 shuffles | Very low | DPP can fuse some adds |
| Binary ballot+popc | 1–2 ops | Lower | Only for 0/1 values |

For N = 32 the shuffle tree is still only a handful of instructions and stays in the register file.  
It is slower than ballot+popc for pure predicates, but the only practical choice for arbitrary integers.

## When to Use Each

| Use case | Recommended | Reason |
|----------|-------------|--------|
| Binary “wants-to-push” vote | Ballot + popc / `simd_prefix_exclusive_sum` | Fewer instructions, specialized hardware |
| Arbitrary integer contributions (e.g. variable packet sizes, edge counts) | Shuffle tree | Required for non-binary values |
| Floating-point scan | Shuffle tree (with appropriate type) | Same algorithm |
| Cross-wavefront / large arrays | Hierarchical (LDS or multi-kernel) | Outside single-wave scope |

## Portable Helper Sketch

A thin addition to the existing `Wavefront` abstraction:

```cpp
// Inside Wavefront
uint exclusive_scan(uint contribution) const {
#if KR_METAL
    uint val = contribution;
    uint lane = lane_id;
    #pragma unroll
    for (uint offset = 1; offset < size; offset <<= 1u) {
        uint other = simd_shuffle_up(val, offset);
        if (lane >= offset) val += other;
    }
    return val - contribution;
#elif KR_HIP
    uint val = contribution;
    int lane = lane_id;
    unsigned long long mask = __activemask();
    #pragma unroll
    for (int offset = 1; offset < size; offset <<= 1) {
        uint other = __shfl_up_sync(mask, val, offset);
        if (lane >= offset) val += other;
    }
    return val - contribution;
#endif
}
```

The binary enqueue path should continue to use the specialized ballot / `simd_prefix_exclusive_sum` form.  
Call the general scan only when the contribution is not a 0/1 predicate.

## Practical Notes

1. **Unroll the loop** — five iterations are fixed and tiny; the compiler should fully unroll.
2. **Active mask** — on HIP always pass `__activemask()` (or a full mask if the wave is known to be convergent).
3. **Identity for exclusive** — subtracting the original value yields the exclusive result without an extra shift.
4. **Partial waves** — both Metal and HIP handle inactive lanes correctly when the shuffle is masked or when using the fill variants.
5. **Integer overflow** — for large contributions use a wider type or saturate if the domain requires it.
6. **Do not replace the binary path** — ballot+popc remains strictly better for 0/1 votes.

## Recommendations

| Priority | Action |
|----------|--------|
| 1 | Keep the binary enqueue path on ballot+popc / native prefix sum. |
| 2 | Add the general `exclusive_scan` helper only if a kernel needs non-binary contributions. |
| 3 | Prefer the shuffle-up tree over shared-memory scans for single-wave integer prefixes. |
| 4 | Parameterize on wave/SIMD width so the same code works for Wave32 and (if needed) Wave64. |
| 5 | Profile only if the general scan appears in a hot path; for N=32 it is rarely the bottleneck. |

## Summary

The shuffle-tree (Hillis–Steele) exclusive scan is the standard, efficient way to compute a general integer prefix sum inside a 32-lane wavefront or SIMD group.  

On both Metal and RDNA it costs roughly five register shuffles and stays entirely in the register file.  
It is the right tool when contributions are arbitrary integers.  

For the common binary “wants-to-push” case that dominates the Delta-Stepping enqueue path, continue to use the specialized ballot + population-count form; it is faster and already implemented in the abstraction header.

The two techniques are complementary. The binary path remains the default for queue compaction; the shuffle tree is available when a general scan is required.
