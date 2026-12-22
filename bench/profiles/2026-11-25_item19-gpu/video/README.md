# Ordered GPU search on real video windows

On 2026-11-25 the RX 9070 XT reproduced the production fine backward search on three complete windows from the KiCad video demo, but took longer than the Ryzen 9 9950X3D2 in each replay. This is a screen on one board. The unit timed is one heuristic build returning all its lookups.

| Call and termination | Cells (width × height × layers) | Expansions | CPU ms, median [range] | Vulkan ms, median [range] |
|---|---|---:|---:|---:|
| 8, exhausted without reaching a source | 549 × 548 × 4 | 7,340 | 4.37 [4.34–4.45] | 54.53 [49.87–55.53] |
| 38, source cutoff | 205 × 317 × 4 | 20,445 | 2.13 [1.70–2.44] | 181.50 [158.67–265.17] |
| 12, expansion ceiling | 762 × 758 × 4 | 250,000 | 21.77 [21.62–23.51] | 1,449.27 [1,436.31–1,495.14] |

The census found 135 actual fine backward builds in one full single-worker route. Within each exit category we picked the smallest window by area, keeping input size manageable. The capture records direction-specific edge legality, cell and via costs, source and goal membership, and direction costs for every layer. All cells in each original window are present, including those the CPU never visited. The instrumented and census routes wrote the same canonical SES (SHA-256 `4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7`), reported 1,347/1,458 connections and 715,031,871 expansions. The DSN came from the earlier item 13 PC capture (SHA-256 `8b7fe85df3d2ff97d219c8ff90a2189f9e5348c6fa8f9bd606ba9bfeaec3f5c7`). This capture did not perform a new KiCad DRC import. [Census](calls.tsv) · [Complete snapshots](windows.zip)

The live CPU supplied an expected binary32 lookup at every cell, status, stopping priority, expansion count and a rolling 32-bit hash of the ordered (window-relative node, priority) trace. Every timed GPU replay matched those checks on all 3,773,732 cells combined. The CPU replay used the production C++ heuristic on the same frozen costs and also matched the live fields. Window-relative IDs preserve layer, row and column tie order. The GPU divides the open set into 64 indexed heaps; each lane supplies its smallest key and the workgroup chooses the global minimum. This avoids scanning the whole window per settlement. It still synchronizes for each settlement.

Windows 11 on Lee's PC, 16 cores / 32 logical processors, Clang 23.1.6 Release, driver 32.0.32029.2010, wgpu 0.31.1 over Vulkan. The PC was available for ordinary use. One CPU/GPU pair warmed each window, followed by five paired rounds in alternating order. Raw rows include the warm-up (round 0). The CPU timer covers the build and writing the complete host field; the GPU timer covers per-run buffer creation, upload of the same input, dispatch, completion polls and full host readback. Both reuse their process; the CPU reuses its scratch. GPU device/pipeline setup was a separate 579.35 ms once. Both start with materialized inputs; extracting those costs in a live GPU integration would also cost time. These are window timings, not a board speedup. [Raw PC runs](pc.json) · [CPU replay](cpu.cpp) · [GPU replay](replay.wgsl) · [Harness](bench.py)

## Reproduce

Extract `windows.zip` outside the checkout. From this directory in a Visual C++ developer PowerShell, using the Python environment documented in the parent README:

```powershell
clang++ -std=c++20 -O3 -DNDEBUG -ffp-contract=off -I ../../../../src cpu.cpp -o "$env:TEMP/video-cpu.exe"
$env:WGPU_BACKEND_TYPE = "Vulkan"
python bench.py "$env:TEMP/video-cpu.exe" pc.json path/to/window-8.bin path/to/window-38.bin path/to/window-12.bin
```

To recapture, run `python instrument.py <isolated-source-copy>` on CPU source at `cf53e5e`, then configure and build Release. Run from an empty output directory with the DSN hash above, `--threads 1 --large-pages --edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0` and the usual input/output arguments. The hook adds observation counters and enumerates snapshot costs after the selected builds. The headerless census columns are call, net index, phase, x0, y0, width, height, layers, expansions, build result and exhausted flag. Snapshot words are little endian uint32, with binary32 costs written as bits. The first ten words are width, height, layers, no-track mask, via enabled, expansions, build result, exhausted flag, trace hash and stopping priority. Eight direction costs per layer follow, then four words per cell (pass cost, via cost, eight direction bits plus source and goal flags, expected lookup).

## A parallel frontier and reconstruction of the cutoff

The second screen relaxes all currently active cells in parallel. Each cheaper positive binary32 distance queues its destination once for the next generation. At convergence, the host ranks finite cells by final distance plus the source-box heuristic, breaking ties by node ID. It applies the source cutoff or expansion budget to that static ordering, then returns every lookup. This replaces serial settlement with a hypothesis about which prefix the CPU actually visited. The experiment checks that hypothesis against the original live capture after each replay. [Shader](frontier.wgsl) · [Host reconstruction](frontier.py) · [PC evidence](pc-frontier.json)

| Call | Reconstructed lookups different | CPU ms, median [range] | Parallel GPU + host ms, median [range] |
|---|---:|---:|---:|
| 8 | 0 | 4.38 [4.32–4.53] | 22.51 [21.78–24.40] |
| 38 | 0 | 2.16 [1.81–2.37] | 29.95 [28.66–30.31] |
| 12 | 2,066,975 | 22.02 [21.25–22.54] | 182.09 [179.07–185.08] |

Same PC, input boundaries and five rotated measured rounds after warm-up. The GPU + host column includes readback and the host's classification (median 7.37, 8.15 and 53.63 ms). On call 12 both algorithms counted 250,000 expansions, but ranked final distances yielded stop-key bits 1149985808 against the live CPU's 1149962223. A count of uniquely ranked final distances cannot in general reconstruct the history of an ordered search, which can reopen a node. The CPU actually settled 243,405 distinct cells and revisited cells 6,595 times. On this window the full distances of exactly 243,405 cells have priority below the live cutoff; counting 250,000 distinct cells overshoots it. The [CPU diagnostic](diagnose_budget.py) runs the production heuristic on the frozen graph and counts settlement callbacks, with the same lookup and work checks as the timed CPU replay. [Count](budget-repeats.json) Returning this approximate field to the router would change its observable heuristic. Reproduce with the command above, replacing `bench.py` with `frontier.py`.

## Can a reachability filter screen out failed attempts?

Han et al. batched GPU breadth-first searches across VLSI nets; Merrill et al. packed graph frontiers for GPU traversal. We screened the size and outcome of such frontiers on the three existing four-layer captures. A host breadth-first replay seeded all goals and stopped at the first level containing a source or at exhaustion. It retained layer restrictions, via eligibility and passability, including the exception for source cells. A second replay allowed planar moves across edges regardless of the captured edge-clearance bit. This creates a superset of the captured backward graph. [Han et al.](http://dbancajas.github.io/files/iccad2011.pdf) · [Merrill et al.](https://research.nvidia.com/sites/default/files/pubs/2012-02_Scalable-GPU-Graph/ppo213s-merrill.pdf)

| Captured call | Relaxed outcome | Cells discovered | Frontier levels | Largest frontier | Original backward A* expansions |
|---|---|---:|---:|---:|---:|
| 8 | Exhausted, source unreachable | 7,340 | 128 | 210 | 7,340 |
| 38 | Source reachable | 130,276 | 114 | 1,960 | 20,445 |
| 12 | Source reachable | 481,802 | 847 | 1,956 | 250,000 |

Both replays returned these counts. For call 8 the visited bitmap of the captured-edge replay matched every finite entry of the original exhausted CPU field. Omitting planar clearance still gave a negative answer on that snapshot. For the other two, a positive answer leaves the existing cost, parent and budget decisions to the router. These are host operation counts on preselected captures. GPU elapsed time, scheduling, batch readiness and representation costs remain unmeasured. To skip a live search, a negative answer must cover every legal move on that exact window and the router must preserve window growth and expansion-budget accounting. [Checker](reachability.py) · [Input hashes and every frontier width](reachability.json)

The current field-enabled single-worker video report records 1,240 failed calls and 17,137,078 failed fine expansions, 2.67% of its 642,483,206 accepted fine expansions. Even perfect advance detection across those calls would target only that share of fine expansion count. The time cost per expansion and the backward search work are separate measurements. [Whole-video report](../native-engines/field-profile/m4-distance-comparison.zip)
