# wavefront.hpp

Thin abstraction for the OrthoRoute-Metal-style SIMD/wavefront block-stealing
and compacted enqueue pattern, plus general exclusive scan helpers.

## Platforms
- **Metal** (Apple Silicon): uses `simd_is_first`, `simd_broadcast_first`,
  `simd_prefix_exclusive_sum`, `simd_sum`. Fixed width 32.
- **HIP** (RDNA/CDNA): uses `lane == 0`, `__shfl`, `__ballot_sync`, `__popcll`,
  `atomicAdd`. Width = `warpSize` (32 on RX 9700 XT, 64 on Instinct).

## Typical use inside a persistent kernel

```cpp
auto wf = Wavefront::this_wavefront();

while (true) {
    uint base = wf.steal_block(steal_index);
    uint idx  = base + wf.lane();
    if (idx >= current_size) break;

    uint node = frontier[idx];
    // ... process node, decide whether to defer ...

    wf.enqueue(next_frontier, next_size, node, should_defer);
}
```

### General exclusive scan (arbitrary integer contribution)

```cpp
uint off = wf.exclusive_scan(contribution);   // exclusive prefix of contribution

auto res = wf.exclusive_scan_and_total(contribution);
// res.exclusive  — exclusive prefix for this lane
// res.total      — sum of all contributions in the wavefront
```

- Metal: native `simd_prefix_exclusive_sum` + `simd_sum`
- HIP: unrolled Hillis–Steele inclusive scan + integer specialization  
  (`exclusive = inclusive - original`), total taken from last lane’s inclusive and broadcast


### Broadcast and butterfly reduction

```cpp
T v   = wf.broadcast(val, src_lane);     // value from any lane
uint s = wf.butterfly_reduce(val);       // XOR-style sum in every lane
```

- Metal: `simd_shuffle` / `simd_shuffle_xor`
- HIP: `__shfl_sync` / `__shfl_xor_sync`
- Works for both Wave32 and Wave64

The binary `enqueue` path remains the specialized, lower-latency form for 0/1 votes.
Use the general helpers only when a lane must contribute an arbitrary integer count.

Both the read-side (steal) and write-side (enqueue) perform exactly one
global atomic per wavefront/SIMD group, giving a 32× (or 64×) reduction
in contention.

The header is intentionally minimal so it can be included from Metal `.metal`
files and HIP `.hip`/`.cu` files without further dependencies.
