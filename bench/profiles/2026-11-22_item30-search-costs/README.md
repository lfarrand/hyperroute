# Item 30 Step 0: function-level CPU profile on Lee's PC (2026-11-22)

Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, 126 GB Windows-reported RAM, Windows 11 Pro, PC in use) against `main` at commit `9ecbdb9` (after items 9, 10, 33, 34, 11) with Clang 23.1.6 (`-O3 -DNDEBUG -g -gcodeview -ffp-contract=off`, `/DEBUG:FULL`), KiCad 10.0.8 exported DSNs with `.kicad_pro`/`.kicad_dru` rules, and `--large-pages`.

Sampling method: unelevated Windows CPU sampler (`QueryThreadCycleTime` active-thread filter so parked worker threads are excluded, `StackWalk64` stacks symbolized with `llvm-symbolizer --inlining=true --demangle`). Full stacks are classified so out-of-line helpers (such as `std::vector::push_back` called from `RadixHeap`) are attributed to their caller; `FastDiv` (`src/astar_heap.hpp`, lines 191–209, coordinate decoding) is counted separately from `open_list` (`RadixHeap`, `QuadHeap`, `heap_key`, lines 1–187); `open_main` attributes open-list samples inside `search_window`, `open_heur` inside `CoarseHeuristic`/`FineBackwardHeuristic`, and `open_corr` inside `corridor_search` outside `search_window`. `search_window` (incl. helpers) counts samples with `search_window` in the top 6 frames excluding `open_list`, `via_walk`, and `fast_div`. For `ecc83-pp` (~15 ms run, dominated by process startup/teardown), a zero-startup 1 ms leaf RIP sampler was run over 200 repetitions.

Raw summary JSON (exact source of every figure below): [step0_summary.json](step0_summary.json).

## Step 0 profile across all 8 KiCad demos (+ synthetic `interf_u-rules`)

| board | active samples | `open_main` | `open_heur` | `open_corr` | **`open_all`** | **`via_walk`** (`recent_via_near`) | **`open + via`** | `fast_div` | `search_window` (incl. helpers) | other + OS |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` *(in-exe, 200 reps)* | 1,690 *(4,317 tot)* | — | — | — | **11.36%** *(4.45% tot)* | **0.00%** | **11.36%** | 0.71% | 22.49% | 65.44% |
| `StickHub` | 1,568 | 11.03% | 0.06% | 0.00% | **11.10%** | **0.06%** | **11.16%** | 1.21% | 40.11% | 47.51% |
| `kit-dev-coldfire-xilinx_5213` | 15,568 | 11.88% | 1.77% | 0.22% | **13.88%** | **0.61%** | **14.49%** | 2.24% | 37.71% | 45.56% |
| `multichannel_mixer-unrouted` | 2,185 | 14.14% | 0.05% | 1.10% | **15.29%** | **0.05%** | **15.33%** | 2.56% | 38.90% | 43.20% |
| `complex_hierarchy` | 1,344 | 15.62% | 0.00% | 0.07% | **15.70%** | **0.00%** | **15.70%** | 1.34% | 51.86% | 31.10% |
| `pic_programmer` | 2,082 | 15.23% | 0.00% | 0.67% | **15.90%** | **0.10%** | **15.99%** | 1.83% | 51.10% | 31.08% |
| `video` | 75,842 | 15.45% | 1.63% | 0.21% | **17.30%** | **0.84%** | **18.14%** | 1.80% | 49.72% | 30.34% |
| `interf_u` | 2,198 | 16.74% | 1.55% | 0.18% | **18.47%** | **1.32%** | **19.79%** | 1.55% | 53.55% | 25.11% |
| `interf_u-rules` *(synthetic)* | 2,552 | 20.10% | 0.51% | 0.24% | **20.85%** | **0.55%** | **21.39%** | 0.63% | 53.96% | 24.02% |

## Key observations

1. **The Step 0 stop rule ("under 15% on every one of the 8 demos") did not fire** (5 of 8 demos are 15.33%–19.79%, and synthetic `interf_u-rules` is 21.39%), so Steps 1 and 2 were implemented and measured in full ([bench/sweeps/2026-11-22_item30-integer-costs/](../../sweeps/2026-11-22_item30-integer-costs/README.md)).
2. **Both exact savings cited in item 30's rationale were already mostly absorbed on `main`:**
   - The `1e-4f` stale-entry tolerance in `search_window` was replaced by the 1-bit `kFlagExpanded` flag in item 9; only `corridor_search` (0.00%–1.10% of CPU) still had it.
   - The parent-chain via walk (`recent_via_near`) fell from ~10% (item 8) to **0.00%–1.32%** across all 8 demos after `#56` added the 1-byte `NodeRec::since_via` lower bound (`0.61%` on `coldfire`, `1.32%` on `interf_u`).
3. **On `kit-dev-coldfire-xilinx_5213`, `open_list + via_walk` is already only `14.49%`**, below the 15% per-expansion reduction bar even if both were cut to zero. Roughly 10–15% of `coldfire`'s CPU sits outside A* in `route_connection`'s `near_tree` / `std::sort` / `std::minmax_element` path (`vector_algorithms.cpp`), which is a separate future opportunity.
4. **Post-change profile on `interf_u` (`128/181` fixed-point int + `FRadixHeap`, 3,511 active samples, leaf-frame classification):** `open_list` was `17.23%`, `via_walk` `1.20%`, and `search_window` body `36.31%`. The top lines are cache-miss loads (`via_check` `site_occ_`, `nodes[nb].seen`, `sites[c].own`, `nodes[n].since_via`), confirming the A* loop on Zen 5 is memory/cache-latency bound rather than floating-point ALU bound.
