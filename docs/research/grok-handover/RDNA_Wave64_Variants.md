# RDNA Wave64 Variants

**Context**: Primary target is the RX 9700 XT (RDNA, native Wave32).  
Wave64 is supported on RDNA hardware but is the native mode on CDNA / Instinct  
and was the only mode on GCN. This note examines the differences and the  
implications for the persistent Delta-Stepping kernel and `wavefront.hpp`.

## Architecture Basics

| Mode | Lanes | Execution on RDNA | Native on |
|------|-------|-------------------|-----------|
| Wave32 | 32 | Single cycle per instruction | RDNA (consumer) |
| Wave64 | 64 | Two cycles (two Wave32 halves) | CDNA, GCN |

On RDNA a Wave64 instruction is executed as two Wave32 halves. If one half of  
the EXEC mask is zero, that half is skipped. Occupancy accounting treats a  
Wave64 as two Wave32 slots.

**Recent trends**:
- RDNA3/RDNA4 ray-tracing shaders in RADV moved from Wave64 to Wave32 for  
  lower latency (measurable gains in Cyberpunk, Wukong, Portal RTX).
- gfx1250 (next CDNA) drops Wave64 support entirely — Wave32 only.
- Dynamic VGPR allocation (RDNA4) is Wave32-only.
- WMMA matrix instructions exist in both widths, with different fragment  
  packing.

**Guidance**: On RDNA consumer parts (including RX 9700 XT) Wave32 is the  
preferred default for compute kernels that care about latency. Wave64 can  
still be useful for certain memory-bound or occupancy-sensitive cases, and  
is required for pure CDNA targets.

## Cross-Lane Primitives

### Ballot
- Wave32: `__ballot` returns `uint32_t` (32 bits).
- Wave64: `__ballot` returns `uint64_t` (64 bits).  
  Truncating to 32 bits silently drops lanes 32–63 (a common portability bug).

### Shuffle / `__shfl_*`
- On Wave64 the width argument must be 64 (or omitted when `warpSize == 64`).  
  Using a hard-coded width of 32 limits the shuffle to a logical half-wave.
- Offsets ≥ 32 on RDNA Wave64 have historically had incomplete support in some  
  paths (silent no-ops reported for certain `__shfl_xor` cases). Prefer  
  explicit full-width or logical-32 subgroups when targeting mixed platforms.
- `ds_bpermute` works for arbitrary indices in both modes; DPP is primarily  
  oriented around 16/32-lane patterns and is less advantageous for full  
  64-lane trees.

### Prefix scan / reduction
- A full 64-lane Hillis–Steele tree needs 6 steps (offsets 1, 2, 4, 8, 16, 32).  
  The 32-lane version needs 5.
- Butterfly XOR reductions also gain one extra stage.
- On RDNA the extra stage costs an additional cycle because Wave64 is already  
  dual-issue.
- Integer exclusive = inclusive − original still applies and saves one shuffle.

### DPP
- DPP row shifts and quad_perm operate within 16-lane rows or 32-lane halves.  
  Full 64-lane patterns usually fall back to `ds_bpermute` or multi-instruction  
  sequences.
- SCALE / LLVM DPP promotion is most effective for the regular power-of-two  
  shifts used in 32-lane scans. For 64-lane the benefit is smaller.

## Occupancy and Latency

| Factor | Wave32 | Wave64 |
|--------|--------|--------|
| Instruction latency (RDNA) | 1 cycle | 2 cycles |
| Scalar instruction amortization | Lower | Higher (one scalar for 64 lanes) |
| VGPR pressure | Higher per wave | Lower per wave (granularity) |
| L0 cache locality | Lower | Higher (more threads per CU) |
| Ramp-up after barriers | Faster | Slower |
| Dynamic VGPR (RDNA4) | Supported | Not supported |

For a latency-sensitive persistent kernel (Delta-Stepping with frequent  
atomics and early-outs) Wave32 is usually the better choice on RDNA.  
Wave64 can win when the kernel is heavily memory-bound or when occupancy  
is limited by other resources.

## Implications for `wavefront.hpp`

The existing abstraction already parameterizes on `warpSize`:

```cpp
static Wavefront this_wavefront() {
    return { threadIdx.x % warpSize, warpSize };
}
```

The exclusive-scan loop is written as:

```cpp
for (int offset = 1; offset < size; offset <<= 1) { ... }
```

This correctly expands to 5 steps on Wave32 and 6 steps on Wave64.  
The ballot path in `enqueue` already masks to the lower `size` bits.

### Required adjustments for robust Wave64 support

1. **Ballot width**  
   Use a 64-bit ballot and popcount on Wave64.  
   The current `__popcll` + mask is already correct when `size == 64`.

2. **Last-lane broadcast** (in `exclusive_scan_and_total`)  
   Already uses `size - 1`, so it works for both widths.

3. **Hard-coded 32**  
   Avoid any remaining hard-coded 32 in new helpers. Use `size` or a  
   compile-time constant that matches the compilation mode.

4. **Logical warps**  
   If a kernel must run on both modes, prefer explicit logical-32 subgroups  
   for the hot scan/enqueue path and only use full Wave64 when beneficial.

5. **Compilation flags**  
   Force Wave32 on RDNA with `-mno-wavefrontsize64` or the equivalent  
   target feature when latency is more important than occupancy.  
   Force Wave64 on CDNA with the opposite flag.

## Recommendations

1. **Primary target (RX 9700 XT)**: Stay with Wave32. The existing 5-step  
   tree, ballot + popc, and abstraction are already optimal.
2. **CDNA / Instinct support**: The parameterized loops already work.  
   Verify ballot width and any last-lane indexing; add a 6-step explicit  
   path only if profiling shows the compiler is not unrolling cleanly.
3. **Mixed builds**: Compile two variants or use a runtime `warpSize` check  
   for the rare cases where the optimal width differs. For the PCB router  
   the Wave32 path is sufficient.
4. **Future gfx1250+**: Wave64 disappears; the Wave32 path becomes the only  
   path.

## Summary

Wave64 on RDNA is a dual-issue mode that trades higher occupancy and better  
scalar amortization for higher instruction latency.  

For the persistent Delta-Stepping kernel the Wave32 path is the correct  
default on the RX 9700 XT. The existing `wavefront.hpp` already handles both  
widths correctly for the scan and enqueue primitives; the main practical  
difference is one extra shuffle step and a 64-bit ballot on Wave64.

No immediate code changes are required for the primary target. Wave64 support  
can be added later by simply compiling with the appropriate wavefront-size  
flag and verifying the ballot path.
