# Step S1: Board-wide exact-copper spatial index & integer fast-path (2026-12-14)

Evidence for **Step S1** (Plan item 40, unlocked by Step M5): eliminate the four exact-copper CPU bottlenecks identified by Step M5 (`41.17%` of active CPU across the M5 suite: `44.20%` on `video`, `41.98%` on `kit-dev-coldfire-xilinx_5213`, `26.10%` on `glasgow_revC`, `11.82%` on `multichannel_mixer-unrouted`) while preserving **100% SHA-256 byte-identical `.ses` output** and exact A* expansion counts on all 29 benchmark boards.

> [!IMPORTANT]
> **No wall-clock speed claims here.** Parallel work shared Lee's PC during implementation and verification, so wall-clock timings are intentionally omitted from this sweep record. Every metric below is a deterministic, machine-independent count (exact operation counters, A* expansions, KiCad 10.0.8 routed connections, new DRC violations, and `.ses` SHA-256 hashes). This byte-identical candidate hands off to **Step S4** for exclusive-slot 29-board PC timing under the Step M2 protocol.

## Changes targeting all four Step M5 sub-components

1. **MSVC initializer-list dispatch (`src/geometry.cpp`):** replaced 4- and 5-argument `std::min({...})` / `std::max({...})` calls in `orient`, `dist_segment_segment`, `seg_splits_against_solid`, and `segment_closer_than` with nested binary `std::min` / `std::max` (preserving exact IEEE-754 comparison order and `-ffp-contract=off`).
2. **Eliminate `O(N_nets)` net loop and per-net `std::lower_bound` (`src/router_internal.hpp`, `src/router_negotiate.cpp`):** replaced per-net `exact_items_` with a board-wide spatial index of 8 × 8-cell buckets (`exact_shift_ = 3`, doubled if `nl_ * bx * by > 1,000,000`) fronted by L1-resident 64-bit nonempty bitmaps (`std::countr_zero` scan):
   - **Default-class tracks (`ExactDefTrack`, 16 bytes — 4 per cache line):** per-layer buckets + `exact_def_bits_`, searched with tight default-class clearance radius `r_def` even on multi-class boards like `coldfire`.
   - **Non-default tracks (`ExactTrack`, 32 bytes — 2 per cache line):** per-layer buckets + `exact_wide_bits_`, allocated only when a board has wide or high-clearance classes and skipped in one branch when `exact_wide_count_ == 0`.
   - **Through vias (`ExactVia`):** separate 2D bucket grid + `exact_via_bits_` (vias span all layers; preserves vertex layer `l` and track half-width `qhw` for the `it.l == l` point-track check).
   - **Rare long steps (`ExactLongTrack`):** per-layer vector for steps with `|dx| > 1` or `|dy| > 1`.
   - **Incremental maintenance:** `stamp_net` updates the index single-threaded using per-net touched-bucket lists (`O(touched)` swap-and-pop removal); worker threads read the index strictly `const` and lock-free.
3. **Eliminate floating-point `sqrt` / exact geometry calls (`src/router_negotiate.cpp`):** for unit-step tracks and vias (`dx, dy ∈ {-1, 0, 1}`), `2 * dist^2 / g^2` is an exact integer (`unit_pt_seg_d2_twice`, `unit_seg_seg_d2_twice` whenever segment AABBs are strictly disjoint). Each query precomputes pure-integer `IntBounds` (`hi_box_d2`, `lo_pt_d2`, `hi_d2_twice`, `lo_d2_twice`) with a conservative `1e-9` safety band around `thr / g_` and falls back to the exact original `dist_point_segment` / `dist_segment_segment` / `len2 * g_` + `too_near` predicate inside the `1e-9` band or when unit-segment AABBs overlap (`gx == 0 && gy == 0`).
4. **Multi-class `track_occupancy` acceleration (`coldfire` `8.53%` in M5):** `track_occupancy` queries `vertex_exact_conflict(..., is_via=false, check_track=true)` directly against the board-wide index, splitting default-class tracks from wide-class tracks so default-class scans stay tight and pure-integer.

## Exact operation-count reductions (all 8 KiCad demos + `glasgow_revC`)

Measured with side-by-side instrumented builds of `origin/main` (`a8a4548a`, identical router C++ to `1e349e14`) vs `step-s1-exact-copper-rim` (AMD clang 24.0.0git, Release, `-ffp-contract=off`). Every row verified 100% SHA-256 `.ses` byte-identity and identical A* expansion/search/query counts.

| board | exact queries | `net_loop` iters (base → S1) | `lower_bound` calls (base → S1) | items scanned (base → S1, Δ) | exact FP geom / `sqrt` calls (base → S1, Δ) |
|---|---:|---:|---:|---:|---:|
| `ecc83-pp` | 780 | 7,485 → **0** | 2,188 → **0** | 19,676 → 11,864 (-39.70%) | 19,676 → **0** (-100.00%) |
| `complex_hierarchy` | 87,048 | 2,876,781 → **0** | 793,540 → **0** | 4,761,554 → 1,533,760 (-67.79%) | 3,898,889 → **0** (-100.00%) |
| `multichannel_mixer-unrouted` | 192,227 | 8,362,597 → **0** | 1,630,628 → **0** | 8,288,237 → 3,502,354 (-57.74%) | 8,078,904 → **0** (-100.00%) |
| `StickHub` | 195,507 | 4,915,184 → **0** | 2,061,290 → **0** | 13,596,381 → 3,695,819 (-72.82%) | 11,795,167 → **0** (-100.00%) |
| `pic_programmer` | 403,041 | 17,120,591 → **0** | 2,889,923 → **0** | 15,671,293 → 5,264,210 (-66.41%) | 14,184,549 → **0** (-100.00%) |
| `interf_u` | 3,108,076 | 259,242,515 → **0** | 50,755,543 → **0** | 281,362,646 → 65,206,363 (-76.82%) | 248,365,332 → **0** (-100.00%) |
| `kit-dev-coldfire-xilinx_5213` | 11,734,062 | 1,657,505,062 → **0** | 487,306,603 → **0** | 1,393,716,182 → 220,588,502 (-84.17%) | 843,922,525 → **0** (-100.00%) |
| `video` | 70,654,385 | 21,034,896,218 → **0** | 4,943,176,193 → **0** | 10,715,408,178 → 1,676,752,781 (-84.35%) | 6,769,223,598 → **0** (-100.00%) |
| `glasgow_revC` | 11,113,131 | 1,947,178,646 → **0** | 321,230,278 → **0** | 1,702,798,959 → 265,921,944 (-84.38%) | 844,394,088 → **0** (-100.00%) |
| **Total (9 boards)** | **97,488,257** | **24,932,105,079 → 0 (-100.00%)** | **5,809,846,186 → 0 (-100.00%)** | **14,135,623,106 → 2,242,477,597 (-84.14%)** | **8,743,882,728 → 0 (-100.00%)** |

### Breakdown of S1 item outcomes

| board | buckets visited | items scanned | AABB `box_d2` rejects | `pt_d2` accepts | exact-int `d2_twice` rejects | exact-int `d2_twice` accepts | FP boundary/overlap fallbacks |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 2,052 | 11,864 | 11,212 | 144 | 276 | 232 | 0 |
| `complex_hierarchy` | 269,664 | 1,533,760 | 1,433,174 | 20,847 | 27,986 | 25,690 | 0 |
| `multichannel_mixer-unrouted` | 619,430 | 3,502,354 | 3,297,857 | 41,390 | 67,178 | 88,364 | 0 |
| `StickHub` | 794,069 | 3,695,819 | 3,394,308 | 35,923 | 142,496 | 92,342 | 0 |
| `pic_programmer` | 1,084,855 | 5,264,210 | 4,734,892 | 130,548 | 167,180 | 198,773 | 0 |
| `interf_u` | 12,482,784 | 65,206,363 | 61,178,413 | 1,288,909 | 1,450,430 | 1,101,852 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 45,656,503 | 220,588,502 | 203,318,984 | 4,089,183 | 7,104,618 | 3,685,955 | 0 |
| `video` | 307,198,236 | 1,676,752,781 | 1,578,156,828 | 22,410,197 | 37,812,157 | 32,081,374 | 0 |
| `glasgow_revC` | 57,973,334 | 265,921,944 | 240,679,480 | 2,316,001 | 15,227,202 | 3,143,282 | 0 |

## 29/29 Byte-Identity & Zero-DRC Proof

Every board below matches `origin/main` with **identical SHA-256 `.ses`**, **identical A* expansions & searches**, **identical KiCad 10.0.8 routed/via counts**, and **0 new KiCad DRC violations**.

### Suite 1: All 8 KiCad demos (`tools/bench.py --demos`)

| board | KiCad routed | vias | new DRC | expansions (`= origin/main`) | `.ses` SHA-256 (prefix) | byte-identical |
|---|---:|---:|---:|---:|---|---|
| `ecc83-pp` | 20/20 | 0 | 0 | 51,955 | `5ac6e1e20abe` | YES |
| `complex_hierarchy` | 112/112 | 0 | 0 | 1,022,729 | `58270f4e4f65` | YES |
| `multichannel_mixer-unrouted` | 160/160 | 41 | 0 | 3,183,005 | `05b07cc65689` | YES |
| `StickHub` | 224/226 | 51 | 0 | 3,252,462 | `82e895f211c8` | YES |
| `pic_programmer` | 125/125 | 5 | 0 | 6,497,388 | `f117a09b90b0` | YES |
| `interf_u` | 197/200 | 88 | 0 | 28,295,293 | `9c43844c79ab` | YES |
| `kit-dev-coldfire-xilinx_5213` | 530/534 | 287 | 0 | 116,027,594 | `9a5311637b8d` | YES |
| `video` | 1424/1458 | 935 | 0 | 1,162,163,375 | `d8667a539a74` | YES |

### Suite 2: All 21 KRT corpus boards (`tools/bench.py --boards bench/corpus/krt`)

| board | KiCad routed | vias | new DRC | expansions (`= origin/main` & `krt-boards/0008`) | `.ses` SHA-256 (prefix) | byte-identical |
|---|---:|---:|---:|---:|---|---|
| `cap_chain` | 4/4 | 0 | 0 | 3,252 | `024ff4874f00` | YES |
| `esp_prog` | 45/46 | 16 | 0 | 811,564 | `c1d2008059f4` | YES |
| `fb_t2q_fresh` | 120/139 | 116 | 0 | 165,186,639 | `419cfa44a3a0` | YES |
| `fb_t2q_human` | 115/139 | 78 | 0 | 134,491,893 | `83ddb138446e` | YES |
| `fb_t2q_pairs` | 120/139 | 116 | 0 | 165,186,639 | `563c37cf44d4` | YES |
| `fb_t2q_pairs2` | 118/139 | 103 | 0 | 131,317,767 | `0a48dfe6102c` | YES |
| `flat_hierarchy` | 127/127 | 2 | 0 | 5,616,402 | `1238ba8b574a` | YES |
| `glasgow_revC` | 701/811 | 308 | 0 | 345,891,501 | `7ef94553fc96` | YES |
| `haasoscope_pro_max_test` | 258/544 | 74 | 0 | 171,484,923 | `80da3cba20f3` | YES |
| `lvds_converter_dualclk` | 54/54 | 21 | 0 | 1,491,217 | `5c60da823454` | YES |
| `orangecrab_ext_pll` | 521/735 | 131 | 0 | 182,433,253 | `c476e529e15b` | YES |
| `qfn_csi_underpad_diff` | 4/4 | 3 | 0 | 1,471,486 | `83f91e23ce33` | YES |
| `qfn_diffpair_escape` | 1/1 | 0 | 0 | 4 | `fc071c4d42d2` | YES |
| `qfn_interior_pads` | 3/3 | 0 | 0 | 38 | `8dc7bf63837f` | YES |
| `qfn_underpad_coupling` | 0/0 | 0 | 0 | 0 | `36097d1896f2` | YES |
| `rp2350_fpga_eensy_prePlane` | 148/227 | 37 | 0 | 48,158,071 | `647e0b810306` | YES |
| `sonde_u` | 66/66 | 3 | 0 | 1,088,695 | `8d3f279ce3a5` | YES |
| `splitflap_driver` | 201/201 | 122 | 0 | 8,826,666 | `7725cf59334e` | YES |
| `tigard` | 267/290 | 105 | 0 | 14,068,434 | `454255e3fd52` | YES |
| `ulx3s` | 613/827 | 177 | 0 | 431,538,635 | `cf53261f7b8d` | YES |
| `watchy` | 157/192 | 52 | 0 | 5,277,681 | `d18b3c96535a` | YES |

### Additional modes & regression gates

| check | result | expansions (`= origin/main`) | `.ses` SHA-256 (prefix) | new DRC |
|---|---|---:|---|---:|
| `kit-dev-coldfire-xilinx_5213 --escape-planner` | IDENTICAL (`534/534`) | 225,667,907 | `6af056ead68c` | — (byte-identical to `main`) |
| `StickHub --keep-pours` (`kicad_roundtrip.py` + `check_stickhub_refill.py`) | IDENTICAL (`102` router, `0` GND pad pairs lost) | 913,586 | `760422a6eae3` | 0 |
| `StickHub --wide-batch` | IDENTICAL (`222/226`) | 9,516,293 | `caed9360d3c8` | — |
| `pic_programmer --wide-batch` | IDENTICAL (`125/125`) | 3,186,368 | `1da7c40ff29b` | — |
| `interf_u --wide-batch` | IDENTICAL (`199/200`) | 33,220,727 | `6a24cf37fae8` | — |
| `pic_programmer` incremental (`--part Q1 --dy 3`, CI gate) | PASS (`0` unrouted) | 23,163 | — | 0 |
| `pic_programmer` incremental (`--part U2 --dx 2`, `--only-parts U2 --drop-dangling`) | IDENTICAL (`69/69`) | 437,823 | `04bb1b19f190` | 0 |
| Rule-fidelity corpus (`pic_programmer-rules`, `complex_hierarchy-rules`, `StickHub-rules`) | IDENTICAL (3/3) | 6,117,335 / 1,080,866 / 11,224,521 | `6712190c76f7` / `fd62ceebf9d3` / `c3073d270e1c` | 0 |
| `tools/ci_regression.py` (default 8-board CI gate & `--baselines full` 8 demos) | PASS (both) | exact match | — | 0 |
| `tools/determinism.py --threads 4 --project-rules` (5 fast demos) | PASS (5/5 identical across threads) | exact match | — | — |
| `ctest -j 12` (Catch2 + golden hashes + Python tools) | PASS (447/447, 3/3 golden hashes unchanged) | — | — | — |
