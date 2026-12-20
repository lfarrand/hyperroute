# LDS Bank Conflict Mitigation on RDNA

**Context**: Comprehensive exploration of techniques to eliminate or reduce LDS bank conflicts on RDNA (Wave32, 32 banks). Builds on `RDNA_LDS_Bank_Conflict_Optimization.md` and `Rocprof_Bank_Conflict_Counters.md`. Focus on practical applicability to persistent Delta-Stepping kernels (hierarchical queues, multi-item staging, edge packing, small shared tables).

## Fundamentals Recap

- 32 banks × 4 bytes.
- Bank = `(byte_address >> 2) & 31`.
- Conflict: multiple lanes access different addresses in the same bank in the same cycle.
- Broadcast (identical address) is free.
- Vector widths (`ds_read_b64`/`b128`) have different phase groups; conflicts are still reported by `SQ_LDS_BANK_CONFLICT`.
- Goal: **Bank Conflicts/Access ≤ 1.1**.

## Mitigation Techniques

### 1. Consecutive / Lane-ID Indexing (Zero Cost, Preferred)

```cpp
__shared__ uint32_t queue[64];
queue[lane_id] = value;               // perfectly conflict-free
uint32_t v = queue[lane_id];
```

Or after an exclusive scan:

```cpp
uint32_t offset = exclusive_scan(has_item);
if (has_item)
    buffer[base + offset] = item;     // consecutive → conflict-free
```

**Best for**: hierarchical private queues, bitmaps, per-lane staging, small tables.

### 2. Padding

```cpp
// Logical width 32 → physical width 33
__shared__ uint32_t tile[ROWS][33];
tile[row][col] = value;
```

- Breaks the period that maps to the same bank.
- Preserves constant vector offsets (good for `ds_read_b128` and VGPR reuse).
- Cost: typically 3–6 % extra LDS.
- Works well for modest 1-D and 2-D structures.

### 3. XOR Swizzle / Preshuffle (Zero Storage Overhead)

Simple form (sufficient for many RDNA cases):

```cpp
__device__ __forceinline__ uint32_t swizzle(uint32_t row, uint32_t col) {
    return col ^ (row & 31);
}
tile[row][swizzle(row, col)] = value;
```

CK-Tile multi-step style (for larger tiles):

```cpp
// K0' = K0 ^ (M % period)
// then unmerge/merge to new (M', K)
```

- Invertible → stores and loads stay consistent.
- No extra LDS.
- Preferred by CK-Tile, IREE, and modern compilers when LDS budget is tight.
- Slightly more address arithmetic; can increase VGPR pressure if offsets become non-constant.

**Empirical note**: On some RDNA3/4 WMMA paths, padding currently beats XOR on latency due to compiler scheduling; for ordinary scalar/vector LDS the XOR form is highly effective.

### 4. Phase-Aware Access Design

RDNA divides wavefront LDS access into phases (especially for wider vectors). Design so that within each phase group lanes hit distinct banks.

- Prefer consecutive 32-bit or 128-bit accesses.
- For `ds_read_b128` on RDNA3/4, certain 8-lane groupings are conflict-free when addresses are consecutive or properly swizzled.
- Avoid pure power-of-two strides.

### 5. Layout Transforms (SoA, Morton, etc.)

- **Struct-of-Arrays** over Array-of-Structs when many lanes read the same field.
- Morton/Z-order can help 2-D locality + bank distribution (complementary to XOR).
- Keep total LDS well under the 64 KB usable limit to preserve occupancy.

### 6. Software Workarounds

- Split a conflicting access into multiple conflict-free phases (manual waterfall). Rarely needed if padding/XOR is applied.
- Use pure wavefront primitives (`wavefront.hpp` helpers) whenever possible — they bypass LDS entirely.
- For very small shared state, broadcast via shuffle instead of LDS.

## Decision Matrix

| Structure | Recommended | Why | Alternative |
|-----------|-------------|-----|-------------|
| Hierarchical private queue | Lane-id / consecutive | Already conflict-free, minimal size | — |
| Multi-item edge staging (≤ 4–8 per lane) | Consecutive after scan or simple XOR | Low overhead | Padding |
| Shared ROI / settled bitmap | Lane-id or consecutive | Broadcast free | Padding |
| Larger 2-D node/edge tiles | XOR swizzle | Zero capacity cost | Padding if code simplicity critical |
| Block reduction | Sequential “tid < stride” or pad | Already low conflict | XOR if 2-D |

## Concrete Patterns for the Autorouter

### Hierarchical Queue

```cpp
constexpr int QSIZE = 64;
__shared__ uint32_t queue[QSIZE];
__shared__ uint32_t head, tail;

uint32_t base = atomicAdd(&tail, n);
if (lane < n)
    queue[(base + lane) & (QSIZE - 1)] = items[lane];
__syncthreads();
```

### Multi-Item Staging

```cpp
// Option A: consecutive (preferred)
uint32_t off = exclusive_scan_and_total(has_edge);
if (has_edge)
    staging[off] = edge;

// Option B: XOR if 2-D layout required
staging[row][col ^ (row & 31)] = edge;
```

### Small Shared Table

```cpp
__shared__ uint32_t thresholds[32];
thresholds[lane] = compute(lane);
__syncthreads();
uint32_t t = thresholds[lane];   // or broadcast
```

## Validation Workflow

1. Introduce LDS structure with the simplest conflict-free layout (consecutive or +1 pad).
2. Profile with `rocprofv3 --pmc SQ_LDS_BANK_CONFLICT SQ_LDS_IDX_ACTIVE` or `rocprof-compute -b lds`.
3. Target Bank Conflicts/Access ≤ 1.1.
4. If still high, switch to XOR.
5. Re-measure wall-clock time (register pressure or occupancy loss can offset gains).
6. Prefer CU mode for small workgroups so each wave stays on its local 64 KB half.

## Recommendations for This Project

1. **Default**: stay inside pure wavefront primitives. Zero LDS → zero bank conflicts.
2. When LDS is required:
   - Start with consecutive / lane-id indexing or simple +1 padding.
   - Move to XOR only when the 64 KB budget becomes the limiter.
3. Always `__syncthreads()` after cooperative writes.
4. Keep total LDS modest (≤ 16–32 KB) to protect occupancy.
5. Profile every new LDS structure; do not assume.

## Summary

On RDNA Wave32 the practical mitigation toolkit is:

- Consecutive / lane-id indexing (best, zero cost)
- Simple padding (+1)
- XOR swizzle (zero storage, higher arithmetic)

For hierarchical queues and modest staging buffers used by a persistent Delta-Stepping kernel, consecutive layouts are usually sufficient and conflict-free. Larger 2-D tiles benefit from XOR. The current zero-LDS hot path remains optimal; these techniques apply only when cross-wavefront shared state is introduced.

**Sources**: CK-Tile / Composable Kernel LDS documentation (XOR preshuffle, bank conflicts), ROCm blogs on LDS optimization, IREE XOR vs padding studies, empirical amd-shark-ai LDS phase measurements, RDNA Performance Guide.
