# Warp-Level Scan Optimizations

**Scope**: Exclusive and inclusive prefix scans performed entirely inside a single  
wavefront (AMD Wave32) or SIMD group (Metal SIMD-32).  

**Already covered**:
- Binary ballot + popc for 0/1 votes (`SIMD_Prefix_Sum_Optimizations.md`)
- Basic Hillis–Steele shuffle-up tree (`Shuffle_Tree_General_Scan.md`)

This note examines additional techniques, specialized variants, and platform-specific  
low-level optimizations that can further reduce latency or register pressure.

## Algorithmic Variants

### 1. Hillis–Steele (inclusive tree)
Already documented. Five successive up-shuffles for width 32.  
Simple, fully unrolled, pure register communication.

### 2. Kogge–Stone
Slightly different dependency pattern (more parallel adds, same asymptotic cost).  
In practice the compiler-generated code is nearly identical to Hillis–Steele on both  
platforms; the difference is rarely measurable for N=32.

### 3. Specialized integer sum
When the operator is plain addition of integers, exclusive scan can be obtained  
from the inclusive result by a single subtraction:

```cpp
uint inclusive = inclusive_scan(val);
uint exclusive = inclusive - val;   // lane 0 naturally becomes 0
```

CUB’s `WarpScanShfl` uses exactly this specialization. It saves an extra shuffle  
compared with a pure shift of the inclusive result.

### 4. Multi-item per lane
CUB-style: each lane owns several consecutive elements and performs a small  
sequential scan locally, then a warp scan of the partials.  

Useful when a thread must reserve a variable number of slots (e.g., multi-edge  
packets). For our common single-bool enqueue this is unnecessary.

## Platform-Specific Optimizations

### Apple Metal (SIMD-32)

- **Native path**: `simd_prefix_exclusive_sum` and `simd_sum` are the preferred  
  entry points. They are hardware-accelerated and handle both binary and general  
  integer cases.
- **Shuffle bandwidth**: ~256 B/cycle per core — higher than contemporary NVIDIA/AMD.  
  Manual shuffle trees are therefore inexpensive.
- **Fill variants**: On older Apple GPUs (M1/M2) use `simd_shuffle_and_fill_up`  
  to avoid garbage from inactive lanes. M3/M4/M5 are clean with plain `simd_shuffle_up`.
- **Partial groups**: Metal defines the scan only over active lanes; the runtime  
  handles the last partial SIMD group of a threadgroup correctly.

### AMD RDNA (Wave32)

- **DPP (Data Parallel Primitives)**: Hardware feature that lets many VALU  
  instructions read a source from another lane in the same wave.  
  A fused `v_add_u32_dpp` is often cheaper than a separate `__shfl` + add.
- **Row shifts**: Classic DPP scan uses successive `row_shr` / `row_shl`  
  operations (see AMD’s GCN/RDNA assembly examples). For Wave32 the compiler  
  or SCALE toolchain can emit these automatically for simple shuffle patterns.
- **`ds_bpermute`**: Alternative cross-lane move that uses LDS hardware but does  
  not actually touch LDS memory. Useful for arbitrary permutations; slightly  
  higher latency than pure DPP for regular shifts.
- **Wave64 note**: On CDNA the same algorithms work with 6 steps; parameterize  
  on `warpSize`.

### CUB Reference (NVIDIA, transferable ideas)

CUB’s `WarpScanShfl` specialization:
- Fully unrolled shuffle tree.
- Integer-sum specialization that derives exclusive from inclusive by subtraction.
- Optional shared-memory path only when SHFL is unavailable (not relevant here).
- Supports logical warps smaller than the hardware width.

The same patterns apply directly to HIP and Metal.

## Low-Latency Tricks for Width 32

| Technique | Savings | When to apply |
|-----------|---------|---------------|
| Inclusive → exclusive by subtraction | 1 shuffle | Integer addition |
| Full unroll + `#pragma unroll` | Dependency chain scheduling | Always |
| Active-mask `__shfl_*_sync` | Correctness under divergence | HIP |
| Early exit when all contributions are zero | Skip entire scan | Binary or sparse cases |
| Fuse with leader atomic | Overlap | Enqueue path |
| Prefer native `simd_prefix_*` | Hardware scheduling | Metal |

## Register Pressure

For a pure 32-lane integer scan the live state is only a few registers  
(the running value + a temporary). This is negligible compared with the rest  
of a Delta-Stepping kernel.  

Avoid:
- Storing intermediate levels in LDS unless you are doing a multi-warp block scan.
- Materializing both inclusive and exclusive if only one is needed.

## Integration Guidance

| Scenario | Recommended implementation |
|----------|----------------------------|
| Binary wants-to-push | Ballot + popc (already in `wavefront.hpp`) |
| General integer, Metal | `simd_prefix_exclusive_sum` |
| General integer, HIP | Unrolled shuffle-up tree + subtraction |
| Variable-size reservation | Multi-item local scan + warp scan of partials |
| Block-wide scan | Warp scan → LDS partials → single-warp scan of partials |

The existing binary path remains optimal for the dominant enqueue use case.  
Add a general `exclusive_scan` helper only when a kernel actually needs  
non-binary contributions.

## Recommendations

1. Keep the specialized binary ballot/popc path as the default for queue compaction.
2. Use the integer-sum specialization (exclusive = inclusive − original) whenever  
   the operator is addition.
3. On Metal prefer the native `simd_prefix_exclusive_sum` even for general integers.
4. On RDNA let the compiler emit DPP when possible; the explicit `__shfl_up_sync`  
   form is already near-optimal and portable.
5. Fully unroll the five-step tree; the compiler handles this reliably.
6. Profile only if a general scan appears in a hot inner loop; for N=32 it is  
   rarely the limiting factor.

## Summary

Warp-level scans on Wave32 / SIMD-32 are already extremely cheap.  

The highest-ROI optimizations are:
- Specializing the binary 0/1 case to ballot + popcount.
- Deriving exclusive results from inclusive results by subtraction for integer sums.
- Using platform-native primitives (`simd_prefix_exclusive_sum`, DPP-fused adds)  
  when available.

The basic Hillis–Steele tree plus these specializations covers virtually all  
needs of the persistent Delta-Stepping kernel. More elaborate algorithms  
(Sklansky, raking, multi-level LDS) become relevant only when scanning  
across an entire threadgroup or larger data sets.

The current abstraction in `wavefront.hpp` already embodies the best practical  
choice for the binary enqueue path. General-scan helpers can be added later  
if required.
