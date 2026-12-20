# LDS Usage on RDNA

**Context**: Local Data Share (LDS) is AMD’s workgroup-scoped on-chip scratchpad (HIP `__shared__`, CUDA shared memory equivalent). This note covers RDNA-specific organization, capacity limits, banking, latency, and the practical implications for the persistent-thread Delta-Stepping kernel on Wave32 RDNA (RX 9700 XT and similar).

## Capacity and Organization

| Item | RDNA 1/2/3/4 (incl. RX 9700 XT / RDNA4) |
|------|-----------------------------------------|
| Physical LDS per WGP | **128 KB** (two 64 KB blocks, one affiliated with each CU) |
| Usable / addressable per workgroup | **64 KB** hard limit (both CU and WGP modes) |
| Allocation granularity | 1 KB (or 64 dwords) blocks |
| Banks | 32 banks per 64 KB block (empirical Wave32 measurements); overall often described as 64 banks |
| Peak bandwidth (conflict-free) | Can service a full Wave32 load/store every cycle |
| Latency | Very low; RDNA3 improved substantially over RDNA2 (Chips and Cheese measurements) |

**Key ISA statements** (RDNA2/3 ISA reference guides):

- “The AMD RDNA processors use a 128 kB local data share (LDS) memory for each WGP.”
- “A single workgroup may allocate up to 64kB of LDS space.”
- “Internally LDS is composed of two blocks of memory of 64kB each. Each one of these two blocks is affiliated with one CU.”

HIP compiler enforces the 64 KB limit (`local memory ... exceeds limit (65536)`). The extra physical capacity is used to increase occupancy (more concurrent workgroups per WGP), not to give any single workgroup more than 64 KB.

### CU Mode vs WGP Mode

| Mode | LDS view | Wave placement | Sharing | Notes |
|------|----------|----------------|---------|-------|
| **CU mode** | Split into two independent 64 KB halves | All waves of a workgroup stay on one CU (2× SIMD32) | Limited to one half | Can offer higher effective bandwidth (halves run in parallel). Preferred when no cross-CU sharing is needed. |
| **WGP mode** | Single contiguous 128 KB address space | Waves may be distributed across both CUs (4× SIMD32) | Full sharing within the workgroup’s 64 KB allocation | More flexible; some access patterns may see slightly higher latency to the “far” half. |

A workgroup is still limited to 64 KB in either mode. The modes can coexist on the same WGP (different workgroups in different modes).

## Banking and Conflicts

Empirical measurements (amd-shark-ai LDS harness on RDNA3 W7900 / RDNA4 RX 9070 XT, Wave32):

- Measured bank count: **32**.
- `ds_read_b32`: phases align with T0–T31 (full wavefront).
- Wider loads (`b64`, `b128`) show multi-phase behavior consistent with 32-bank organization.

**Conflict rules**:
- Bank = `(byte_address / 4) % 32` (for the common 32-bank view).
- Multiple lanes accessing *different* addresses that map to the same bank in the same cycle → conflict → serialized.
- Multiple lanes reading the *exact same address* → broadcast, no conflict.
- 64-bit or 128-bit accesses occupy multiple banks or phases.

**Avoidance**:
- Pad rows by 1 element when the natural stride is a multiple of 32.
- XOR swizzle (index ^= index >> n) for conflict-free column or diagonal access without extra storage.
- Prefer consecutive or 32-element-aligned layouts.
- Align 32-bit accesses; LDS atomics generally require natural alignment.

RDNA LDS has dedicated integer atomic units (ISA notes 64 of them) that allow concurrent atomics across banks.

## Latency and Performance Characteristics

- RDNA3 LDS latency is markedly better than RDNA2 and overtook the previous Nvidia shared-memory advantage in microbenchmarks (Chips and Cheese).
- Useful for ray-tracing stack storage and other latency-sensitive structures.
- Still higher latency than pure register-to-register wavefront shuffles / DPP.
- Occupancy impact: high LDS usage reduces the number of concurrent workgroups per WGP. For a persistent kernel this is usually undesirable.

## When LDS Is Useful vs Wavefront Primitives

| Need | Prefer | Reason |
|------|--------|--------|
| Communication inside one wavefront | DPP / `__shfl_*` / ballot / `exclusive_scan*` | Zero LDS, lowest latency, no occupancy cost |
| Cross-wavefront inside a workgroup | LDS + `__syncthreads()` | Only practical mechanism |
| Hierarchical private queues / frontiers | Small LDS buffer | Workgroup-level staging without global atomics |
| Degree-aware cooperative packing | LDS temporary buffers | Multiple waves expand a high-degree node |
| Software-managed hot-data cache | LDS | Predictable reuse |
| Pure reduction / scan of a few values | Wavefront primitives | Already implemented in `wavefront.hpp` |

On RDNA Wave32 the wavefront path is exceptionally cheap. LDS should be reserved for genuine cross-wavefront needs.

## Implications for the Persistent Delta-Stepping Kernel

The current design (see `wavefront.hpp`) keeps all hot-path communication inside a single wavefront:

- `steal_block` — one atomic + broadcast
- `enqueue` — ballot + popc + one atomic
- `exclusive_scan` / `exclusive_scan_and_total` / `butterfly_reduce` — pure register shuffles

This is the latency-optimal design on RDNA Wave32. LDS becomes relevant only if the algorithm evolves to multi-wavefront cooperation:

1. **Workgroup-level hierarchical queues**  
   Multiple wavefronts share a private frontier or reservation area. Small LDS ring buffer + workgroup barrier.

2. **Degree-aware cooperative packing**  
   Several wavefronts cooperate to expand a high-degree node. Temporary edge list or compacted offsets live in LDS.

3. **Cross-wavefront settled-bit / ROI filtering**  
   Compact bitmap in LDS can be faster than repeated global atomics when the working set is small and reused inside the workgroup.

### Practical guidelines if LDS is introduced

- Keep allocations small (a few KB). Occupancy matters for a persistent kernel; 64 KB is the absolute ceiling, not a target.
- Use 32-bit (or naturally aligned wider) accesses and explicitly avoid bank conflicts.
- Prefer CU mode when the workgroup is small and all waves can stay on one CU.
- Always pair LDS writes with a workgroup barrier (`__syncthreads()` / `__barrier`) before any cross-wavefront read.
- Do **not** use LDS for pure wavefront scans or reductions — the existing helpers are already faster and cheaper.
- On RDNA the combination of excellent wavefront primitives + low-but-still-higher LDS latency means most graph algorithms should minimize LDS rather than maximize it.

## Comparison

| Aspect | Wavefront primitives | LDS |
|--------|----------------------|-----|
| Latency | Lowest | Low but higher |
| Scope | One wavefront | Whole workgroup (≤64 KB) |
| Bank conflicts | None | Possible (must manage) |
| Occupancy cost | None | Reduces concurrent workgroups |
| Best for | Steal, enqueue, scans, reductions | Cross-wavefront staging, hierarchical queues |

## Recommendations

1. **Stay on the pure wavefront path** for the current persistent kernel. It is the latency-optimal design on RDNA Wave32.
2. Introduce LDS only when a concrete cross-wavefront pattern appears (hierarchical private queues, multi-wavefront edge packing, shared bitmaps).
3. When LDS is used, keep it small, conflict-free, barrier-protected, and prefer CU mode if possible.
4. Treat 64 KB as a scarce resource; the extra physical 128 KB capacity is for occupancy, not for larger single-workgroup allocations.
5. Empirical 32-bank organization on Wave32 RDNA should guide layout decisions.

## Summary

RDNA provides a 128 KB physical LDS per WGP with a hard **64 KB** limit per workgroup, 32-bank organization (Wave32), very low latency (improved in RDNA3+), and dedicated atomic units. It is excellent for true workgroup-level sharing.  

For the persistent Delta-Stepping kernel the preferred design remains entirely inside wavefront primitives (DPP, shuffles, ballot, scans). LDS should be introduced only for specific cross-wavefront needs, kept small, and carefully laid out to avoid bank conflicts and occupancy loss.

**Sources**: RDNA2/3 ISA reference guides (GPUOpen / AMD), Chips and Cheese RDNA3 microbenchmarks, amd-shark-ai empirical LDS bank measurements, ROCm/HIP compiler behavior, LLVM AMDGPU LDS occupancy modeling.
