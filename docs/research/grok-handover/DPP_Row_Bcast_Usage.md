# DPP row_bcast Usage

**Context**: Focused look at the DPP `row_bcast` patterns (`row_bcast:15` and  
`row_bcast:31`) and their relevance to scans and reductions on RDNA.

## What row_bcast Does

| Pattern | Encoding | Behavior |
|---------|----------|----------|
| `row_bcast:15` | 0x142 | Broadcasts lane 15 of each 16-lane row to all lanes of the **next** row. Row 0 is unaffected. |
| `row_bcast:31` | 0x143 | Broadcasts lane 31 to all lanes in rows 2 and 3. Rows 0 and 1 are unaffected. |

These are used in classic GCN-style hierarchical reductions:

1. Reduce each 16-lane row down to its lane 15 (using `row_shr` 8/4/2/1).
2. `row_bcast:15` propagates that partial to the next row.
3. `row_bcast:31` finishes the cross-row step so the final total ends up in the highest lane(s).

Typical control masks:
- `row_mask:0xa` (0b1010) for `row_bcast:15`
- `row_mask:0xc` (0b1100) for `row_bcast:31`

## Availability

| Architecture | row_bcast support |
|--------------|-------------------|
| GCN (gfx8/gfx9) | Full |
| CDNA / Instinct | Full |
| RDNA (gfx10+) | **Not available** (or confined to a single row) |

On RDNA, all DPP operations are confined to a single 16-lane row. Cross-row  
movement requires other instructions (`v_permlane*`, `ds_bpermute`, or LDS).

This is why older MIOpen / atomic-optimizer code that emits  
`row_bcast:15` / `row_bcast:31` fails to compile on gfx10+ and must fall back  
to permlane or LDS.

## Classic Sequence (GCN / CDNA only)

```text
; Reduce inside each 16-lane row
v_add_u32 v1, v1, v1 row_shr:8 ...
v_add_u32 v1, v1, v1 row_shr:4 ...
v_add_u32 v1, v1, v1 row_shr:2 ...
v_add_u32 v1, v1, v1 row_shr:1 ...

; Propagate across rows
v_add_u32 v1, v1, v1 row_bcast:15 row_mask:0xa
v_add_u32 v1, v1, v1 row_bcast:31 row_mask:0xc
```

On RDNA the last two instructions are illegal. The equivalent is:

```text
; After row-local reduction
v_permlanex16_b32 ...   ; or
ds_bpermute_b32 ...     ; or a small LDS round-trip
```

## Relevance to the KiCad Router (RX 9700 XT)

- Primary target is RDNA Wave32.
- `row_bcast` is **not available**.
- The existing unrolled `__shfl` trees already cover the full 32 lanes  
  (including the cross-row step at offset 16) via ordinary shuffles that  
  the compiler can lower to `ds_bpermute` or fused row-local DPP where possible.
- Adding explicit `row_bcast` would be a compile error on the target hardware.

### Wave32 vs Wave64 on RDNA
- Wave32 has only two rows. The single cross-row step (offset 16) is cheap  
  with a normal shuffle.
- Wave64 has four rows and would have needed both `row_bcast:15` and  
  `row_bcast:31` on older hardware. On RDNA those patterns do not exist,  
  so the cost of a full 64-lane reduction is higher — another reason the  
  earlier analysis preferred Wave32.

## Practical Recommendations

1. **Do not emit `row_bcast`** in any HIP code that targets RDNA. It will not  
   compile.
2. Keep the portable unrolled shuffle trees in `wavefront.hpp`. They work  
   correctly on both Wave32 and Wave64 and let the compiler choose the best  
   available instruction (`row_shr` DPP for the intra-row steps,  
   `ds_bpermute` or permlane for the cross-row step).
3. If a future pure-CDNA target is added, `row_bcast` becomes attractive for  
   reductions, but that is outside the current scope.
4. For pure reductions on RDNA, the existing `butterfly_reduce` (XOR style)  
   is already a good candidate for the compiler’s DPP promotion of the  
   intra-row portion.

## Summary

`row_bcast:15` and `row_bcast:31` are the classic GCN/CDNA mechanism for  
propagating a row-local reduction result to the next row(s).  

They are **not available on RDNA**. On the RX 9700 XT the equivalent  
cross-row communication is performed by ordinary shuffles (lowered to  
`ds_bpermute` or permlane). The current abstraction already does the right  
thing; no special `row_bcast` path is required or desirable.
