# DPP Instruction Patterns on RDNA

**Context**: Data Parallel Primitives (DPP) are a source-modifier feature on AMD GPUs  
that lets many VALU instructions read a register from another lane in the same  
wavefront. On RDNA (including the RX 9700 XT) they are the lowest-latency  
mechanism for restricted cross-lane communication.

DPP is **not** a separate instruction; it is a modifier that can be fused onto  
an arithmetic operation:

```text
v_add_u32_dpp vdst, vsrc0, vsrc1 row_shr:1
```

This performs both the row shift and the add in a single issue.

## Organization

Lanes are grouped into **rows of 16**:
- Wave32: 2 rows (lanes 0–15, 16–31)
- Wave64: 4 rows

Each row is further divided into **quads** (4 lanes) and **banks**.

## Core DPP Patterns

| Pattern | Control | Scope | Typical use |
|---------|---------|-------|-------------|
| `quad_perm:[a,b,c,d]` | 8-bit | Within each quad of 4 | Swaps, broadcasts inside quad |
| `row_shl:N` / `row_shr:N` | N = 1–15 | Within a 16-lane row | Scans, reductions |
| `row_ror:N` | N = 1–15 | Within a row | Rotations |
| `row_mirror` / `row_half_mirror` | — | Within a row | Reversals |
| `row_bcast:15` | — | Broadcast lane 15 of a row | Hierarchical scan |
| `wave_shl` / `wave_shr` | 1 lane | Full wavefront | Limited (older / CDNA) |
| `row_share` / `row_xmask` | — | Within row | Specific XOR-like patterns |

**bound_ctrl**: when set, out-of-bounds reads return 0 (useful for reductions).  
**row_mask** / **bank_mask**: selectively enable rows or banks.

## Classic Prefix-Sum Pattern (from AMD docs)

A full wavefront prefix sum can be expressed with a short sequence of fused adds:

```text
v_add_u32 v1, v0, v0 row_shr:1 bound_ctrl:1
v_add_u32 v1, v0, v1 row_shr:2 bound_ctrl:1
v_add_u32 v1, v0, v1 row_shr:3 bound_ctrl:1
v_add_u32 v1, v1, v1 row_shr:4 bank_mask:0xe
v_add_u32 v1, v1, v1 row_shr:8 bank_mask:0xc
v_add_u32 v1, v1, v1 row_bcast:15 row_mask:0xa
```

(The exact mask sequence varies; the important point is that each step is a  
single fused instruction.)

On modern RDNA the compiler (and especially SCALE) can often lower a clear  
unrolled `__shfl_up` + add tree to an equivalent fused DPP sequence.

## Mapping to High-Level Operations

| High-level need | Best DPP pattern | Notes |
|-----------------|------------------|-------|
| Exclusive scan (integer) | Series of `row_shr` + add | Matches the unrolled tree we already write |
| Pure reduction (sum) | Butterfly-style XOR + `row_shr` / `row_xmask` | Or let compiler fuse |
| Broadcast from lane 0 of a row | `quad_perm` or `row_share` | Very cheap inside a row |
| Neighbor exchange (±1) | `row_shr:1` or `wave_shr` | Single fused instruction |
| Quad-local rearrange | `quad_perm` | Zero extra cost when fused |
| Arbitrary lane | Fall back to `ds_bpermute` | Higher latency (LDS path) |

## Fusion Advantage

Because DPP is a source modifier:
- The shuffle and the subsequent arithmetic can be a single instruction.
- No separate move is required.
- On RDNA this is often an order of magnitude cheaper than a pure `ds_bpermute`  
  (which travels through the LDS path).

SCALE’s measurements claim ~10× improvement versus ordinary shuffles for matching  
patterns. Upstream LLVM increasingly pattern-matches simple cases as well.

## Relation to `wavefront.hpp`

The existing helpers already write the patterns the compiler likes:

```cpp
// Unrolled up-shuffle tree (exclusive_scan)
for (int offset = 1; offset < size; offset <<= 1) {
    uint other = __shfl_up_sync(mask, val, offset);
    if (lane >= offset)
        val += other;
}

// Butterfly reduction
for (int offset = size / 2; offset > 0; offset >>= 1)
    val += __shfl_xor_sync(mask, val, offset);
```

These constant power-of-two offsets are exactly what DPP promotion looks for.  
No manual DPP is required for the common cases.

## When DPP Beats Plain Shuffles

| Situation | Winner | Reason |
|-----------|--------|--------|
| Regular power-of-two shift + ALU | DPP (fused) | Single instruction, register-only |
| Arbitrary index | `ds_bpermute` | DPP cannot express it |
| Binary 0/1 vote | Ballot + popc | Even cheaper than DPP |
| Metal | Native `simd_*` | Different architecture |
| Wave64 on RDNA | DPP within halves | Full 64-lane coverage is weaker |

## Practical Recommendations

1. **Keep writing clear, fully unrolled power-of-two shuffle trees**.  
   This is the highest-ROI way to get DPP on RDNA.
2. **Prefer the specialized binary path** (`enqueue`) for 0/1 votes; it is  
   still cheaper than any DPP scan.
3. **Do not hand-write DPP** in the portable header. It is non-portable and  
   the compiler / SCALE already does a good job on the patterns we emit.
4. **Optional**: if a future hot loop is compiled with ordinary HIP and  
   inspection of the ISA shows `ds_bpermute` instead of DPP, consider  
   compiling that kernel with SCALE or a newer LLVM.
5. **Wave32 remains preferred**. DPP coverage and latency are best at width 32;  
   Wave64 on RDNA is dual-issue and has weaker cross-half patterns.

## Summary

DPP is the hardware mechanism that makes regular cross-lane arithmetic nearly  
free on RDNA. The patterns that matter for the persistent kernel (row shifts  
of 1/2/4/8, quad permutations, limited broadcasts) are exactly those that a  
clean unrolled shuffle tree produces.

The existing `wavefront.hpp` helpers already generate the right source patterns.  
Further gains from DPP will come from the compiler (or SCALE), not from  
additional hand-written DPP sequences.
