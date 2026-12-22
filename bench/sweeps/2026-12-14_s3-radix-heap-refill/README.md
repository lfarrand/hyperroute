# Step S3: Cut radix-heap refill work (2026-12-14)

Evidence for **Step S3** ([docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md)), unlocked by Step M5: measure the baseline `RadixHeap` workload on real boards, eliminate the `pop()` bucket minimum scan and cut multi-entry refill work, verify 100% exact pop-order identity on replay streams and all 29 benchmark boards, and hand an exact candidate to **Step S4** for exclusive-slot PC timing.

> [!IMPORTANT]
> **No wall-clock speed claims.** Other workers shared Lee's PC during these runs, so wall-clock times are omitted here and are **not** speed evidence. Every figure in this report is a deterministic, machine-independent operation count or SHA-256 hash. Exclusive-slot 29-board PC timing belongs to **Step S4** under the Step M2 protocol.

## Motivation (from Step M5)

- Step M5 (`bench/profiles/2026-12-14_m5-post-112-profile/README.md`) measured `RadixHeap` at **`9.69%`** of active CPU across the 4 profiled boards (`video` `8.93%`, `coldfire` `9.11%`, `glasgow_revC` `13.71%`, `multichannel_mixer-unrouted` `14.09%`), rising to **`16%–20%`** once Step S1 removes the `#112` exact-copper overhead.
- Inside `RadixHeap::pop()`: bucket minimum scan (`astar_heap.hpp`) took **`1.54%–2.72%`** of total CPU, and bucket redistribution (`std::vector::push_back` + loop) took **`4.41%–7.14%`** (with `<vector>` emplace lines ranking #8 and #9 hottest lines across the entire router on `video`).

## Design implemented (`src/astar_heap.hpp`)

Replaces the 65-bucket base-2 (1-bit-per-bucket) `RadixHeap` with a **base-16 (4-bit-per-chunk) monotone radix heap with inline per-bucket minimum tracking**:

1. **Base-16 (4-bit) chunks (`16` chunks x `15` non-zero digits):** Keys strictly above `last_` are filed by the highest 4-bit chunk `c = (63 - clz(k ^ last_)) >> 2` (`0..15`) and digit `d = (k >> (c << 2)) & 15` (`1..15`). Because `k > last_`, `d >= 1` always and lexicographical `(c, d)` is an exact bucket ordering. Finding the lowest non-empty bucket takes two `std::countr_zero` calls over a `uint16_t chunk_mask_` and `uint16_t digit_mask_[16]`.
2. **Inline per-bucket minimum (`Bucket::min_key` + `Bucket::extra`):** Each non-empty bucket stores its minimum key inline and pushes only additional keys into `Bucket::extra`. An insert into an empty bucket writes `min_key` and sets the bitmask without touching heap memory; a single-entry `pop()` returns `min_key` with zero heap loads; and multi-entry refills already hold `m = from.min_key` removed from `from.extra`, eliminating **100%** of minimum-scan comparisons and removing the `if (!skipped)` branch.
3. **Counter-only bucket 0 (`b0_count_`) and O(1) chunk-0 duplicate buckets:** Every key in bucket 0 equals `last_`, so `b0_count_` replaces `buckets_[0]` (`std::vector`). Every key in chunk `c == 0` agrees on bits `4..63` and nibble `0`, so duplicate keys in chunk 0 settle directly into `b0_count_` with zero keys moved.
4. **Two-entry fast path and register-hoisted redistribution:** `n == 1` (`from.extra.size() == 1`, `27%–42%` of remaining multi-entry refills) avoids loop setup; larger refills hoist `data` and `n` out of `from.extra` (safe because every surviving key lands strictly below chunk `c`) and batch `chunk_mask_` updates.
5. **Low-heap (`low_`) preserved verbatim:** Keys pushed below `last_` (float rounding or weighted A*) still go to `QuadHeap low_` and pop first, keeping identical `low_pushes` and `low_pops`.

## Radix-width design screen (6 fast demos, byte-identical)

All five implementations produced 100% SHA-256 byte-identical `.ses` files and exact identical expansions across all 6 fast demos (`ecc83-pp`, `complex_hierarchy`, `multichannel_mixer-unrouted`, `StickHub`, `pic_programmer`, `interf_u`). Totals across the 6 boards:

| Variant | Multi-entry refills | Keys moved | Min-scan cmps | `vector::push_back` | Single-entry pops |
|---|---:|---:|---:|---:|---:|
| Baseline: Radix-2 (65 buckets) | 32,188,496 (100.0%) | 380,182,595 (100.0%) | 380,182,595 | 463,042,123 (100.0%) | 34,808,114 |
| Radix-2 + InlineMin + b0_count (64 buckets, 2.0 KiB) | 32,161,500 (99.9%) | 380,155,400 (100.0%) | 0 | 395,795,728 (85.5%) | 34,808,114 |
| Radix-4 + InlineMin + b0_count (96 buckets, 3.0 KiB) | 25,813,962 (80.2%) | 302,679,921 (79.6%) | 0 | 318,318,643 (68.7%) | 41,141,197 |
| Radix-8 + InlineMin + b0_count (148 buckets, 4.6 KiB) | 21,422,164 (66.6%) | 249,640,654 (65.7%) | 0 | 265,262,867 (57.3%) | 45,524,483 |
| Radix-16 + InlineMin + b0_count (240/256 buckets, 8.0 KiB) | 18,990,774 (59.0%) | 210,824,473 (55.5%) | 0 | 226,421,340 (48.9%) | 47,950,537 |

Base-16 (`W = 4`) hits the architectural sweet spot: zero division or lookup tables (`bit >> 2`, `c << 2`), a 64-byte control block (`last_`, `size_`, `b0_count_`, `chunk_mask_`, `digit_mask_[16]`), an 8.0 KiB bucket header array (~17% of Zen 5's 48 KiB L1d, with ~20–30 buckets active per search and zero heap allocation for singletons), and the largest drop in both refills and key moves without L1 thrashing.

## Exact operation counts: Baseline (Radix-2) vs Step S3 (Radix-16 + InlineMin)

Measured on current `origin/main` (`a8a4548a`) fresh KiCad 10.0.8 DSN exports across all 9 boards (all 8 KiCad demos + `glasgow_revC`). Every board produced **100% SHA-256 byte-identical `.ses`**, identical A* expansions, and identical `pushes`, `pops`, `low_pushes`, and `low_pops`.

| Board | Pushes | Pops | Low-heap falls | Multi refills (base -> S3, Δ) | Keys moved (base -> S3, Δ) | Min-scan cmps (base -> S3) | `vector::push_back` (base -> S3, Δ) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `video` | 2,762,842,729 | 2,027,707,027 | 206,762,154 | 870,628,667 -> 465,722,692 (-46.5%) | 12,767,835,143 -> 7,038,114,419 (-44.9%) | 12,767,835,143 -> 0 (-100%) | 15,323,915,718 -> 7,772,832,774 (-49.3%) |
| `glasgow_revC` | 708,292,180 | 614,296,232 | 33,492,616 | 284,561,614 -> 198,991,928 (-30.1%) | 3,925,937,825 -> 2,224,689,363 (-43.3%) | 3,925,937,825 -> 0 (-100%) | 4,600,737,389 -> 2,318,680,270 (-49.6%) |
| `kit-dev-coldfire-xilinx_5213` | 315,465,464 | 217,940,471 | 32,387,954 | 89,246,634 -> 52,524,870 (-41.1%) | 1,346,093,535 -> 776,221,255 (-42.3%) | 1,346,093,535 -> 0 (-100%) | 1,629,171,045 -> 873,684,127 (-46.4%) |
| `interf_u` | 59,361,044 | 50,018,039 | 4,179,945 | 22,406,998 -> 13,253,870 (-40.9%) | 268,284,852 -> 145,253,571 (-45.9%) | 268,284,852 -> 0 (-100%) | 323,465,951 -> 154,546,153 (-52.2%) |
| `pic_programmer` | 13,534,957 | 10,936,022 | 1,025,742 | 4,447,229 -> 2,621,497 (-41.0%) | 53,710,639 -> 31,669,067 (-41.0%) | 53,710,639 -> 0 (-100%) | 66,219,854 -> 34,252,693 (-48.3%) |
| `multichannel_mixer-unrouted` | 7,279,156 | 5,515,552 | 645,299 | 2,206,473 -> 1,184,605 (-46.3%) | 28,147,797 -> 16,544,104 (-41.2%) | 28,147,797 -> 0 (-100%) | 34,781,654 -> 18,291,784 (-47.4%) |
| `StickHub` | 6,403,125 | 5,165,641 | 114,163 | 2,459,716 -> 1,550,502 (-37.0%) | 22,628,756 -> 12,717,623 (-43.8%) | 22,628,756 -> 0 (-100%) | 28,917,718 -> 13,917,992 (-51.9%) |
| `complex_hierarchy` | 2,345,858 | 1,603,973 | 213,781 | 633,539 -> 364,151 (-42.5%) | 6,999,140 -> 4,378,289 (-37.5%) | 6,999,140 -> 0 (-100%) | 9,131,217 -> 5,111,519 (-44.0%) |
| `ecc83-pp` | 130,258 | 90,288 | 15,940 | 34,541 -> 16,149 (-53.2%) | 411,411 -> 261,819 (-36.4%) | 411,411 -> 0 (-100%) | 525,729 -> 301,199 (-42.7%) |
| **Total (9 boards)** | **3,875,654,771** | **2,933,273,245** | **278,837,594** | **1,276,625,411 -> 736,230,264 (-42.3%)** | **18,420,049,098 -> 10,249,849,510 (-44.4%)** | **18,420,049,098 -> 0 (-100%)** | **22,016,866,275 -> 11,191,618,511 (-49.2%)** |

Single-entry zero-heap-load pops rose from **46.8%** (`1,372,148,492`) to **65.1%** (`1,908,575,725`) of all pops across the 9 boards.

## 29/29 Byte-Identity & KiCad 10.0.8 DRC Proof

Comparing uninstrumented `origin/main` (`a8a4548a`) against the final uninstrumented Step S3 binary (`clang++ 24.0.0`, Release `-O3 -DNDEBUG -ffp-contract=off`) across all **8 KiCad demos** and all **21 KRT boards** (every board routed, imported into KiCad 10.0.8, and DRC-checked via `tools/bench.py`):

| Suite | Board | `.ses` SHA-256 (prefix) | SHA match | Expansions (base = S3) | KiCad routed | New DRC |
|---|---|---|---:|---:|---:|---:|
| demos | `ecc83-pp` | `5ac6e1e20abe` | YES | 51,955 | 20/20 | 0 |
| demos | `interf_u` | `9c43844c79ab` | YES | 28,295,293 | 197/200 | 0 |
| demos | `pic_programmer` | `f117a09b90b0` | YES | 6,497,388 | 125/125 | 0 |
| demos | `StickHub` | `82e895f211c8` | YES | 3,252,462 | 224/226 | 0 |
| demos | `multichannel_mixer-unrouted` | `05b07cc65689` | YES | 3,183,005 | 160/160 | 0 |
| demos | `complex_hierarchy` | `58270f4e4f65` | YES | 1,022,729 | 112/112 | 0 |
| demos | `kit-dev-coldfire-xilinx_5213` | `9a5311637b8d` | YES | 116,027,594 | 530/534 | 0 |
| demos | `video` | `d8667a539a74` | YES | 1,162,163,375 | 1424/1458 | 0 |
| krt | `cap_chain` | `024ff4874f00` | YES | 3,252 | 4/4 | 0 |
| krt | `esp_prog` | `c1d2008059f4` | YES | 811,564 | 45/46 | 0 |
| krt | `fb_t2q_fresh` | `419cfa44a3a0` | YES | 165,186,639 | 120/139 | 0 |
| krt | `fb_t2q_human` | `83ddb138446e` | YES | 134,491,893 | 115/139 | 0 |
| krt | `fb_t2q_pairs` | `563c37cf44d4` | YES | 165,186,639 | 120/139 | 0 |
| krt | `fb_t2q_pairs2` | `0a48dfe6102c` | YES | 131,317,767 | 118/139 | 0 |
| krt | `flat_hierarchy` | `1238ba8b574a` | YES | 5,616,402 | 127/127 | 0 |
| krt | `glasgow_revC` | `7ef94553fc96` | YES | 345,891,501 | 701/811 | 0 |
| krt | `haasoscope_pro_max_test` | `80da3cba20f3` | YES | 171,484,923 | 258/544 | 0 |
| krt | `lvds_converter_dualclk` | `5c60da823454` | YES | 1,491,217 | 54/54 | 0 |
| krt | `orangecrab_ext_pll` | `c476e529e15b` | YES | 182,433,253 | 521/735 | 0 |
| krt | `qfn_csi_underpad_diff` | `83f91e23ce33` | YES | 1,471,486 | 4/4 | 0 |
| krt | `qfn_diffpair_escape` | `fc071c4d42d2` | YES | 4 | 1/1 | 0 |
| krt | `qfn_interior_pads` | `8dc7bf63837f` | YES | 38 | 3/3 | 0 |
| krt | `qfn_underpad_coupling` | `36097d1896f2` | YES | 0 | 0/0 | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | `647e0b810306` | YES | 48,158,071 | 148/227 | 0 |
| krt | `sonde_u` | `8d3f279ce3a5` | YES | 1,088,695 | 66/66 | 0 |
| krt | `splitflap_driver` | `7725cf59334e` | YES | 8,826,666 | 201/201 | 0 |
| krt | `tigard` | `454255e3fd52` | YES | 14,068,434 | 267/290 | 0 |
| krt | `ulx3s` | `cf53261f7b8d` | YES | 431,538,635 | 613/827 | 0 |
| krt | `watchy` | `d18b3c96535a` | YES | 5,277,681 | 157/192 | 0 |

**Result:** `29/29` boards 100% SHA-256 byte-identical, exact identical expansions and searches, and **0 new KiCad 10.0.8 DRC violations**.

## Verification checklist

- `kr_tests` (411 test cases, 4,456,345 assertions): **PASS**, including all 3 golden session hashes (`crossing`, `smd-4-layer`, `reverse-conflict`) unchanged and new replay suite `tests/test_radix_heap.cpp` (comparing against `std::priority_queue` and pre-S3 base-2 `RadixHeap` across boundary, heavy equal-key, large-bucket, random non-monotone, and admissible/weighted 3D A* search traces).
- MSVC `cl.exe /std:c++20 /W4 /WX /permissive-` and Clang `-Wall -Wextra -Wpedantic -Werror`: **0 warnings**.
- Clang UBSan (`-fsanitize=undefined -fno-sanitize-recover=undefined`) replay stress driver: **PASS**.
- `tools/determinism.py` (`4t-a == 4t-b == 1t`) on 6 demos: **PASS**.
- `tools/ci_regression.py` (`default` baselines including the 3 `-rules` boards, and `--baselines full` on all 8 demos): **PASS**.
- `tests/python/test_briefs.py`, `tools/check_options.py`, `tools/check_version.py --sources`, `tests/python/test_tools.py`, `tests/python/test_corpus_krt.py`, `tests/python/test_checks.py`, `tests/python/test_hidden_windows.py`: **PASS**.

## Next step (Step S4)

Step S3 meets its exit criterion (exact pop-order identity on every replay stream and all 29 boards, `-100%` minimum-scan comparisons, substantial cuts to multi-entry refills, keys moved, and `vector::push_back` traffic) and is ready for **Step S4** exclusive-slot 29-board PC timing under the Step M2 protocol.
