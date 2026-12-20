# HIP Wavefront Equivalents for OrthoRoute-Metal SIMD Block Stealing

**Target**: AMD RX 9700 XT (RDNA4, gfx1201)  
**Context**: Porting OrthoRoute-Metal’s persistent-thread + SIMD block-stealing pattern to HIP/ROCm.

## Critical Architecture Note: Wave Size on RDNA

| Platform              | Execution group | Size |
|-----------------------|-----------------|------|
| Apple Metal           | SIMD group      | 32   |
| NVIDIA CUDA           | Warp            | 32   |
| AMD RDNA (RX 9700 XT) | Wavefront       | **32** (Wave32) |
| AMD CDNA (Instinct)   | Wavefront       | 64   |

- On RDNA (gfx10+), HIP’s `warpSize` is **32**.
- HIP does **not** support a functional 64-thread wavefront on RDNA the way it does on CDNA.
- Always query `warpSize` at runtime or use the device property; do not hard-code 64.
- For the RX 9700 XT the practical steal size is therefore **32**, identical to Metal and CUDA.

## Primitive Mapping

| Metal                         | HIP equivalent                          | Notes |
|-------------------------------|-----------------------------------------|-------|
| `simd_is_first()`             | `lane_id == 0` (or `__lane_id() == 0`) | Lane 0 of the wavefront |
| `simd_broadcast_first(val)`   | `__shfl(val, 0)` or `__shfl_sync(mask, val, 0)` | Broadcast from lane 0 |
| `simd_prefix_exclusive_sum`   | Manual: `__ballot` + `__popc` + shuffles, or Cooperative Groups | No single intrinsic; easy to implement |
| `simd_sum`                    | Wavefront reduction (`__shfl_down` loop) or `__reduce_add_sync` | |
| Atomic on steal index         | `atomicAdd` / `atomic_fetch_add`        | Same pattern |

### HIP ballot / vote / shuffle (relevant signatures)

```cpp
unsigned long long __ballot(int predicate);          // 64-bit mask (lower 32 bits used on RDNA)
unsigned long long __activemask();
int __all(int predicate);
int __any(int predicate);

T __shfl(T var, int srcLane, int width = warpSize);
T __shfl_sync(unsigned long long mask, T var, int srcLane, int width = warpSize);
// + _up, _down, _xor variants
```

On RDNA the upper 32 bits of the 64-bit masks are unused.

## Direct Port of the Steal Loop (HIP)

```cpp
// Inside persistent kernel
const int W = warpSize;                    // 32 on RX 9700 XT
const unsigned long long mask = __activemask();
const int lane = threadIdx.x % W;

uint base_idx = 0;
if (lane == 0) {
    base_idx = atomicAdd(steal_index, W);  // or atomic_fetch_add
}
base_idx = __shfl_sync(mask, base_idx, 0); // broadcast from lane 0
const uint idx = base_idx + lane;

if (idx < current_frontier_size) {
    // load frontier[idx] and process (relax edges, etc.)
}
```

Contention reduction: **32×** (one atomic per wavefront of 32 threads).

## Write-Side Compaction (SIMD/Wavefront Enqueue)

Equivalent to OrthoRoute-Metal’s `simd_enqueue`:

```cpp
// wants_to_push is a per-lane bool
unsigned long long ballot = __ballot_sync(mask, wants_to_push);
uint group_total = __popc(ballot & ((1ull << W) - 1));  // lower W bits
uint local_offset = __popc(ballot & ((1ull << lane) - 1));

uint base = 0;
if (group_total > 0 && lane == 0) {
    base = atomicAdd(next_queue_size, group_total);
}
base = __shfl_sync(mask, base, 0);

if (wants_to_push) {
    next_frontier[base + local_offset] = node_id;
}
```

One atomic per wavefront for the entire deferred batch.

## Additional HIP / RDNA Considerations

- **Cooperative Groups**: `thread_block_tile<32>` or `coalesced_group` can wrap the same pattern more cleanly if desired.
- **LDS (shared memory)**: On RDNA, per-workgroup private queues staged in LDS are often profitable before flushing to global bags. Stronger leverage than on Apple Silicon in some cases.
- **Integer atomics**: Native and fast. Prefer integer fixed-point distances (same recommendation as Metal).
- **Persistent threads**: Same model works. Launch a grid that stays within the non-preemptible / occupancy limits of the GPU.
- **Software grid barrier**: Implement with atomic counters + spin (generation counter), identical in spirit to OrthoRoute-Metal.
- **rdna-fast**: The user’s existing ROCm nightly + rdna-fast patches can further improve occupancy and atomics; the wavefront pattern itself is orthogonal.

## Recommended Implementation Strategy

1. Parameterize the steal size on `warpSize` (will be 32 on the RX 9700 XT).
2. Keep the hot path (steal → process → conditional enqueue) identical between Metal and HIP.
3. Use a thin abstraction for the wavefront primitives so the rest of the Delta-Stepping / PathFinder logic is shared.
4. Start with the OrthoRoute-Metal-style 2-bucket (or simple multi-bucket) persistent kernel; the HIP port of the block-stealing pattern is nearly mechanical.

## Key Takeaway

On the RX 9700 XT the HIP wavefront equivalent of OrthoRoute-Metal’s SIMD block stealing is essentially a **1:1 mapping** because both use a 32-wide execution group. The contention reduction, memory access pattern, and integration with persistent Delta-Stepping remain the same. The only practical differences are the exact intrinsic names and the use of 64-bit masks (of which only the lower 32 bits matter).

This makes the OrthoRoute-Metal pattern an excellent shared foundation for both the Metal and HIP backends of the KiCad router.
