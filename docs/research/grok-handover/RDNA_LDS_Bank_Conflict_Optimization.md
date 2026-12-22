# Optimizing RDNA LDS Bank Conflicts

**Context**: Practical techniques for eliminating or reducing LDS bank conflicts on RDNA (Wave32, 32 banks). Complements `LDS_Usage_on_RDNA.md`. Target use cases in the persistent Delta-Stepping kernel: hierarchical queues, multi-item staging buffers, degree-aware edge packing, and any small shared tables.

## Bank Mapping Recap (RDNA Wave32)

- 32 banks, 4 bytes each.
- Bank = `(byte_address >> 2) & 31`.
- Conflict: multiple lanes access *different* addresses in the same bank in the same cycle.
- Broadcast (identical address) is free.
- Empirical phase groups on RDNA3/4 confirm 32-bank behavior for `ds_read_b32`/`b64`/`b128`.

A 32-way conflict serializes the access into 32 cycles instead of 1. Even 2–4-way conflicts are expensive.

## Technique 1: Padding (Simplest)

Add one (or more) dummy elements so that the row stride is not a multiple of 32.

```cpp
// Conflict-prone (stride 32 dwords)
__shared__ uint32_t tile[ROWS][32];

// Conflict-free for column reads
__shared__ uint32_t tile[ROWS][33];   // +1 padding
```

- Pros: trivial, preserves constant vector offsets (good for vector loads), compiler-friendly.
- Cons: wastes LDS (typically 3–6 % for modest padding).
- Best when: LDS budget is not tight and the access pattern is regular.

**Rule of thumb**: if the logical stride in dwords is divisible by 32, add 1.

## Technique 2: XOR Swizzle / Preshuffle (Zero Storage Overhead)

Permute the column index with the row index so that consecutive rows hit different banks.

Classic 2-D form (32-bank friendly):

```cpp
// Logical (row, col) → physical address
__device__ __forceinline__ uint32_t swizzle_addr(uint32_t row, uint32_t col, uint32_t cols) {
    // Simple XOR that works for power-of-two or near power-of-two widths
    return (row * cols + (col ^ (row & 31))) * sizeof(uint32_t);
}

// Or the CK-Tile style for wider tiles
// K0' = K0 ^ (M % period)
```

- Pros: no extra LDS, full bandwidth, invertible.
- Cons: slightly more address arithmetic; can increase VGPR pressure if offsets become non-constant.
- Best when: LDS is scarce or the working set is large relative to the 64 KB limit.

**CK-Tile / Composable Kernel** uses multi-step XOR coordinate transforms exactly for this purpose and reports conflict-free GEMM tiles with zero padding.

## Technique 3: Layout Choices

| Pattern | Conflict risk | Fix |
|---------|---------------|-----|
| Row-major, column-wise read | High (stride = width) | Pad or XOR |
| Column-major, row-wise read | High | Pad or XOR |
| Consecutive 32-element vectors | Low | Prefer this |
| Stride = 32, 64, … | Worst | Must pad or swizzle |
| Broadcast (same address) | None | Free |

Prefer **struct-of-arrays** or carefully padded arrays over array-of-structs when many lanes access the same field.

## Technique 4: Access Pattern Design

- Prefer 32-element (or 16-element) aligned vector loads (`ds_read_b128` etc.).
- When a wavefront cooperatively fills a buffer, have each lane write a consecutive slot: `lds[lane_id] = ...`.
- For multi-wavefront staging, use a per-wave offset that is a multiple of 32 dwords so waves do not collide.

## Concrete Patterns for the Persistent Kernel

### 1. Hierarchical Private Queue (small ring buffer)

```cpp
// Conflict-free ring of 64 slots (two full waves)
constexpr int QSIZE = 64;
__shared__ uint32_t queue[QSIZE];          // consecutive → no conflict on sequential fill
__shared__ uint32_t head, tail;

// Wavefront-cooperative push of N items (N ≤ 32)
uint32_t base = atomicAdd(&tail, N);
for (int i = 0; i < N; i += 32) {
    if (lane + i < N)
        queue[(base + lane + i) & (QSIZE - 1)] = items[i];
}
__syncthreads();
```

Because the stores are consecutive, they hit distinct banks.

### 2. Multi-item Staging / Edge Packing

```cpp
// Temporary buffer for high-degree node expansion
// Pad to avoid column conflicts when later reading by wave
constexpr int MAX_EDGES = 128;
__shared__ uint32_t edges[MAX_EDGES + 1];   // +1 padding if needed

// Cooperative fill
uint32_t offset = exclusive_scan_and_total(has_edge);
if (has_edge)
    edges[offset + lane] = edge_id;
__syncthreads();
```

### 3. Compact Bitmap / Settled Filter

A 1-bit-per-node bitmap of a few hundred entries fits easily and is usually accessed with consecutive or power-of-two strides. If the access becomes strided by 32, apply the XOR or pad.

### 4. Small Shared Table (e.g. bucket thresholds)

```cpp
__shared__ uint32_t thresholds[32];   // exactly one bank per lane → perfect
thresholds[lane] = compute(lane);
__syncthreads();
uint32_t my_thresh = thresholds[lane];  // broadcast or direct, no conflict
```

## When to Apply Which Technique

| Situation | Preferred technique | Why |
|-----------|---------------------|-----|
| Small fixed-size buffer (≤ a few hundred dwords) | Consecutive layout or +1 pad | Simple, zero or negligible waste |
| Large 2-D tile that must stay under 64 KB | XOR swizzle | Zero storage overhead |
| High occupancy required | Minimize LDS first; then XOR | Occupancy > minor arithmetic |
| Vectorized loads important | Padding | Keeps constant offsets |
| Pure wavefront communication | **Do not use LDS** | Existing `wavefront.hpp` helpers are faster |

## Profiling

On ROCm use `rocprof` / `rocprofiler-compute` and look at:

- LDS Bank Conflict Rate
- Bank Conflicts/Access
- LDS Latency

A sudden rise in these counters after adding an LDS structure is the signal to pad or swizzle.

## Recommendations for This Project

1. **Default**: stay inside wavefront primitives. Only introduce LDS when a clear cross-wavefront need appears.
2. When LDS is required, start with consecutive or +1-padded layouts. They are sufficient for queues, staging buffers, and small tables.
3. Reserve XOR swizzle for larger 2-D structures where the 64 KB budget is tight.
4. Always `__syncthreads()` after cooperative writes before any other wave reads.
5. Prefer CU mode for small workgroups so each wave stays on its local 64 KB half.
6. Measure. A conflict-free layout that increases register pressure or occupancy loss can still be a net loss.

## Summary

On RDNA Wave32 (32 banks) the two practical tools are **padding** (simplest) and **XOR swizzle** (zero storage). Consecutive layouts are free. For the persistent Delta-Stepping kernel the highest-value uses of LDS are small hierarchical queues and temporary edge-packing buffers; both can be made conflict-free with consecutive stores or a single pad element. Larger tiles should use XOR. In all cases prefer the pure wavefront path unless cross-wavefront sharing is required.

**Sources**: Composable Kernel / CK-Tile LDS bank-conflict documentation, ROCm blogs on XOR swizzle, empirical amd-shark-ai LDS measurements, RDNA Performance Guide (GPUOpen), Chips and Cheese RDNA3 microbenchmarks.
