# A* hot-path A/B on Lee's PC, 2026-11-21 (Plan item 33 count 1 + search-loop speedups)

Three interleaved rounds across all 8 KiCad 10.0.8 demos comparing `main` (`170c3ee`, unedited
Clang 23.1.6 Release build) against branch `item-33-astar-hot-path` (`889d84c`, same compiler and
flags). Not a benchmark history series; `tools/bench_history.py` does not read this folder.

- **Machine:** AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), 125.6 GB RAM, Windows 11, KiCad 10.0.8.
  The PC was in use throughout.
- **Compiler & build:** Clang `23.1.6` (`x86_64-pc-windows-msvc`, `-O3 -ffp-contract=off`), CMake
  `4.5.1`, Ninja, built outside the clone (`D:\hr-clang-2026-11-21\build` vs
  `D:\hr-opt-2026-11-21\build`).
- **Protocol:** Same pre-exported DSNs and `.kicad_pro`/`.kicad_dru` project rules for both
  variants; 3 rounds in varied board orders (forward, reverse, rotated), with `(base, opt)` /
  `(opt, base)` alternated on every board and round. Every pair checked byte-identical `.ses`
  SHA-256 and equal A* expansions.

## Changes measured together

1. Cost-first lower-bound pruning before track legality checks (plan item 33 count 1) and before
   via legality checks (`via_check`, `recent_via_near`, destination checks), plus inlined
   single-cell via-landing fast path (`src/router_search.cpp`).
2. Exact 1-byte `since_via` lower bound in `NodeRec` skipping `recent_via_near` parent-chain walks
   while staying exact under float re-parenting (`src/router_internal.hpp`, `src/router_search.cpp`).
3. Compact search state: `NodeRec` 32 B → 16 B (1-bit flags cleared from marked-node lists) and
   `SiteRec` 12 B → 8 B (`src/router_internal.hpp`, `src/router_search.cpp`, `src/router.cpp`).
4. `RadixHeap::pop()` O(1) non-empty bucket bitmask (`std::countr_zero`), single-element fast path,
   and direct return of the minimum key (`src/astar_heap.hpp`).
5. Per-item `need` AABB reject and early termination in `SpatialIndex::query` / `exact_ok` /
   `edge_blocker`, plus segment AABB reject in `segments_intersect` (`src/obstacles.hpp`,
   `src/geometry.cpp`, `src/router_search.cpp`).

## Results (all 8 demos, 3 interleaved rounds, router seconds)

| Board | Base median `[min..max]` (s) | Opt median `[min..max]` (s) | Speed-up (median / paired) | `exact_edge_checks` | `.ses` identical |
|---|---:|---:|---:|---:|---|
| `ecc83-pp` | 0.03 `[0.03..0.03]` | 0.02 `[0.02..0.02]` | **1.58×** (1.45×) | 30,380 → 7,783 | Yes (3/3) |
| `complex_hierarchy` | 1.12 `[0.98..1.18]` | 0.50 `[0.42..0.54]` | **2.27×** (2.27×) | 1,500,077 → 355,915 | Yes (3/3) |
| `multichannel_mixer-unrouted` | 2.12 `[1.86..2.25]` | 1.43 `[1.40..1.66]` | **1.48×** (1.32×) | 1,375,111 → 166,762 | Yes (3/3) |
| `pic_programmer` | 2.72 `[2.70..3.35]` | 1.52 `[1.52..1.81]` | **1.79×** (1.79×) | 4,259,603 → 853,676 | Yes (3/3) |
| `StickHub` | 7.30 `[7.19..8.25]` | 2.18 `[2.12..2.57]` | **3.34×** (3.34×) | 6,677,375 → 896,577 | Yes (3/3) |
| `interf_u` | 14.25 `[13.78..17.13]` | 10.11 `[10.07..12.60]` | **1.41×** (1.36×) | 7,751,232 → 1,824,791 | Yes (3/3) |
| `kit-dev-coldfire-xilinx_5213` | 134.32 `[113.49..139.64]` | 68.02 `[68.01..83.03]` | **1.97×** (1.68×) | 51,468,489 → 10,693,548 | Yes (3/3) |
| `video` | 370.24 `[342.16..374.68]` | 294.85 `[267.09..295.56]` | **1.26×** (1.27×) | 46,679,739 → 4,206,203 | Yes (3/3) |
| **Total (sum of medians)** | **532.10** | **378.63** | **1.41×** | **119.7 M → 19.0 M** | **8/8** |

Every board's ranges are non-overlapping (clear gain on all 8 boards), every expansion count equals
`main`, and every `.ses` file is byte-identical to `main`. Raw summary JSON is in `summary.json`.
