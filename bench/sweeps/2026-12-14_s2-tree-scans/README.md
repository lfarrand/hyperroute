# Step S2: Cut repeated tree scans in `route_connection` (2026-12-14)

Evidence and candidate summary for **Step S2** ([docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md), Old S4; unlocked by **Step M5**): measure exact `route_connection` operation counts (tree nodes visited, `dist_to_pad` calls, `FastDiv` coordinate decodes, and scratch allocations/bytes) across small nets and long trees, eliminate the repeated scans and per-call allocations while keeping the exact node order and exact `d <= dmin * 1.5 + 40` cut-off, and hand a 29/29 byte-identical candidate to **Step S4**.

> [!IMPORTANT]
> **No wall-clock speed claims under shared load.** Other parallel workers shared the PC during these runs, so wall-clock seconds are intentionally excluded from this report. Every figure below is a deterministic, machine-independent operation count or exact SHA-256 proof. Exclusive-slot wall-time qualification on all 29 boards under the Step M2 PC timing protocol is deferred to **Step S4**.

## Provenance and method

- **Base commit:** `origin/main` at `26086991` (post-Step M5).
- **Compiler & oracle:** Clang `24.0.0git` (`x86_64-pc-windows-msvc`, Ninja Release, `-O3 -DNDEBUG -ffp-contract=off`, `-DKR_WERROR=ON`), KiCad `10.0.8` with exact per-project rules matching `pc/0015` and `krt-boards/0008`.
- **M5 context:** Step M5 ([bench/profiles/2026-12-14_m5-post-112-profile/README.md](../../profiles/2026-12-14_m5-post-112-profile/README.md)) measured `route_connection` tree scans and `dist_to_pad` at `1.63%` of total active CPU across the 4 profiled boards (`video 1.03%`, `coldfire 2.46%`, `glasgow_revC 4.11%`, `multichannel_mixer-unrouted 1.36%`), rising to `~5.6%` on `glasgow_revC` and `~4.2%` on `coldfire` once Step S1 lands.
- **Why baseline `route_connection` repeated so much work:** On every call, baseline `GridRouter::route_connection` (`src/router_search.cpp`) unconditionally:
  1. Marked `pad_terms` as `kFlagGoal` before knowing search direction (wasted and immediately cleared whenever `forward == true`, which is `83%`–`99.9%` of all calls).
  2. Scanned all of `tree` once for `dmin` (`T` `decode` + `T` `dist_to_pad`).
  3. Scanned all of `tree` a second time to build a fresh heap-allocated `std::vector<int> near_tree` and `sb` (`T` `decode` + `T` `dist_to_pad` + `N` `node_x/node_y`), and then discarded `near_tree` and `sb` whenever `forward == true`.
  4. Scanned all of `tree` a third time (`T` `node_x/node_y`) to recompute the tree bounding box `tb`, even though `route_net_work` builds `tree_nodes` append-only.
  5. On `forward == true`, scanned all of `tree` a fourth time to re-mark `kFlagGoal` from scratch, even though consecutive forward calls on the same net only append new nodes to `tree_nodes`.

## Exact candidate (`plan_connection_tree` + `TreeScanState` + `Ctx` scratch)

Implemented in `src/router_internal.hpp` and `src/router_search.cpp` (with Catch2 unit tests in `tests/test_route_connection.cpp`):

1. **Reusable per-worker scratch (`Ctx::rc_dist`, `Ctx::rc_near`):** Eliminates per-call `std::vector<int> near_tree` heap allocation/free and stores exact `dist_to_pad` values from the minimum-distance scan so the backward (`!forward`) selection pass never recomputes `dist_to_pad`, keeping exact `tree` node order and the exact `d <= dmin * 1.5 + 40` IEEE-754 cut-off.
2. **Incremental `TreeScanState` in `route_net_work`:** Maintains the tree bounding box `box` incrementally inside `add_target()` (once per unique tree node rather than once per pad connection) and tracks `goal_synced` so consecutive forward searches on the same net only mark the newly appended suffix of `tree_nodes` as `kFlagGoal` (reset to `0` whenever a backward search marks `pad_terms`, and local to each `route_net_work` call).
3. **Reverse scan + exact early `forward` exit:** Scans `tree` newest-first (where Prim's order places the nearest recently joined pads/wires), storing distances in reverse in `rc_dist` and reading `rc_dist[ntree - 1 - i]` in exact forward `0..ntree-1` order on `!forward`. Because `dmin <= d` for every node `n` in `tree` and IEEE-754 multiplication by `0.5` is exact and monotone, any single node satisfying `d < 80.0 || (have_tb && box_d >= 0.5 * d)` proves `forward == true` immediately without scanning the rest of `tree` or writing `rc_dist`.
4. **Inline binary `std::max` for `box_d` and single `decode()` for `pbox`:** Replaces `std::max({...})` (which dispatches to MSVC STL's non-inlined `vector_algorithms` on Windows) with nested binary `std::max` and avoids redundant `div_x` calls when decoding `(x, y)`.

## 1. Overall exact before/after operation counts (8 demos + `glasgow_revC`)

`visits (after)` conservatively includes both `route_connection`'s own visits (distance scan + backward selection + `kFlagGoal` suffix marks) **and** every `add_target()` incremental bounding-box update in `route_net_work`. Similarly, `FastDiv (after)` includes `2 * add_target_nodes` for those incremental updates.

| board | calls | `fwd(lt80 / box) / back` | tree visits: base -> after | cut | `dist_to_pad`: base -> after | cut | `FastDiv`: base -> after | cut | heap reallocs: base -> after | scratch written after (MB) |
|---|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 35 | 29 / 4 / 2 | 55,749 -> 25,174 | **-54.8%** | 29,496 -> 4,876 | **-83.5%** | 151,233 -> 48,348 | **-68.0%** | 506 -> 37 | 0.04 |
| `complex_hierarchy` | 399 | 282 / 93 / 24 | 2,620,458 -> 676,252 | **-74.2%** | 1,383,032 -> 195,294 | **-85.9%** | 5,607,433 -> 926,746 | **-83.5%** | 6,164 -> 43 | 1.69 |
| `StickHub` | 2,155 | 2,008 / 145 / 2 | 25,526,061 -> 1,302,284 | **-94.9%** | 12,765,814 -> 396,716 | **-96.9%** | 48,360,644 -> 2,299,592 | **-95.2%** | 33,001 -> 41 | 3.16 |
| `pic_programmer` | 983 | 529 / 291 / 163 | 10,594,056 -> 2,196,131 | **-79.3%** | 5,582,864 -> 606,588 | **-89.1%** | 21,987,091 -> 2,765,978 | **-87.4%** | 16,255 -> 59 | 5.61 |
| `multichannel_mixer-unrouted` | 615 | 339 / 228 / 48 | 6,544,858 -> 1,893,421 | **-71.1%** | 3,554,748 -> 567,671 | **-84.0%** | 14,472,177 -> 2,500,168 | **-82.7%** | 10,218 -> 49 | 5.07 |
| `interf_u` | 2,144 | 1,000 / 997 / 147 | 15,704,225 -> 3,497,802 | **-77.7%** | 8,225,952 -> 951,704 | **-88.4%** | 32,732,766 -> 4,905,096 | **-85.0%** | 33,268 -> 56 | 8.47 |
| `kit-dev-coldfire-xilinx_5213` | 8,493 | 5,142 / 2,253 / 1,098 | 946,760,515 -> 148,130,315 | **-84.4%** | 497,969,258 -> 51,806,604 | **-89.6%** | 1,780,533,238 -> 131,784,298 | **-92.6%** | 144,067 -> 151 | 422.61 |
| `glasgow_revC` | 33,582 | 30,453 / 2,889 / 240 | 3,228,141,436 -> 33,005,323 | **-99.0%** | 1,614,344,448 -> 9,098,243 | **-99.4%** | 5,721,905,445 -> 52,616,492 | **-99.1%** | 501,159 -> 102 | 73.03 |
| `video` | 41,384 | 14,057 / 22,942 / 4,385 | 3,763,616,379 -> 630,515,231 | **-83.2%** | 2,000,512,646 -> 250,386,051 | **-87.5%** | 7,177,960,363 -> 607,746,526 | **-91.5%** | 707,206 -> 186 | 2022.87 |
| **9-board total** | **89,790** | **53,839 / 29,842 / 6,109** | **7,999,563,737 -> 821,241,933** | **-89.7%** | **4,144,368,258 -> 314,013,747** | **-92.4%** | **14,803,710,390 -> 805,593,244** | **-94.6%** | **1,451,844 -> 724** | **2542.55** |

Baseline also allocated and freed **`1084.49 MB`** across **`1,451,844`** `near_tree` vector growth reallocations (plus **`23,010,892`** wasted `pad_terms` `kFlagGoal` marks that were immediately cleared on `forward == true`) over these 9 boards; the candidate reduces heap growth events to **`724`** total (`-99.95%`, zero per-call alloc/free after worker high-water mark) and wasted `pad_terms` goal marks to **`0`**.

## 2. Small nets vs long trees (4 M5 boards, by pin count)

Step S2's exit bar requires cutting repeated work on **both** long trees and small nets. Every pin-count bucket on all four M5 boards shows large reductions:

| board | pin bucket | calls | `fwd(lt80/box)/back` | `route_connection` visits: base -> after | cut | `dist_to_pad`: base -> after | cut | heap reallocs: base -> after |
|---|---|---:|---|---:|---:|---:|---:|---:|
| `multichannel_mixer-unrouted` | `<= 2` pins | 59 | 40 / 19 / 0 | 139,032 -> 34,817 | -75.0% | 69,516 -> 59 | -99.9% | 1,001 -> 0 |
| `multichannel_mixer-unrouted` | `3–4` pins | 77 | 61 / 16 / 0 | 205,332 -> 29,887 | -85.4% | 102,666 -> 77 | -99.9% | 1,335 -> 0 |
| `multichannel_mixer-unrouted` | `5–15` pins | 335 | 184 / 151 / 0 | 1,539,444 -> 107,273 | -93.0% | 769,722 -> 335 | -100.0% | 5,217 -> 0 |
| `multichannel_mixer-unrouted` | `>= 16` pins | 144 | 54 / 42 / 48 | 4,661,050 -> 1,367,451 | -70.7% | 2,612,844 -> 567,200 | -78.3% | 2,665 -> 49 |
| `kit-dev-coldfire-xilinx_5213` | `<= 2` pins | 785 | 126 / 659 / 0 | 3,165,740 -> 821,438 | -74.1% | 1,582,870 -> 29,497 | -98.1% | 13,975 -> 0 |
| `kit-dev-coldfire-xilinx_5213` | `3–4` pins | 1,019 | 169 / 834 / 16 | 5,941,557 -> 961,273 | -83.8% | 2,984,218 -> 97,135 | -96.7% | 18,296 -> 49 |
| `kit-dev-coldfire-xilinx_5213` | `5–15` pins | 442 | 189 / 205 / 48 | 3,626,318 -> 745,037 | -79.5% | 1,892,016 -> 208,885 | -89.0% | 7,970 -> 91 |
| `kit-dev-coldfire-xilinx_5213` | `>= 16` pins | 6,247 | 4,658 / 555 / 1,034 | 934,026,900 -> 138,883,647 | -85.1% | 491,510,154 -> 51,471,087 | -89.5% | 103,826 -> 11 |
| `glasgow_revC` | `<= 2` pins | 2,877 | 892 / 1,985 / 0 | 165,944 -> 47,391 | -71.4% | 82,972 -> 5,651 | -93.2% | 20,441 -> 0 |
| `glasgow_revC` | `3–4` pins | 964 | 809 / 123 / 32 | 679,829 -> 150,703 | -77.8% | 350,556 -> 23,658 | -93.3% | 11,079 -> 0 |
| `glasgow_revC` | `5–15` pins | 2,364 | 1,788 / 442 / 134 | 4,338,108 -> 740,413 | -82.9% | 2,235,050 -> 193,672 | -91.3% | 35,192 -> 91 |
| `glasgow_revC` | `>= 16` pins | 27,377 | 26,964 / 339 / 74 | 3,222,957,555 -> 19,480,496 | -99.4% | 1,611,675,870 -> 8,875,262 | -99.4% | 434,447 -> 11 |
| `video` | `<= 2` pins | 1,562 | 132 / 1,430 / 0 | 2,775,884 -> 726,249 | -73.8% | 1,387,942 -> 32,278 | -97.7% | 23,091 -> 0 |
| `video` | `3–4` pins | 7,812 | 1,184 / 6,411 / 217 | 33,404,970 -> 5,966,175 | -82.1% | 17,004,734 -> 808,310 | -95.2% | 126,779 -> 45 |
| `video` | `5–15` pins | 15,317 | 709 / 13,923 / 685 | 151,864,816 -> 16,035,154 | -89.4% | 77,362,888 -> 4,252,512 | -94.5% | 270,688 -> 31 |
| `video` | `>= 16` pins | 16,693 | 12,032 / 1,178 / 3,483 | 3,575,570,709 -> 579,043,855 | -83.8% | 1,904,757,082 -> 245,292,951 | -87.1% | 286,648 -> 110 |

### Leading high-fanout nets on the 4 M5 boards

| board | net | pins | calls | `max_tree` | `dist_to_pad`: base -> after | cut | `route_connection` visits: base -> after | cut |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| `multichannel_mixer-unrouted` | `GND` | 28 | 144 | 20,426 | 2,612,844 -> 567,200 | -78.3% | 4,661,050 -> 1,367,451 | -70.7% |
| `multichannel_mixer-unrouted` | `+12V` | 12 | 54 | 3,600 | 253,844 -> 54 | -100.0% | 507,688 -> 21,257 | -95.8% |
| `multichannel_mixer-unrouted` | `vbias` | 12 | 54 | 2,203 | 123,470 -> 54 | -100.0% | 246,940 -> 13,237 | -94.6% |
| `kit-dev-coldfire-xilinx_5213` | `GND` | 124 | 2,967 | 100,363 | 400,893,886 -> 40,329,096 | -89.9% | 762,827,219 -> 108,553,207 | -85.8% |
| `kit-dev-coldfire-xilinx_5213` | `+3.3V` | 99 | 3,280 | 34,013 | 90,616,268 -> 11,141,991 | -87.7% | 171,199,681 -> 30,330,440 | -82.3% |
| `kit-dev-coldfire-xilinx_5213` | `/IRQ-4` | 5 | 98 | 3,597 | 456,220 -> 91,076 | -80.0% | 821,436 -> 246,489 | -70.0% |
| `glasgow_revC` | `GND` | 293 | 19,188 | 93,837 | 1,571,518,274 -> 8,208,974 | -99.5% | 3,143,036,548 -> 17,225,221 | -99.5% |
| `glasgow_revC` | `+3V3` | 99 | 6,594 | 5,927 | 37,367,552 -> 609,220 | -98.4% | 74,340,919 -> 2,059,141 | -97.2% |
| `glasgow_revC` | `/IO_Banks/VIOB` | 32 | 939 | 1,891 | 1,523,186 -> 26,445 | -98.3% | 3,046,372 -> 98,509 | -96.8% |
| `video` | `GND` | 250 | 9,765 | 156,224 | 1,547,051,820 -> 181,344,075 | -88.3% | 2,922,098,235 -> 427,414,371 | -85.4% |
| `video` | `+5V` | 140 | 5,577 | 62,372 | 347,958,532 -> 63,501,352 | -81.8% | 634,339,482 -> 150,025,446 | -76.3% |
| `video` | `/pal-ntsc.sch/VAF` | 31 | 995 | 5,710 | 5,658,894 -> 149,275 | -97.4% | 11,175,108 -> 617,548 | -94.5% |

### Scaling to larger future boards (`AGENTS.md`)

On larger boards (e.g., 2×–16× tiled `video` in Step S14, or dense multi-hundred-pin FPGA/SoC boards whose power/GND trees exceed 500k–1M grid nodes), baseline `route_connection` scales quadratically (`O(P * T_final)`) per routing attempt because every pad connection re-scans the entire growing tree 3–4 times. With incremental `TreeScanState` plus reverse-order early exit on `d < 80 || box_d >= 0.5 * d`, every forward connection drops from `O(T)` to `O(T_new)` (often a single `dist_to_pad` check on `tree.back()`), eliminating that quadratic growth on high-fanout power/GND/clock nets.

## 3. Exact 29/29 board byte-identity proof (`base` vs `S2 candidate`)

Every single one of the 29 benchmark boards (8 KiCad demos + 21 KRT corpus boards) was routed with clean, uninstrumented Release builds of `origin/main` (`26086991`) and the Step S2 candidate on identical KiCad `10.0.8` DSN exports and project rules:

- **29/29** exact SHA-256 byte-identical `.ses` files.
- **29/29** exact identical A* `expansions`, `searches`, and `connections_routed`.
- **0** new KiCad 10.0.8 DRC violations on all 8 demos (and 3 rule-corpus boards via `tools/ci_regression.py` `default` + `--baselines full`; identical `.ses` bytes guarantee unchanged DRC on all 21 KRT boards as well).

| suite | board | routed | expansions | searches | `.ses` bytes | `.ses` SHA-256 (16) | status |
|---|---|---:|---:|---:|---:|---|---|
| demos | `complex_hierarchy` | 112/112 | 1,022,729 | 552 | 13,109 | `58270f4e4f651093` | MATCH |
| demos | `ecc83-pp` | 20/20 | 51,955 | 35 | 2,194 | `5ac6e1e20abe4863` | MATCH |
| demos | `interf_u` | 197/200 | 28,295,293 | 3,285 | 40,833 | `9c43844c79abccca` | MATCH |
| demos | `kit-dev-coldfire-xilinx_5213` | 530/534 | 116,027,594 | 15,189 | 102,887 | `9a5311637b8df5ae` | MATCH |
| demos | `multichannel_mixer-unrouted` | 160/160 | 3,183,005 | 906 | 22,134 | `05b07cc65689a5f1` | MATCH |
| demos | `pic_programmer` | 125/125 | 6,497,388 | 1,507 | 14,658 | `f117a09b90b0a7df` | MATCH |
| demos | `StickHub` | 224/226 | 3,252,462 | 2,177 | 24,850 | `82e895f211c898a1` | MATCH |
| demos | `video` | 1424/1458 | 1,162,163,375 | 71,341 | 305,663 | `d8667a539a740314` | MATCH |
| krt | `cap_chain` | 4/4 | 3,252 | 4 | 635 | `024ff4874f0030f0` | MATCH |
| krt | `esp_prog` | 45/46 | 811,564 | 256 | 6,513 | `c1d2008059f487a6` | MATCH |
| krt | `fb_t2q_fresh` | 120/139 | 165,186,639 | 7,719 | 29,402 | `419cfa44a3a0e4a2` | MATCH |
| krt | `fb_t2q_human` | 115/139 | 134,491,893 | 4,680 | 23,129 | `83ddb138446eb23b` | MATCH |
| krt | `fb_t2q_pairs` | 120/139 | 165,186,639 | 7,719 | 29,402 | `563c37cf44d47e8f` | MATCH |
| krt | `fb_t2q_pairs2` | 118/139 | 131,317,767 | 6,154 | 26,007 | `0a48dfe6102c75a9` | MATCH |
| krt | `flat_hierarchy` | 127/127 | 5,616,402 | 1,067 | 14,323 | `1238ba8b574aa4b5` | MATCH |
| krt | `glasgow_revC` | 768/879 | 345,891,501 | 55,252 | 107,625 | `7ef94553fc963cce` | MATCH |
| krt | `haasoscope_pro_max_test` | 258/544 | 171,484,923 | 9,931 | 30,270 | `80da3cba20f3df2c` | MATCH |
| krt | `lvds_converter_dualclk` | 54/54 | 1,491,217 | 304 | 7,926 | `5c60da823454f6bb` | MATCH |
| krt | `orangecrab_ext_pll` | 526/740 | 182,433,253 | 19,006 | 61,660 | `c476e529e15bcbad` | MATCH |
| krt | `qfn_csi_underpad_diff` | 4/4 | 1,471,486 | 18 | 1,323 | `83f91e23ce3360f2` | MATCH |
| krt | `qfn_diffpair_escape` | 1/1 | 4 | 1 | 322 | `fc071c4d42d217e4` | MATCH |
| krt | `qfn_interior_pads` | 3/3 | 38 | 3 | 468 | `8dc7bf63837fe4a9` | MATCH |
| krt | `qfn_underpad_coupling` | 0/0 | 0 | 0 | 239 | `36097d1896f2e6a7` | MATCH |
| krt | `rp2350_fpga_eensy_prePlane` | 162/241 | 48,158,071 | 6,366 | 19,168 | `647e0b8103061674` | MATCH |
| krt | `sonde_u` | 66/66 | 1,088,695 | 246 | 7,732 | `8d3f279ce3a5c17a` | MATCH |
| krt | `splitflap_driver` | 201/201 | 8,826,666 | 2,213 | 33,930 | `7725cf59334ed3e7` | MATCH |
| krt | `tigard` | 288/311 | 14,068,434 | 2,203 | 36,162 | `454255e3fd525be4` | MATCH |
| krt | `ulx3s` | 617/831 | 431,538,635 | 10,584 | 75,873 | `cf53261f7b8d00e4` | MATCH |
| krt | `watchy` | 157/192 | 5,277,681 | 1,177 | 18,716 | `d18b3c96535a68f8` | MATCH |

## 4. Verification checklist

- `ctest --parallel 8`: **449/449 passed (100%)**, including new `tests/test_route_connection.cpp` (4 test cases, 460 assertions covering exact node order, exact `d <= dmin * 1.5 + 40` cut-off, `forward` boundaries with and without `known_tb`, early exit, scratch reuse, and 1/2/4-thread determinism) and all 3 cross-platform golden hashes unchanged (`test_golden.cpp`).
- `tools/determinism.py`: **PASS** across 6 fast demos (`1` vs `4` threads), 3 custom-rule corpus boards (`1` vs `4` threads), and `kit-dev-coldfire-xilinx_5213` (`1` vs `8` threads).
- `tools/ci_regression.py`: **PASS** on `default` (5 demos + 3 custom-rule boards) and `--baselines full` (all 8 demos, live KiCad 10.0.8 import + DRC, 0 new violations).
- `tools/incremental_check.py`: **PASS** on `pic_programmer` (`Q1` moved 3 mm, 0 unrouted, 0 new DRC).
- `tests/python/test_briefs.py`, `tools/check_options.py`, `tools/check_version.py --sources`: **PASS**.

## Verdict for Step S4

**Send to Step S4 as a verified exact candidate.** The patch is small (~140 lines across `src/router_internal.hpp` and `src/router_search.cpp`), strictly byte-identical on 29/29 boards, cuts `dist_to_pad` calls by **`83.5%`–`99.4%`** (`92.4%` across the 9 measured boards), cuts total tree-node visits (including incremental `add_target` work) by **`54.8%`–`99.0%`** (`89.7%` overall), cuts `FastDiv` decodes by **`68.0%`–`99.1%`** (`94.6%` overall), and eliminates **`99.95%`** of `near_tree` heap reallocations across both small nets and long trees. Exclusive-slot wall-time qualification on all 29 boards under the Step M2 PC timing protocol belongs in **Step S4**, where `glasgow_revC` (`4.11%` of total CPU in M5, `~5.6%` post-S1) and `kit-dev-coldfire-xilinx_5213` (`2.46%` in M5, `~4.2%` post-S1) are the primary timing targets.
