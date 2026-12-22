# Analyzing Rocprof Bank Conflict Counters (RDNA / ROCm)

**Context**: Practical guide to measuring and interpreting LDS bank conflicts with `rocprof` / `rocprofv3` / `rocprofiler-compute` on RDNA (RX 9700 XT and similar). Complements `RDNA_LDS_Bank_Conflict_Optimization.md` and `LDS_Usage_on_RDNA.md`.

## Key Hardware Counters

| Counter / Metric | Meaning | Ideal value |
|------------------|---------|-------------|
| `SQ_LDS_BANK_CONFLICT` | Cycles the LDS is stalled by bank conflicts | Near 0 |
| `SQ_LDS_IDX_ACTIVE` | Cycles LDS is active for indexed operations | — |
| `SQ_LDS_ADDR_CONFLICT` | Address conflicts (same-address broadcast cases; usually free) | Near 0 |
| **Bank Conflicts/Access** | `SQ_LDS_BANK_CONFLICT / (SQ_LDS_IDX_ACTIVE − SQ_LDS_BANK_CONFLICT)` | ≈ 1.0 (or lower) |
| **Bank Conflict Rate** | Percentage of LDS cycles lost to conflicts | < 1–2 % |
| `LDSBankConflict` (legacy rocprof) | Percentage of GPU time LDS is stalled by bank conflicts | Near 0 % |

**Conflicts/Access ≈ 1.0** means essentially conflict-free.  
Values of 2–4 already indicate noticeable serialization. Values >> 8 are severe.

## How to Collect

### Lightweight (rocprofv3)

```bash
# Classic named counters
rocprofv3 --pmc SQ_LDS_BANK_CONFLICT SQ_LDS_IDX_ACTIVE SQ_LDS_ADDR_CONFLICT \
          -o lds_conflicts.csv -- ./your_kernel_app

# Or the older rocprof
rocprof --stats -i input.txt ./your_kernel_app
# where input.txt contains: SQ_LDS_BANK_CONFLICT
```

### Full analysis (rocprofiler-compute)

```bash
# Collect LDS block (includes bank-conflict metrics)
rocprof-compute profile -b lds --name my_kernel_run -- ./your_kernel_app

# Analyze
rocprof-compute analyze --path workloads/my_kernel_run/<gpu> -k <kernel_id> -b lds
```

Look in the LDS section for:

- Bank Conflict Rate
- Bank Conflicts/Access
- LDS Utilization
- Index Accesses

## Interpretation Guidelines

| Bank Conflicts/Access | Severity | Action |
|-----------------------|----------|--------|
| ≤ 1.05 | Excellent | No change needed |
| 1.1 – 1.5 | Mild | Optional cleanup |
| 1.5 – 4.0 | Noticeable | Apply padding or XOR |
| > 4.0 | Severe | Must fix (32-way conflicts possible) |

Also watch:

- High `SQ_LDS_BANK_CONFLICT` relative to total kernel cycles → LDS is on the critical path.
- High LDS Utilization + high Bank Conflict Rate → the unit is busy *and* inefficient.
- Near-zero Bank Conflict Rate after a layout change → the optimization worked.

## Common Patterns Observed in Practice

- **Stride = 32 (or multiple of 32)** → classic 32-way conflict. Padding by +1 or XOR immediately drops the counter to ~1.0.
- **Consecutive lane-id indexing** (`queue[lane]`) → counter stays near zero.
- **Broadcast (all lanes same address)** → `SQ_LDS_ADDR_CONFLICT` may rise slightly; this is usually free and does not stall.
- **Vector loads (`ds_read_b64` / `b128`)** → different phase groups; still report through the same counters. Conflicts inside a phase still increment `SQ_LDS_BANK_CONFLICT`.

## Workflow for the Autorouter Kernels

1. Keep the hot path zero-LDS (current `wavefront.hpp` helpers). No counters to worry about.
2. When you add any LDS structure (hierarchical queue, edge staging buffer, etc.):
   - Profile once with the counters above.
   - If Bank Conflicts/Access > 1.2, apply the techniques from `RDNA_LDS_Bank_Conflict_Optimization.md` (consecutive layout, +1 pad, or XOR).
   - Re-profile. Target ≤ 1.1.
3. Compare before/after in rocprofiler-compute’s baseline comparison view.
4. Optional deep dive: `rocprofv3 --att` + ROCprof Compute Viewer if you need cycle-level confirmation of which instruction is stalling.

## Quick Sanity Check Kernel (optional)

```cpp
// Bad: 32-way conflict
__shared__ uint bad[32];
bad[lane * 32] = lane;          // all hit bank 0

// Good: conflict-free
__shared__ uint good[32];
good[lane] = lane;
```

Profile both; the first will show high `SQ_LDS_BANK_CONFLICT`, the second near zero.

## Recommendations

- Treat **Bank Conflicts/Access ≤ 1.1** as the practical goal for any LDS we introduce.
- Prefer rocprofiler-compute’s LDS block for routine checks; drop to raw `rocprofv3 --pmc` for quick A/B tests.
- Because our primary path remains pure wavefront primitives, these counters only become relevant once cross-wavefront LDS structures are added.
- Always pair counter data with wall-clock kernel time — a zero-conflict layout that spills registers or lowers occupancy can still be slower.

## Summary

The essential counters are `SQ_LDS_BANK_CONFLICT` and the derived **Bank Conflicts/Access** metric. Values close to 1.0 indicate a healthy layout. On RDNA these counters are reliable for both scalar and vector LDS accesses. Use them to validate the padding and XOR techniques already documented; the current zero-LDS hot path needs no measurement.

**Sources**: ROCm Compute Profiler LDS documentation, rocprofiler metric definitions, CK-Tile / Composable Kernel bank-conflict guidance, empirical ROCm community usage.
