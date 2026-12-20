# Warp-Level Shuffle Optimizations

**Scope**: Cross-lane data movement inside a single wavefront (AMD Wave32) or  
SIMD group (Metal SIMD-32) using shuffle / DPP / permute primitives.  

**Already covered**:
- Binary ballot + popc and general exclusive scans (`SIMD_Prefix_Sum_Optimizations.md`,  
  `Shuffle_Tree_General_Scan.md`, `Warp_Level_Scan_Optimizations.md`)
- Block stealing and enqueue in `wavefront.hpp`

This note focuses on the underlying shuffle mechanisms, platform differences,  
and practical low-latency patterns beyond pure prefix sums.

## What a Warp Shuffle Is

A shuffle moves a 32-bit (or 64-bit) register value directly from one lane to  
another inside the same wavefront / SIMD group. No LDS or global memory is  
touched for the transfer itself.

Four common modes (names vary by platform):

| Mode | Direction | Typical use |
|------|-----------|-------------|
| idx / shuffle | Arbitrary source lane | Broadcast, gather |
| up | Lower lane index → higher | Inclusive/exclusive scans |
| down | Higher lane index → lower | Reductions (butterfly) |
| xor / bfly | Lane ^ mask | Butterfly reductions, swaps |

All are gather operations: each lane chooses which other lane’s register to read.

## Platform Characteristics

### Apple Metal (SIMD-32)

- **Primitives**: `simd_shuffle`, `simd_shuffle_up`, `simd_shuffle_down`,  
  `simd_shuffle_xor`, plus the higher-level `simd_prefix_exclusive_sum` / `simd_sum`.
- **Bandwidth**: ~256 B/cycle per core — higher than contemporary NVIDIA and AMD  
  parts. Manual shuffle trees are therefore inexpensive.
- **Fill variants**: `simd_shuffle_and_fill_up` / `_down` exist for older silicon  
  (M1/M2) to avoid garbage from inactive lanes. On M3/M4/M5 plain shuffles are clean.
- **Partial groups**: The runtime defines behavior only over active lanes.  
  Last SIMD group of a threadgroup is handled correctly by the hardware path.
- **Recommendation**: Prefer the native prefix/sum functions. Use explicit  
  shuffles only when you need a custom operator or a non-standard pattern.

### AMD RDNA (Wave32) / CDNA (Wave64)

Two hardware mechanisms exist:

1. **DPP (Data Parallel Primitives)**  
   Modifier on many VALU instructions that lets the instruction read a source  
   operand from another lane.  
   - Can be fused (`v_add_u32_dpp` instead of separate shuffle + add).  
   - Extremely low latency for regular patterns (row shifts of 1–15,  
     quad_perm, row_mirror, etc.).  
   - SCALE and recent LLVM can lower common `__shfl` patterns to DPP.  
   - Measurements (SCALE): DPP can be ~10× faster than a general bpermute path  
     when fusion is possible.

2. **`ds_bpermute` / `ds_permute`**  
   LDS-hardware-based cross-lane moves that do not actually write LDS.  
   - Arbitrary lane index.  
   - Higher latency than pure DPP; competes for LDS bandwidth.  
   - Fallback used by upstream LLVM for general `__shfl`.

**Practical advice on RDNA**:
- Regular power-of-two up/down shifts and XOR patterns are often lowered to DPP  
  automatically.
- Explicit `__shfl_up_sync` / `__shfl_xor_sync` remains portable and near-optimal  
  for most cases.
- Manual DPP is possible but non-portable and rarely worth the complexity for  
  a 5-step tree.

## Common Low-Latency Patterns

### 1. Broadcast (lane 0 → all)
```cpp
// Metal
T v = simd_broadcast_first(val);          // or simd_shuffle(val, 0)

// HIP
T v = __shfl_sync(mask, val, 0);
```
Used in the existing `steal_block` path.

### 2. Butterfly reduction (XOR)
```cpp
// 5-step reduction to lane 0 (width 32)
#pragma unroll
for (int offset = 16; offset > 0; offset >>= 1)
    val += __shfl_xor_sync(mask, val, offset);
```
Fewer dependency chains than a pure up-scan when only the total is needed.

### 3. Inclusive → exclusive by subtraction (integer)
Already used in `exclusive_scan`:
```cpp
uint exclusive = inclusive - original;
```
Saves one shuffle versus a pure up-shift of the inclusive result.

### 4. Multi-item packing
When a lane must reserve several slots, perform a small sequential scan  
locally, then a warp scan of the partials. Amortizes the shuffle cost.

### 5. Early-exit on zero total
```cpp
if (group_total == 0) return;   // skip the atomic entirely
```
Already recommended in the enqueue path.

## Cost Comparison (width 32)

| Operation | Approx. cost | Notes |
|-----------|--------------|-------|
| Native Metal prefix / sum | Hardware | Preferred on Apple |
| Binary ballot + popc | 1–2 ops | Optimal for 0/1 votes |
| Unrolled 5-step shuffle tree | ~5 shuffles | General integer |
| DPP-fused row shift | Lower | RDNA when compiler emits it |
| `ds_bpermute` | Higher | General fallback |
| LDS round-trip | Much higher | Avoid for pure wavefront work |

## Register Pressure and Divergence

- A pure 32-lane integer shuffle tree lives in a handful of registers.  
  Negligible compared with the rest of a Delta-Stepping kernel.
- Divergence: on HIP use `__shfl_*_sync` with the active mask. On Metal the  
  hardware path handles inactive lanes.
- Do not spill intermediate levels to LDS for a pure wavefront scan.

## Integration with Existing Abstraction

The current `wavefront.hpp` already uses the highest-ROI patterns:

- Binary enqueue → ballot + popc / native prefix (unchanged).
- General `exclusive_scan` → Metal native or HIP unrolled tree + subtract.
- `exclusive_scan_and_total` → same + native sum or last-lane broadcast.
- `steal_block` → leader atomic + broadcast.

No further shuffle micro-optimization is expected to move the needle for the  
PCB router. Further gains come from:
- Reducing how often nodes are deferred (settled bits, better Δ, ROI bitmaps).
- Hierarchical private / LDS queues if atomics remain hot.
- Not from making the 32-lane shuffle itself faster.

## Recommendations

1. Prefer platform-native primitives (`simd_prefix_exclusive_sum`, `simd_sum`,  
   ballot + popc) whenever they match the operation.
2. On RDNA let the compiler / SCALE emit DPP for regular patterns; explicit  
   `__shfl_*_sync` is already near-optimal and portable.
3. Use the inclusive-then-subtract trick for integer exclusive scans.
4. Fully unroll the five-step tree.
5. Keep the specialized binary path as the default for queue compaction.
6. Add general shuffle helpers only if a new kernel actually needs a  
   non-standard cross-lane pattern.

## Summary

Warp-level shuffles on Wave32 / SIMD-32 are already extremely cheap.  

The highest-ROI techniques are:
- Specializing the binary 0/1 case.
- Using native Metal prefix/sum functions.
- Letting RDNA compilers lower regular shuffles to DPP (with fusion).
- The inclusive-then-subtract specialization for integer exclusive results.

The existing abstraction and scan helpers already embody these choices.  
Further shuffle micro-optimization is low priority relative to reducing  
how often the scan/shuffle is invoked.
