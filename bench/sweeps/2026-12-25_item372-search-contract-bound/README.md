# Item 372. Exact integer backward lower bound in the search contract

PC in use (functional and exact expansion counts only, zero wall-clock speed claims).

This record tests the lower bound of `--search-contract straight` when backward distances
are exact integers without the 4,096-cell stop (`kMaxBoundCells`).
Base commit: `8df7a18c`. Compiler: GCC 13 (`-O3`, `-Werror`). KiCad: 10.0.9.

## Summary

1. **The Kill gate passes.** On the 29 benchmark boards, `--search-contract straight` on
   `8df7a18c` expands 10,328.5M cells against 5,000.3M forward cells on `main` (+5,328.2M excess).
   Searches whose fine backward bound hit the 4,096-cell stop account for 6,045.4M cells
   (113.5% of the excess), and 4,640.1M forward cells after the fine bound activated
   (87.1% of the excess). Both are above the 50% Kill threshold.
2. **Removing the stop cuts contract search work by 41.4% on the 29 boards and 32.5% on the two large boards.**
   At 4 threads, `--search-contract straight` drops from 10,328.5M to 6,050.7M cells on the 29 boards
   (from 2.066 times to 1.210 times the forward cells of `main`, and 1.020 times the total search cells
   of `main` when `main` coarse and heuristic cells of 932.3M are included).
   On `lpddr4-test-board`, it drops from 235.1M to 199.6M (0.728 times `main`).
   On `polarfire-som`, it drops from 3,438.2M to 2,281.6M (1.158 times `main` forward cells, 0.928 times `main` total).
3. **All sessions stay byte-identical and clean.** On all 29 benchmark boards and both large boards,
   the new bound gives byte-identical `.ses` files to `straight` on `8df7a18c`, with 0 new KiCad 10.0.9
   DRC violations and 0 verifier violations. All 29 boards also match at 1, 4 and 16 threads and with
   the reversed heap. With `--search-contract off`, all 29 boards give byte-identical `.ses` files and
   identical expansion counts to `8df7a18c`.
4. **Condition 4 of decision 50 is still not met at 4 or 16 threads.** At 1 thread, the 29-board count
   is 5,092.9M (1.019 times `main` forward cells, 0.858 times `main` total). At 4 threads it is 6,050.7M
   (1.210 times `main` forward cells, 1.020 times `main` total). At 16 threads it rises to 8,742.9M
   (1.748 times `main` forward cells) because the backward heuristic cache is per worker and is not shared.
   The default search does not change. Item 207 stays closed until Lee decides.

## Step 1. Kill-gate measurement (4,096-cell stop on `8df7a18c`)

A read-only probe counted every cell in `work.contract_nodes` on `8df7a18c` (`--threads 4`).
Its categories sum to `work.contract_nodes` with exact equality (`sum_match = true`) on all 31 boards.

| Category (29 boards, `--search-contract straight`) | Expanded cells | Share of excess (+5,328.2M) |
|---|---:|---:|
| Fine bound active, hit 4,096-cell cap (total) | 6,045,431,193 | 113.46% |
| - Forward cells before fine bound trigger | 381,517,824 | 7.16% |
| - Backward fine heuristic cells (`hexp`) | 1,023,817,264 | 19.21% |
| - Forward cells after fine bound trigger | 4,640,096,105 | 87.09% |
| Fine bound active, cost > 4,096, no cap lookup | 470,563,890 | 8.83% |
| Fine bound active, distance <= 4,096 | 1,502,299,127 | 28.20% |
| Fine bound trigger unreachable (> 4,096 / <= 4,096) | 424,368,684 | 7.96% |
| No fine bound, cost > 4,096 (heuristic off) | 366,337,946 | 6.88% |
| No fine bound, cost > 4,096 (under trigger) | 102,564,230 | 1.92% |
| No fine bound, cost <= 4,096 | 1,360,125,686 | 25.53% |
| Coarse corridor search | 56,830,033 | 1.07% |
| **Total (`work.contract_nodes`)** | **10,328,520,789** | **193.85%** |

By search mode, 5,377.8M of the 6,045.4M capped cells are in penalised searches (second chance and repair),
667.6M are in boxed-via negotiation searches, and 0 are in hard searches.

## Step 2. Exact integer backward bound on 29 boards

`FineBackwardHeuristic::build_units()` computes exact 32-bit integer distances in contract units
(128 units per straight cell, 181 per diagonal cell, `kNoCost = UINT32_MAX` as unreachable).
It removes `kMaxBoundCells`, `bound_units()` and `kMinBoundStep`, and uses overflow-free saturating
addition (`add_cost`) and exact octile bounds (`box_octile_units`, `unsettled_bound_units`).
The tie rule, path charge and cost limits do not change.

| Board | Conns | `main` routed | `straight` routed | `main` exp | `old straight` (4t) | Cap hit (total) | `new straight` (4t) | Change | `new / main` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20 | 20 | 20 | 51,955 | 55,196 | 0 | 55,196 | +0 | 1.062x |
| interf_u | 200 | 198 | 198 | 32,889,047 | 57,329,601 | 2,848,014 | 55,730,975 | -1,598,626 | 1.695x |
| pic_programmer | 125 | 125 | 125 | 3,247,439 | 5,480,869 | 0 | 5,453,464 | -27,405 | 1.679x |
| StickHub | 226 | 222 | 223 | 8,840,897 | 3,577,429 | 283,284 | 3,531,418 | -46,011 | 0.399x |
| multichannel_mixer-unrouted | 160 | 160 | 160 | 4,342,918 | 6,730,956 | 0 | 6,601,764 | -129,192 | 1.520x |
| complex_hierarchy | 112 | 112 | 112 | 1,029,658 | 2,015,351 | 0 | 1,998,812 | -16,539 | 1.941x |
| kit-dev-coldfire-xilinx_5213 | 534 | 534 | 533 | 251,654,514 | 481,142,475 | 99,673,908 | 471,250,617 | -9,891,858 | 1.873x |
| video | 1458 | 1434 | 1428 | 1,003,230,893 | 1,584,835,994 | 375,035,132 | 1,388,261,015 | -196,574,979 | 1.384x |
| cap_chain | 4 | 4 | 4 | 3,252 | 1,760 | 0 | 1,760 | +0 | 0.541x |
| esp_prog | 46 | 45 | 45 | 882,569 | 665,963 | 0 | 665,963 | +0 | 0.755x |
| fb_t2q_fresh | 139 | 115 | 120 | 155,665,937 | 243,475,319 | 117,767,252 | 217,259,982 | -26,215,337 | 1.396x |
| fb_t2q_human | 139 | 118 | 120 | 127,439,869 | 313,319,699 | 139,166,684 | 281,016,560 | -32,303,139 | 2.205x |
| fb_t2q_pairs | 139 | 115 | 120 | 155,665,937 | 244,105,577 | 118,410,164 | 218,567,550 | -25,538,027 | 1.404x |
| fb_t2q_pairs2 | 139 | 118 | 120 | 117,590,150 | 154,785,620 | 79,635,144 | 134,530,435 | -20,255,185 | 1.144x |
| flat_hierarchy | 127 | 127 | 127 | 5,283,367 | 6,812,216 | 0 | 6,810,580 | -1,636 | 1.289x |
| glasgow_revC | 811 | 739 | 746 | 229,017,623 | 310,267,181 | 156,262,402 | 239,368,487 | -70,898,694 | 1.045x |
| haasoscope_pro_max_test | 544 | 336 | 347 | 2,043,978,323 | 4,180,424,987 | 3,271,852,195 | 1,265,732,308 | -2,914,692,679 | 0.619x |
| lvds_converter_dualclk | 54 | 54 | 54 | 1,547,820 | 1,546,555 | 0 | 1,546,555 | +0 | 0.999x |
| orangecrab_ext_pll | 735 | 542 | 552 | 220,168,196 | 884,395,591 | 498,320,459 | 702,444,112 | -181,951,479 | 3.190x |
| qfn_csi_underpad_diff | 4 | 4 | 4 | 1,511,886 | 519,945 | 0 | 518,697 | -1,248 | 0.343x |
| qfn_diffpair_escape | 1 | 1 | 1 | 4 | 28 | 0 | 28 | +0 | 7.000x |
| qfn_interior_pads | 3 | 3 | 3 | 38 | 59 | 0 | 59 | +0 | 1.553x |
| qfn_underpad_coupling | 0 | 0 | 0 | 0 | 0 | 0 | 0 | +0 | - |
| rp2350_fpga_eensy_prePlane | 227 | 179 | 182 | 98,788,999 | 130,560,422 | 62,546,378 | 108,648,551 | -21,911,871 | 1.100x |
| sonde_u | 66 | 66 | 66 | 1,221,785 | 1,342,801 | 0 | 1,342,801 | +0 | 1.099x |
| splitflap_driver | 201 | 201 | 201 | 9,764,432 | 9,887,770 | 0 | 9,877,070 | -10,700 | 1.012x |
| tigard | 290 | 290 | 290 | 16,395,620 | 15,198,239 | 790,357 | 14,687,227 | -511,012 | 0.896x |
| ulx3s | 827 | 689 | 706 | 502,891,487 | 1,684,603,800 | 1,122,839,820 | 909,410,940 | -775,192,860 | 1.808x |
| watchy | 192 | 178 | 178 | 7,190,299 | 5,439,386 | 0 | 5,426,654 | -12,732 | 0.755x |
| **Total (29 boards)** | **7,523** | **6,729** | **6,785** | **5,000,294,914** | **10,328,520,789** | **6,045,431,193** | **6,050,739,580** | **-4,277,781,209** | **1.210x** |

- `main` also expands 932,349,465 coarse and heuristic cells on these 29 boards (5,932,644,379 total search cells).
- Against `main` total search cells, `new straight` is 1.020 times at 4 threads and 0.858 times at 1 thread.
- Note on `main` routed count: `8df7a18c` includes item 384 (`krt-boards/0031`), which moved `main` on the 29 boards from 6,745 (PR #442) to 6,729.

## Large boards

Both large boards ran with `tools/corpus.py` benchmark rules, `--threads 4` and `--max-iterations 8`.
Every run had 0 new KiCad 10.0.9 DRC violations and 0 verifier violations.
Both `new straight` sessions are byte-identical to `old straight`.

| Board | Conns | `main` routed | `straight` routed | `main` exp | `main` exp+coarse | `old straight` | Cap hit (total) | `new straight` | Change | `new / main` exp | `new / main` total |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| lpddr4-test-board | 1,331 | 1,327 | 1,326 | 274,414,737 | 290,400,602 | 235,084,376 | 65,793,533 | 199,645,523 | -35,438,853 | 0.728x | 0.687x |
| polarfire-som | 1,667 | 1,567 | 1,575 | 1,970,096,666 | 2,459,232,320 | 3,438,159,201 | 2,000,642,898 | 2,281,614,482 | -1,156,544,719 | 1.158x | 0.928x |
| **Total (2 large boards)** | **2,998** | **2,894** | **2,901** | **2,244,511,403** | **2,749,632,922** | **3,673,243,577** | **2,066,436,431** | **2,481,260,005** | **-1,191,983,572** | **1.105x** | **0.902x** |

## Determinism and thread scaling

| Check | Boards | Matching sessions | Total `contract_nodes` (29 boards) | Against `main` forward |
|---|---:|---:|---:|---:|
| `new straight` (4t) vs `old straight` (4t) on `8df7a18c` | 29 | 29 / 29 | 6,050,739,580 | 1.210x |
| `new straight` (1t) vs `new straight` (4t) | 29 | 29 / 29 | 5,092,880,278 | 1.019x |
| `new straight` (16t) vs `new straight` (4t) | 29 | 29 / 29 | 8,742,865,835 | 1.748x |
| `new straight` reversed heap (4t) vs `new straight` (4t) | 29 | 29 / 29 | 6,044,600,480 | 1.209x |
| `main` (`--search-contract off`, 4t) vs `8df7a18c` | 29 | 29 / 29 | 0 (`expansions` = 5,000,294,914) | 1.000x |
| `new straight` (4t) vs `old straight` (4t) on large boards | 2 | 2 / 2 | 2,481,260,005 | 1.105x |

Note: `contract_nodes` rises with thread count (5,092.9M at 1t, 6,050.7M at 4t, 8,742.9M at 16t)
while every session stays byte-identical. Each worker keeps its own `FineBackwardHeuristic` cache
(`ctx.hcache_valid`), so more workers rebuild backward fields more often.

## Comparison with decision 50

| Condition of decision 50 | Status on `8df7a18c` | Evidence |
|---|---|---|
| 1. 29-board total >= mean of 6 tie orders | Not re-run on `8df7a18c` (`+56` vs `main`) | `straight` routes 6,785 against 6,729 on `main` (+56; PR #442 6-order range was -23 to +20 around `main`). |
| 2. No board worse than worst of 6 tie orders (large boards included) | Not re-run on `8df7a18c` | On `lpddr4-test-board`, `straight` routes 1,326 vs 1,327 on `main` (PR #442 worst tie order was 1,323). On `polarfire-som`, `straight` routes 1,575 vs 1,567 (+8). |
| 3. Zero new KiCad 10.0.9 DRC violations | **Met** | 0 new DRC violations and 0 verifier violations across all 29 benchmark boards and both large boards. |
| 4. No more cells expanded than `main` | **Not met** at 4t or 16t | 29 boards: 1.210x `main` forward (1.020x `main` total) at 4t; 1.019x forward (0.858x total) at 1t; 1.748x forward at 16t. Large boards: 0.728x on `lpddr4-test-board`, 1.158x forward (0.928x total) on `polarfire-som`. |

## Not run

- Wall-clock timing in an exclusive PC slot. The PC was in use.
- The five fixed tie orders of `main` on `8df7a18c` (the sessions of `straight` did not change from `8df7a18c`).
- The other four public large boards (`jetson-agx-thor-baseboard`, `k410t-devboard`, `rdimm-ddr4-tester`, `rdimm-ddr5-tester`).
- macOS. Windows MSVC verified the first 10 benchmark boards byte-identical to WSL GCC 13 before the full 31-board WSL GCC 13 run.
