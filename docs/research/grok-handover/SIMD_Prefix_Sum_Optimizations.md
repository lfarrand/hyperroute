# SIMD Prefix Sum Optimizations for Queue Compaction

**Context**: Write-side compaction in persistent Delta-Stepping / SPFA kernels  
(OrthoRoute-Metal style block stealing + deferred node enqueue).  
**Targets**: Apple Metal (SIMD-32) and AMD RDNA (Wave32 on RX 9700 XT).

## Why Prefix Sum Matters Here

When a wavefront processes a block of nodes, some of them must be deferred to the next frontier (distance exceeds current Δ-bucket).  
A naïve implementation issues one `atomicAdd` per deferred node.  
With up to 32 lanes wanting to push, this creates 32× more contention on the queue tail.

The solution is an **exclusive prefix sum of the binary vote** (`wants_to_push ? 1 : 0`):

- Each lane computes its local offset within the group.
- The group total is reserved with **one** atomic.
- Lanes write densely into the reserved range.

This is exactly what OrthoRoute-Metal’s `simd_enqueue` does, and what the HIP equivalent in `wavefront.hpp` implements.

## Specialized Case: Binary Votes (0/1)

For our use case the values being scanned are only 0 or 1.  
This admits a dramatically simpler and faster implementation than a general arithmetic scan.

### Optimal Pattern (already used)

**Metal**:
```metal
uint contribution = wants_to_push ? 1u : 0u;
uint local_offset = simd_prefix_exclusive_sum(contribution);
uint group_total  = simd_sum(contribution);
```

**HIP** (equivalent, often clearer):
```cpp
unsigned long long mask   = __activemask();
unsigned long long ballot = __ballot_sync(mask, wants_to_push);
uint group_total  = __popcll(ballot & ((1ull << wave_size) - 1));
uint local_offset = __popcll(ballot & ((1ull << lane) - 1));
```

Both reduce to a ballot + population count.  
On modern GPUs these are single-instruction or very low-latency operations.

## Platform-Specific Notes

### Apple Metal (SIMD-32)

- `simd_prefix_exclusive_sum` and `simd_sum` are first-class SIMD-group intrinsics.
- On Apple Silicon they map to efficient hardware shuffle / reduction paths.
- Because the contribution is 0/1, the compiler (and hardware) can treat this as a pure ballot-style operation.
- No need for a multi-step shuffle tree when the values are binary.
- Partial SIMD groups (last group of a threadgroup) are handled correctly by the Metal runtime; the prefix is defined only over active lanes.

### AMD RDNA (Wave32)

- `__ballot` + `__popcll` is the idiomatic and fastest approach.
- The 64-bit ballot is overkill for Wave32, but the lower 32 bits are all that matter; the hardware handles this efficiently.
- DPP (Data Parallel Primitives) and `ds_bpermute` exist and are used by the AMDGPU atomic optimizer for general scans, but for binary votes they offer no advantage over ballot+popc.
- `__popcll` is a single instruction; the exclusive prefix is just a masked popcount of lower bits.
- Avoid manual `__shfl_up` trees for this case — they are longer and slower.

## Comparison of Approaches

| Approach                    | Latency (approx) | Code complexity | Best for                  | Notes |
|-----------------------------|------------------|-----------------|---------------------------|-------|
| Ballot + popc (binary)      | 1–2 instr        | Very low        | **Our enqueue case**      | Optimal |
| `simd_prefix_exclusive_sum` | Very low         | Lowest (Metal)  | Metal binary or general   | Hardware-supported |
| Shuffle-up tree (general)   | log₂(N) steps    | Medium          | Non-binary values         | Unnecessary here |
| DPP / WWM scan (AMD)        | Low              | High            | General arithmetic scan   | Overkill for 0/1 |
| Shared-memory scan          | Higher           | Medium          | Cross-wavefront           | Not needed for single wave |

## Optimizations Specific to the Compaction Path

1. **Early exit when group_total == 0**  
   If no lane wants to push, skip the atomic entirely. Both implementations already do this.

2. **Relaxed atomics**  
   The reservation atomic can be relaxed. The subsequent broadcast and stores provide the necessary ordering for the writing lanes.

3. **Contiguous writes**  
   Because offsets are dense and consecutive, the stores to `frontier[base + local_offset]` are naturally coalesced. No further packing is required.

4. **Avoid divergence before the ballot**  
   Compute `wants_to_push` with as little divergent control flow as possible so the ballot sees a clean mask. In the Delta-Stepping filter this is usually a simple comparison.

5. **Integer fixed-point distances**  
   Pair the compaction with integer distances so the `dist > bucket_max` test is a cheap integer compare, further reducing the cost of the decision that feeds the ballot.

6. **Optional hierarchical queues**  
   If profiling shows the global atomic is still hot, stage the compacted writes into a small per-workgroup LDS buffer and flush larger batches. This is a second-level optimization; the wavefront-level ballot is already the biggest win.

## Integration with the Abstraction Header

The existing `Wavefront::enqueue` in `kr-gpu/include/wavefront.hpp` already uses the optimal path on both platforms:

- Metal: `simd_prefix_exclusive_sum` + `simd_sum`
- HIP: `__ballot_sync` + `__popcll`

No further change is required for the binary-vote case.  
If a future kernel needs a general (non-binary) exclusive scan, a separate helper can be added that uses a short shuffle tree or Metal’s general `simd_prefix_exclusive_sum` on arbitrary integers.

## Recommendations

| Priority | Action |
|----------|--------|
| 1 | Keep the current ballot / `simd_prefix_exclusive_sum` implementation for enqueue. It is already optimal for the binary case. |
| 2 | Ensure the `wants_to_push` predicate is cheap and low-divergence (integer distance compare). |
| 3 | Profile the global atomic on the queue size. Only if it remains a bottleneck consider LDS staging. |
| 4 | Do not replace the binary path with a general shuffle-tree scan — it would be slower. |
| 5 | If targeting both Wave32 and Wave64, continue parameterizing on `wave_size` / `warpSize` so the mask math stays correct. |

## Summary

For the specific problem of compacting a binary “wants-to-push” vote inside a wavefront, the SIMD prefix sum is best realized as a **ballot + population count**.  

OrthoRoute-Metal already does this via `simd_prefix_exclusive_sum` of 0/1 values.  
The HIP equivalent is the explicit `__ballot` + `__popcll` form.  

Both are essentially free relative to the global atomic they eliminate, and they are the correct foundation for the write side of the persistent block-stealing kernel on both Metal and the RX 9700 XT.
