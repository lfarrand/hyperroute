# Exact occupancy value equality on earlier video negotiation snapshots

Checking exact `(count_, count_m_)` occupancy values instead of tile-stamp versions recovers 462–497 additional early-issuable selected negotiation windows, but still misses every half-negotiation and whole-video target at scalar worker speed. Even granting unlimited scalar-speed workers, private application of the current batch’s rip-ups, exact cell-by-cell comparison strictly inside each window’s read-grown bounding box `[x0..x1] × [y0..y1]` across all four layers, and unconstrained same-pass lookahead, negotiation needs at least **46.224–49.769 s** across the six StudyPC reference clocks. The six half-negotiation targets are 36.796–39.622 s. The corresponding whole-process floors are **60.870–65.070 s**, still 18.873–23.073 s over 41.997 s with every non-negotiation selected suffix instantaneous. [All 19,225 negotiation windows](seed_negotiation_values_windows.csv) · [Horizon counts](seed_negotiation_values_horizons.csv) · [Six-trial deadline floors](seed_negotiation_values_deadlines.csv) · [Tile-stamp baseline](seed_negotiation_issue.md)

| Original clock | Negotiation target (s) | Tile-stamp floor (s) | Exact whole-tile value floor (s) | Exact clipped-box cell floor (s) | Whole floor, clipped-box & other suffixes free (s) |
|---|---:|---:|---:|---:|---:|
| HIP 1 | 39.414 | 51.180 | 49.457 | 49.383 | 65.070 |
| CPU 1 | 39.164 | 50.884 | 49.176 | 49.103 | 64.310 |
| CPU 2 | 39.622 | 51.583 | 49.844 | 49.769 | 65.004 |
| HIP 2 | 37.779 | 49.107 | 47.460 | 47.389 | 61.829 |
| HIP 3 | 37.211 | 48.378 | 46.718 | 46.647 | 60.870 |
| CPU 3 | 36.796 | 47.928 | 46.300 | 46.224 | 61.127 |

All rows above use private current-batch rip-ups, per-window snapshot selection, unlimited scalar-speed workers and full same-pass lookahead (`H = pass`; `H = 14` is identical to three decimal places for whole-tile values and differs by at most 0.003 s for clipped-box cells).

## Value restoration across horizons

Across all 19,225 negotiation windows (6,276 selected) in 2,619 batches over 15 passes, tile-stamp invalidation (`priv_stamp`) admitted 1,867 selected windows (`11.296–12.072 s` exclusive suffix time) at lead `H >= 1`. Comparing exact interned 8×8 layer tiles (`priv_tile`, covering all 4 layers’ `count_` and `count_m_`, which uniquely determine `site_occ_`, `site_m_nz_`, `blk_nz_` and `blk_nz_m_`) recovers 462 selected windows (`2,329 / 6,276`, `14.017–14.996 s`). Excluding writes that land only in 8×8 tile padding outside `[x0..x1] × [y0..y1]` adds 23 windows while preserving `blk_nz_`/`blk_nz_m_` (`priv_blk`: 2,352, `14.152–15.136 s`) and 12 more if border-tile block summaries are ignored (`priv_cell`: 2,364, `14.165–15.149 s`). Without private rip-ups (`raw_*`), exact tile value equality recovers zero selected windows over tile stamps (93 vs 93; clipped-box adds 1 to reach 94).

| Criterion | Any earlier (`H >= 1`) | Exact `H = 1` | Exact `H = 2` | Exact `H = 4` | Exact `H = 8` | Exact `H = 14` | `H >= 1` suffix (s) | Unlimited 1× neg. floor (`H = pass`, s) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `raw_stamp` | 93 | 93 | 74 | 36 | 20 | 14 | 0.273–0.302 | 51.644–55.532 |
| `raw_tile` | 93 | 93 | 74 | 36 | 20 | 14 | 0.273–0.302 | 51.644–55.532 |
| `raw_blk` | 94 | 94 | 74 | 36 | 20 | 14 | 0.274–0.302 | 51.642–55.530 |
| `raw_cell` | 94 | 94 | 74 | 37 | 20 | 14 | 0.274–0.302 | 51.642–55.530 |
| `priv_stamp` | 1,867 | 1,867 | 1,271 | 781 | 416 | 249 | 11.296–12.072 | 47.928–51.583 |
| `priv_tile` | 2,329 | 2,329 | 1,584 | 1,038 | 604 | 384 | 14.017–14.996 | 46.300–49.844 |
| `priv_blk` | 2,352 | 2,352 | 1,623 | 1,053 | 618 | 402 | 14.152–15.136 | 46.227–49.771 |
| `priv_cell` | 2,364 | 2,364 | 1,634 | 1,063 | 631 | 412 | 14.165–15.149 | 46.224–49.769 |

Requiring one common snapshot per net batch (`one_snapshot_per_net = 1`, evaluated with exact non-monotonic conjunction across all windows of the net) admits 1,000 selected windows under `priv_tile` (`7.036–7.525 s`, vs 756 under `priv_stamp`), raising the unlimited 1× negotiation floor to **48.840–52.565 s** (whole floor 63.522–67.826 s). With a hypothetical 3× single worker (`workers = 1, speed = 3`), `priv_tile` reaches a negotiation floor of **20.930–22.562 s** (`H = pass`), confirming that faster per-window execution rather than 1× lookahead is what separates negotiation from its half-phase budget.

## Private subtraction proof and scope

Because `stamp_net(net, -1)` subtracts an exact non-negative integer count delta $\Delta_{\text{rip}}(b) = L(\text{pre}(b)) - L(\text{post\_rip}(b))$ from the additive cell counts `count_` and `count_m_`, privately applying batch $b$’s rip-ups to an earlier snapshot $L(\text{pre}(b_{\text{src}}))$ is valid whenever no net in batch $b$ was stamped in $(\text{pre}(b_{\text{src}}), \text{pre}(b)]$, ensuring the worker already holds each batch net’s exact copper at $\text{pre}(b_{\text{src}})$. Across all **228,148** earlier same-pass `(b_src, b)` batch pairs in the route, **zero** violated that condition (`private_proof_violations = 0`). Under that condition, $L(\text{pre}(b_{\text{src}})) - \Delta_{\text{rip}}(b) = L(\text{post\_rip}(b))$ holds if and only if $L(\text{pre}(b_{\text{src}})) = L(\text{pre}(b))$. Explicit cell-wise subtraction on 250 recovered windows verified zero underflow and exact agreement on derived `site_occ_` and `site_m_nz_`. Value equality is non-monotonic on 1 window for `priv_tile`, 2 for `priv_blk` and 1 for `priv_cell`, so the solver checks every earlier same-pass boundary rather than assuming monotonicity.

Matching occupancy inside `[x0..x1] × [y0..y1]` does **not** certify complete search descriptor or path reuse: history costs, queue seeds, and other mutable state must also agree. Conversely, a cell count difference inside `[x0..x1] × [y0..y1]` does not prove the A* search actually expanded or probed that cell; bounding explored-only read sets would require per-search read traces.

## Correctness capture and reproduction

One single-threaded scalar correctness route ran on the Mac (`Apple clang 21.0.0`, 104.244 s wall time; Mac diagnostic only, not a project speed measurement) from the pinned archived scalar source (`5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602`) on the pinned video export (`24b73ce27ab69e0894a2ab4c74e01bb54c53807b32fe9ed79a9e58d475647471`). The instrumentation asserted on every one of the 9,120 stamps that derived `site_occ_`, `site_m_nz_`, `blk_nz_` and `blk_nz_m_` matched `(count_, count_m_)`, interning **383,133** strictly unique 256-byte layer tiles. The emitted `snapshot.tsv` matched StudyPC’s archived `snapshot.tsv` byte for byte (`6563ef2a8430981dbbecdcf09148c897fb6ff67f6bc166739c8bf3c4fea614ab`), all 22,410 ordered fine windows and the complete non-time logical report (37,011 searches, 715,034,267 expansions) matched scalar, the canonical session hash matched `4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7`, and fresh KiCad 10.0.8 import on the same-export project reported 1,347/1,458 routed, 5,371 tracks, 707 vias and zero new violations. All 720 overlapping stamp rows in the deadline solver matched [seed_negotiation_issue.csv](seed_negotiation_issue.csv) to within `1e-9`. The Mac routing slot was released on completion.

Run from this directory with Python 3 and NumPy:

```sh
python3 -B -m unittest -v seed_negotiation_values_test
python3 -B seed_negotiation_values_verify.py
```

The raw archive [mac-negotiation-values.zip](mac-negotiation-values.zip) (`12,176,282` bytes, SHA-256 `aad5cff0f59b7b6e99a042173e26cd71b41a96b603b6d9352c0467b550ac325f`) contains `dictionary.bin`, `values.bin`, `snapshot.tsv`, route outputs, process censuses, build pin, fresh KiCad import receipt and member SHA-256 manifest. [Audit summary](seed_negotiation_values_audit.json) · [Capture hook](seed_negotiation_values_capture.hpp) · [Mac runner](seed_negotiation_values_run.py) · [Analyzer](seed_negotiation_values.py) · [Verifier](seed_negotiation_values_verify.py) · [Unit tests](seed_negotiation_values_test.py)
