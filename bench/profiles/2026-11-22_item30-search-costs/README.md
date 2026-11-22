# Item 30 Step 0: function-level CPU profile on Lee's PC (2026-11-22)

Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, 126 GB Windows-reported RAM, Windows 11 Pro, PC in use) against `main` at commit `9ecbdb9` (after items 9, 10, 33, 34, 11) with Clang 23.1.6 (`-O3 -DNDEBUG -g -gcodeview -ffp-contract=off`, `/DEBUG:FULL`), KiCad 10.0.8 exported DSNs with `.kicad_pro`/`.kicad_dru` rules, and `--large-pages`.

Sampling method: unelevated Windows CPU sampler (`QueryThreadCycleTime` active-thread filter so parked worker threads are excluded, `StackWalk64` stacks symbolized with `llvm-symbolizer --inlining=true --demangle`). `FastDiv` (`src/astar_heap.hpp`, lines 191–209, coordinate decoding) is counted separately from `open_list` (`RadixHeap`, `QuadHeap`, `heap_key`, lines 1–187). For `ecc83-pp` (~15 ms run, dominated by process startup/teardown), a zero-startup 1 ms leaf RIP sampler was run over 200 repetitions.

Raw summary JSON: [step0_summary.json](step0_summary.json).

## Step 0 profile across all 8 KiCad demos (+ synthetic `interf_u-rules`)

| board | active samples | `open_main` | `open_heur` | `open_corr` | **`open_all`** | **`via_walk`** (`recent_via_near`) | **`open + via`** | `fast_div` | `search_window` body | other + OS |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` *(in-exe, 200 reps)* | 1,690 *(4,317 tot)* | — | — | — | **11.36%** *(4.45% tot)* | **0.00%** | **11.36%** | 0.71% | 22.49% | 65.44% |
| `StickHub` | 1,588 | 10.89% | 0.06% | 0.00% | **10.96%** | **0.13%** | **11.08%** | 2.39% | 25.19% | 61.34% |
| `multichannel_mixer-unrouted` | 2,366 | 13.23% | 0.04% | 1.01% | **14.29%** | **0.13%** | **14.41%** | 3.09% | 27.60% | 54.90% |
| `kit-dev-coldfire-xilinx_5213` | 15,638 | 11.83% | 1.76% | 0.22% | **13.82%** | **0.64%** | **14.46%** | 2.81% | 26.65% | 56.08% |
| `complex_hierarchy` | 1,368 | 15.50% | 0.00% | 0.07% | **15.57%** | **0.00%** | **15.57%** | 1.32% | 35.67% | 47.44% |
| `pic_programmer` | 2,124 | 15.02% | 0.00% | 0.66% | **15.68%** | **0.09%** | **15.77%** | 2.50% | 34.89% | 46.84% |
| `video` | 76,176 | 15.41% | 1.63% | 0.21% | **17.25%** | **0.85%** | **18.10%** | 2.29% | 36.62% | 42.99% |
| `interf_u` | 2,211 | 16.64% | 1.54% | 0.18% | **18.36%** | **1.36%** | **19.72%** | 1.81% | 37.13% | 41.34% |
| `interf_u-rules` *(synthetic)* | 2,581 | 19.91% | 0.50% | 0.23% | **20.65%** | **0.66%** | **21.31%** | 0.89% | 40.37% | 37.43% |

## Key observations

1. **The Step 0 stop rule ("under 15% on every one of the 8 demos") did not fire** (4 of 8 demos are 15.57%–19.72%, and synthetic `interf_u-rules` is 21.31%), so Steps 1 and 2 were implemented and measured in full ([bench/sweeps/2026-11-22_item30-integer-costs/](../../sweeps/2026-11-22_item30-integer-costs/README.md)).
2. **Both exact savings cited in item 30's rationale were already mostly absorbed on `main`:**
   - The `1e-4f` stale-entry tolerance in `search_window` was replaced by the 1-bit `kFlagExpanded` flag in item 9; only `corridor_search` (0.00%–1.01% of CPU) still had it.
   - The parent-chain via walk (`recent_via_near`) fell from ~10% (item 8) to **0.00%–1.36%** across all 8 demos after `#56` added the 1-byte `NodeRec::since_via` lower bound (`0.64%` on `coldfire`, `1.36%` on `interf_u`).
3. **On `kit-dev-coldfire-xilinx_5213`, `open_list + via_walk` is already only `14.46%`**, below the 15% per-expansion reduction bar even if both were cut to zero. Roughly 10–15% of `coldfire`'s CPU sits outside A* in `route_connection`'s `near_tree` / `std::sort` / `std::minmax_element` path (`vector_algorithms.cpp`), which is a separate future opportunity.
4. **Post-change profile on `interf_u` (`128/181` fixed-point int + `FRadixHeap`, 3,511 active samples):** `open_list` moved only from `18.36%` to `17.23%` and `search_window` body from `37.13%` to `36.31%`. The top lines are cache-miss loads (`via_check` `site_occ_`, `nodes[nb].seen`, `sites[c].own`, `nodes[n].since_via`), confirming the A* loop on Zen 5 is memory/cache-latency bound rather than floating-point ALU bound.
