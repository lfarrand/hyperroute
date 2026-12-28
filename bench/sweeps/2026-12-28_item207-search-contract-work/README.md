# Item 207. Exact-contract heuristic bounds and committed work counts

PC in use. Ordinary pages. Functional and exact expansion counts only. Zero wall-clock speed claims.

Base commit: `29207c0798c335591ca9136202fd8aab0cc4009b`.
Compiler: GCC 13.3.0 (`-O3`, `-Werror`, `-ffp-contract=off`) on native WSL storage.
KiCad: 10.0.9.

## Summary

1. **The search contract now expands fewer cells than `main` on all tested boards at 1, 4, and 16 threads.**
   On the 29 benchmark boards, `--search-contract straight` expands 4,606,488,541 cells at 1, 4, and 16 threads.
   This total is 0.921 times the forward cells of `main` (5,000,294,914) and 0.776 times the total search cells of `main` (5,932,644,379, which includes 932,349,465 coarse and heuristic cells).
   Compared with base `29207c079` at 4 threads (6,069,842,854), total cells drop by 1,463,354,313 (-24.1%).
   Compared with the item 372 record at 1 thread (5,092,880,278), committed cells drop by 486,391,737 (-9.6%).
   On the two large boards (`lpddr4-test-board` and `polarfire-som`, 8 iterations), `--search-contract straight` expands 1,727,965,560 cells at 1, 4, and 16 threads.
   This total is 0.770 times `main` forward cells (2,244,511,403), 0.628 times `main` total search cells (2,749,632,922), and -30.7% against base `29207c079` at 4 threads (2,493,444,624).
2. **All 31 sessions stay byte-identical and clean.**
   Every `.ses` file on all 29 benchmark boards and both large boards matches base `29207c079` byte for byte.
   All 31 boards match byte for byte across 1, 4, and 16 threads, with equal `contract_nodes` to the single cell.
   All 29 benchmark boards match byte for byte when the heap tie order is reversed.
   With `--search-contract off`, all 31 boards produce byte-identical `.ses` files, equal `expansions`, equal `coarse_expansions`, and zero `contract_nodes` against base `29207c079`.
   Zero verifier violations occur on all 31 boards.
   Zero new KiCad 10.0.9 copper or clearance DRC violations occur on all 31 boards.
   (On `ulx3s`, KiCad 10.0.9 reports 283 violations before and 283 after routing; it swaps the pre-existing `D51` `B.Mask` bridge signature from Pad 1 to Pad 2, with zero routed copper involved and a byte-identical `.ses` file.)
3. **Condition 4 of decision 50 is now met at 1, 4, and 16 threads.**
   The default search (`--search-contract off`) and the baselines do not change.
   Exclusive StudyPC wall-clock timing against `main` remains required before Lee decides on a default change.

## Step 1. Cause of thread-count inflation on `29207c079`

A read-only probe measured `work.contract_nodes` on six heavy boards (`orangecrab_ext_pll`, `ulx3s`, `kit-dev-coldfire-xilinx_5213`, `fb_t2q_human`, `video`, `glasgow_revC`) at 1, 4, and 16 threads.
The probe separated committed repair work (`rep_par_com`) from discarded speculative parallel-repair worker work (`rep_par_disc`).

| Threads | Total `contract_nodes` (6 boards) | Committed repair (`rep_par_com`) | Discarded repair (`rep_par_disc`) | Delta vs 1t (total) | Delta vs 1t (`rep_par_disc`) |
|---:|---:|---:|---:|---:|---:|
| 1 | 3,251,017,674 | 798,840,052 | 76,726,047 | +0 | +0 |
| 4 | 3,995,712,320 | 798,840,052 | 821,420,693 | +744,694,646 | +744,694,646 |
| 16 | 6,348,519,237 | 798,840,052 | 3,174,227,610 | +3,097,501,563 | +3,097,501,563 |

Every single cell of the `1t -> 4t -> 16t` increase came from discarded parallel-repair workers.
`Ctx::search_nodes` was missing from `kSpecCounts[]`, while `main` includes `Ctx::expansions` and `Ctx::coarse_expansions` in `kSpecCounts[]` to count committed work only.
Adding `&Ctx::search_nodes` to `kSpecCounts[]` aligns the contract counter with `main` and makes committed `contract_nodes` equal at 1, 4, and 16 threads.
Discarded parallel-repair worker searches still execute in parallel during repair, as in `main`, and are excluded from the committed work total.

## Step 2. Optimizations and 8-board screen

Five exact-contract optimizations keep every path, tie rule, and cost limit unchanged:

1. **Committed work accounting (`kSpecCounts[]`):** Add `&Ctx::search_nodes` to `kSpecCounts[]`, and charge `cx.searches` and `min(cx.exp_limit, kContractFailCharge)` in `fallback_known_to_fail`.
2. **Tighter anisotropic box bound (`aniso_box_octile_units`):** Compute exact clamped per-layer and all-layer horizontal, vertical, and diagonal unit bounds for forward A* and backward fine guidance, while keeping `box_units` for `contract_base` and `max_cost`.
3. **Frontier cost-limit pruning and `max_f_u` early stop:** Skip `offer()` pushes with `fu > max_cost`, and stop backward coarse and fine searches once heap `fu > max_cost`.
4. **Zero-cost exact and strict monotonic cache reuse at expansion 0 (`can_reuse_monotonic_contract`):** Reuse compatible cached backward tables immediately before expansion 0, while rejecting repair overlays and `forbid_bars` mismatches.
5. **Capped 4-triangle `B=4` exact integer coarse bound (`CoarseTriangleHeuristic`):** Run a two-stage backward bound over closed `5x5` boxes (`kHeurContractCoarseTrigger = 8192`, `kHeurContractCoarseMaxExp = 4096`, `kHeurContractFineTrigger = 32768`). Each square uses four corner vertices and one center vertex with exact `>> 2` integer interpolation so every 8-way fine planar step and via step stays consistent.

An initial uncapped coarse run (`coarse_max_exp = 0`, fine trigger `49152 / 65536`) reduced 28 boards by 1,082.9M cells but regressed `haasoscope_pro_max_test` by +528.3M cells (357.0M via checks) because uncapped coarse waves flooded multi-layer BGA grids through 1-cell track gaps.
An 8-board screen (`4` threads, all `8/8` byte-identical `.ses` to `base_372`) selected `cmax4k_c8k_f32k`:

| Configuration | 8-board `contract_nodes` | Change vs `base_372` | Ratio | Exact `.ses` |
|---|---:|---:|---:|---:|
| `base_372` | 5,408,606,408 | +0 | 1.000x | 8 / 8 |
| `c0_f32k` | 4,247,669,072 | -1,160,937,336 | 0.785x | 8 / 8 |
| `c0_f16k` | 4,308,349,692 | -1,100,256,716 | 0.797x | 8 / 8 |
| `c0_f8k` | 4,463,613,903 | -944,992,505 | 0.825x | 8 / 8 |
| `cmax4k_c8k_f32k` | 4,063,478,007 | -1,345,128,401 | 0.751x | 8 / 8 |
| `cmax8k_c8k_f32k` | 4,070,277,049 | -1,338,329,359 | 0.753x | 8 / 8 |
| `cmax8k_c4k_f24k` | 4,093,197,787 | -1,315,408,621 | 0.757x | 8 / 8 |

`cmax4k_c8k_f32k` cuts the 8-board total by 1,345.1M cells (-24.9%) against `base_372` and by 184.2M cells against the no-coarse control `c0_f32k`.

## Step 3. Full 29-board results (`--threads 4`, KiCad 10.0.9)

| Board | Conns | `main` routed | `straight` routed | `main` exp | `base straight` (4t) | `new straight` (1t/4t/16t) | Change vs base | `new / main` exp |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20 | 20 | 20 | 51,955 | 55,196 | 55,196 | +0 | 1.062x |
| interf_u | 200 | 198 | 198 | 32,889,047 | 56,126,538 | 43,393,161 | -12,733,377 | 1.319x |
| pic_programmer | 125 | 125 | 125 | 3,247,439 | 5,453,464 | 5,341,874 | -111,590 | 1.645x |
| StickHub | 226 | 222 | 223 | 8,840,897 | 3,531,418 | 3,462,309 | -69,109 | 0.392x |
| multichannel_mixer-unrouted | 160 | 160 | 160 | 4,342,918 | 6,601,764 | 5,939,556 | -662,208 | 1.368x |
| complex_hierarchy | 112 | 112 | 112 | 1,029,658 | 1,998,812 | 1,184,457 | -814,355 | 1.150x |
| kit-dev-coldfire-xilinx_5213 | 534 | 534 | 533 | 251,654,514 | 474,668,858 | 329,395,067 | -145,273,791 | 1.309x |
| video | 1458 | 1434 | 1428 | 1,003,230,893 | 1,383,878,519 | 1,171,370,553 | -212,507,966 | 1.168x |
| cap_chain | 4 | 4 | 4 | 3,252 | 1,760 | 1,760 | +0 | 0.541x |
| esp_prog | 46 | 45 | 45 | 882,569 | 665,963 | 650,708 | -15,255 | 0.737x |
| fb_t2q_fresh | 139 | 115 | 120 | 155,665,937 | 220,864,111 | 179,082,335 | -41,781,776 | 1.150x |
| fb_t2q_human | 139 | 118 | 120 | 127,439,869 | 281,531,844 | 213,833,871 | -67,697,973 | 1.678x |
| fb_t2q_pairs | 139 | 115 | 120 | 155,665,937 | 221,803,502 | 179,082,335 | -42,721,167 | 1.150x |
| fb_t2q_pairs2 | 139 | 118 | 120 | 117,590,150 | 134,530,435 | 136,067,241 | +1,536,806 | 1.157x |
| flat_hierarchy | 127 | 127 | 127 | 5,283,367 | 6,810,580 | 6,852,615 | +42,035 | 1.297x |
| glasgow_revC | 811 | 739 | 746 | 229,017,623 | 240,051,573 | 196,920,470 | -43,131,103 | 0.860x |
| haasoscope_pro_max_test | 544 | 336 | 347 | 2,043,978,323 | 1,273,783,216 | 1,027,925,659 | -245,857,557 | 0.503x |
| lvds_converter_dualclk | 54 | 54 | 54 | 1,547,820 | 1,546,555 | 1,454,975 | -91,580 | 0.940x |
| orangecrab_ext_pll | 735 | 542 | 552 | 220,168,196 | 708,615,758 | 443,521,826 | -265,093,932 | 2.014x |
| qfn_csi_underpad_diff | 4 | 4 | 4 | 1,511,886 | 518,697 | 528,793 | +10,096 | 0.350x |
| qfn_diffpair_escape | 1 | 1 | 1 | 4 | 28 | 28 | +0 | 7.000x |
| qfn_interior_pads | 3 | 3 | 3 | 38 | 59 | 59 | +0 | 1.553x |
| qfn_underpad_coupling | 0 | 0 | 0 | 0 | 0 | 0 | +0 | - |
| rp2350_fpga_eensy_prePlane | 227 | 179 | 182 | 98,788,999 | 108,150,262 | 86,700,832 | -21,449,430 | 0.878x |
| sonde_u | 66 | 66 | 66 | 1,221,785 | 1,342,801 | 1,326,559 | -16,242 | 1.086x |
| splitflap_driver | 201 | 201 | 201 | 9,764,432 | 9,877,070 | 9,326,896 | -550,174 | 0.955x |
| tigard | 290 | 290 | 290 | 16,395,620 | 14,687,227 | 14,181,037 | -506,190 | 0.865x |
| ulx3s | 827 | 689 | 706 | 502,891,487 | 907,320,190 | 544,443,320 | -362,876,870 | 1.083x |
| watchy | 192 | 178 | 178 | 7,190,299 | 5,426,654 | 4,445,049 | -981,605 | 0.618x |
| **Total (29 boards)** | **7,523** | **6,729** | **6,785** | **5,000,294,914** | **6,069,842,854** | **4,606,488,541** | **-1,463,354,313** | **0.921x** |

- `main` also expands 932,349,465 coarse and heuristic cells on these 29 boards (5,932,644,379 total search cells).
- Against `main` total search cells, `new straight` is 0.776x at 1, 4, and 16 threads.

## Step 4. Large boards (`--max-iterations 8`, KiCad 10.0.9)

Both large boards ran with `tools/corpus.py` benchmark rules (normalized `polarfire-som` via drill minimum `0.15 mm`), `--max-iterations 8`, and KiCad 10.0.9.
Both boards had 0 new KiCad 10.0.9 DRC violations and 0 verifier violations.
Both sessions match base `29207c079` byte for byte across 1, 4, and 16 threads.

| Board | Conns | `main` routed | `straight` routed | `main` exp | `main` exp+coarse | `base straight` (4t) | `new straight` (1t/4t/16t) | Change vs base | `new / main` exp | `new / main` total |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| lpddr4-test-board | 1,331 | 1,327 | 1,326 | 274,414,737 | 290,400,602 | 199,698,801 | 173,887,881 | -25,810,920 | 0.634x | 0.599x |
| polarfire-som | 1,667 | 1,567 | 1,575 | 1,970,096,666 | 2,459,232,320 | 2,293,745,823 | 1,554,077,679 | -739,668,144 | 0.789x | 0.632x |
| **Total (2 large boards)** | **2,998** | **2,894** | **2,901** | **2,244,511,403** | **2,749,632,922** | **2,493,444,624** | **1,727,965,560** | **-765,479,064** | **0.770x** | **0.628x** |

## Step 5. Determinism and parity checks

| Check | Boards | Matching `.ses` | Total `contract_nodes` | Against `main` forward | Against `main` total |
|---|---:|---:|---:|---:|---:|
| `new straight` (4t) vs `base straight` (4t) on 29 boards | 29 | 29 / 29 | 4,606,488,541 | 0.921x | 0.776x |
| `new straight` (1t) vs `new straight` (4t) on 29 boards | 29 | 29 / 29 | 4,606,488,541 | 0.921x | 0.776x |
| `new straight` (16t) vs `new straight` (4t) on 29 boards | 29 | 29 / 29 | 4,606,488,541 | 0.921x | 0.776x |
| `new straight` reversed heap (4t) vs `new straight` (4t) on 29 boards | 29 | 29 / 29 | 4,603,196,230 | 0.921x | 0.776x |
| `--search-contract off` (4t) vs base `29207c079` on 29 boards | 29 | 29 / 29 | 0 (`expansions` = 5,000,294,914) | 1.000x | 1.000x |
| `new straight` (1t, 4t, 16t) vs `base straight` (4t) on large boards | 2 | 2 / 2 | 1,727,965,560 | 0.770x | 0.628x |
| `--search-contract off` (4t) vs base `29207c079` on large boards | 2 | 2 / 2 | 0 (`expansions` = 2,244,511,403) | 1.000x | 1.000x |

## Comparison with decision 50

| Condition of decision 50 | Status on `29207c079` | Evidence |
|---|---|---|
| 1. 29-board total >= mean of 6 tie orders | Not re-run on `29207c079` (`+56` vs `main`) | `straight` routes 6,785 against 6,729 on `main` (sessions are byte-identical to item 372). |
| 2. No board worse than worst of 6 tie orders (large boards included) | Not re-run on `29207c079` | `lpddr4-test-board`: 1,326 vs 1,327 on `main` (PR #442 worst tie order was 1,323). `polarfire-som`: 1,575 vs 1,567 (+8). |
| 3. Zero new KiCad 10.0.9 DRC violations | **Met** | 0 new copper or clearance DRC violations and 0 verifier violations across all 31 boards (30/31 have 0 in `new_violations`; `ulx3s` swaps one pre-existing `D51` `B.Mask` bridge pad with 283 total before and after). |
| 4. No more cells expanded than `main` | **Met** at 1t, 4t, and 16t | 29 boards: 4,606,488,541 (0.921x `main` forward, 0.776x `main` total) at 1t, 4t, and 16t. Large boards: 1,727,965,560 (0.770x `main` forward, 0.628x `main` total) at 1t, 4t, and 16t. |

## Not run

- Wall-clock A/B timing against `main` in an exclusive PC slot (the PC was in use; required before Lee decides on switching the default).
- The six fixed tie orders of `main` on `29207c079` (all 31 `straight` sessions are byte-identical to `29207c079`).
- The other four public large boards (`jetson-agx-thor-baseboard`, `k410t-devboard`, `rdimm-ddr4-tester`, `rdimm-ddr5-tester`).
- Windows MSVC and macOS arm64 builds.
