# Forward A* on captured and live video windows

Each captured request comes from the first negotiation pass, from a default-class net without a neck-down. The first qualifying search from each net was recorded when running a clipped concurrent batch with at most 32,768 layer-cells per fine window. The snapshot contains the directed legal track moves, eligible via sites and destinations, sources, goals, the heuristic and the costs of movement and bends. The replay derives via spacing from the path it builds, including the CPU's handling of reopened nodes. Expected output includes the ordered hash over every expanded node and popped priority, whether a window edge was reached, and the complete path.

The capture yielded 30 successful searches in 25 distinct original batch groups, with 14,431 expansions. Two paths changed layer. All 30 paths and settlement hashes matched on the C++ replay using the production radix heap and on the Apple M5 Max using a WGSL search with one lane per independent request. The GPU matched with both the original groups and with all the captured queries presented together. Twenty-three original groups supplied a single qualifying query, one supplied two and one supplied five. Gathering all queries in advance gives an optimistic screen. Capture preserved the complete control session and work counts. [Snapshot](video.zip) · [CPU capture](capture.inc) · [WGSL](search.wgsl)

To recapture, apply `instrument.py` to an isolated `cf53e5e` and run the [video DSN and options](../video/README.md) with one worker. For replay, extract the archive and run `python replay.py <extracted-directory>` with wgpu and NumPy. The host shares the heap operations from the adjacent corridor-batches experiment. Compile `cpu.cpp` with `-O3 -std=c++20 -ffp-contract=off -I<source>/src` and add `--cpu <binary> --output pc.json` to time five rotated rounds after a warm-up.

## Native integration

A separate build applies `live.py <isolated-source>` with native-via adjacent and compiles `glslc -O -DKR_FORWARD_STRICT live.comp -o forward.spv`. The working router builds a graph from the current window, sends it to Vulkan, and accepts the returned path, edge flag and expansion count through its normal search entry point. A bounded queue or pop quota returns the search to the CPU. The build does this only for supported small clipped negotiation windows on one worker. The optional weighted mode includes the actual history, occupancy, per-destination via cost and source g values. CPU and GPU share binary32 costs with fused contraction disabled for the shader cost calculations. `HR_FORWARD_VERIFY` reruns each accepted search through the original CPU loop to check expansion count, ordered trace, edge flag and every path node. Select the shader with `HR_FORWARD_SHADER`, use `HR_FORWARD_WEIGHTED` for later negotiation passes, or leave the shader unset for the CPU control. The [whole-route driver](route_ab.py) records both offloaded and offered searches, compares sessions across arms, and keeps startup and data preparation within whole-process time.

## Replay on StudyPC

Five rotated measured rounds after warm-up. Ryzen 9 9950X3D2 with Clang 23.1.6 Release and RX 9070 XT on Windows 11. The PC was available for normal use. [Raw samples](pc.json)

| Execution | Median ms | Range ms |
|---|---:|---:|
| Single CPU worker | 1.19 | 1.02–1.30 |
| GPU with the original batch groups | 194.69 | 191.38–228.54 |
| GPU with all requests in one dispatch | 53.31 | 52.20–57.37 |

GPU setup was 576 ms separately. All measured requests matched their live CPU checks. Combining the captured requests reduced dispatch overhead, but both GPU variants took longer than the CPU. This screen measures already-prepared requests. An integrated search also has to form the request from the live state.

## Congested costs and reproducible rounding

A second capture sampled the first 160 qualifying windows during negotiation passes 2 and 3, including solo windows. Each input contains the actual source costs and the occupancy and history costs used by its track and via relaxations. The C++ replay matched the production CPU in all 160 cases. On Apple Metal via wgpu's SPIR-V translation, the ordinary shader preserved every returned path but disagreed with the live ordered expansion trace in 18 of its 149 completed windows. Eleven hit the work limit. In the first mismatch, the CPU stored cost bits 1079891912 and the GPU stored 1079891911 at the same node and parent. Using a single rounded sum for `0.85 + 1.4142135 × 1.85` gives the latter value. The router rounds the product first.

The strict shader performs its nonnegative binary32 additions via integer significand alignment and round-to-nearest, ties-to-even. This forces each multiplication to round before its result reaches the next addition, and preserves the order of both additions around a bend. All 149 complete traces, counts, boundary flags and paths then matched; the same 11 returned to the CPU. The shader is experimental and exercised with the default nonnegative routing costs. [Per-window results and hashes](weighted-metal.json) · [First mismatch and a fallback case](weighted-examples.zip)

For all 160 inputs, run `weighted_capture.py <separate-source>`, build and route video using the settings above. Compile the two shaders with and without `-DKR_FORWARD_STRICT`. Run `python check_spirv.py <shader.spv> <capture-directory> results.json` for each (add `--record-mismatches` when measuring the ordinary shader). The probe uses the compute push-constant extension from wgpu-native.

## Whole routes on StudyPC

The strict live Vulkan shader ran in a complete router process, with one worker and large pages. The verification pass replayed each accepted window on the CPU. Three measured pairs per board followed, alternating variant and board order. StudyPC was available for ordinary use. The driver resumed after an interruption between rounds two and three. Every session matched the earlier KiCad-checked hash for that board. The CPU and GPU also agreed on every route's searches, expansions and connection counts. [All 21 trials](pc-routes.jsonl) · [KiCad imports with identical copper](../native-via/kicad.json)

| Board | CPU wall s, median [range] | GPU wall s, median [range] | GPU completed/offered | GPU expansions |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.122 [0.118–0.124] | 0.123 [0.114–0.125] | 0/0 | 0 |
| StickHub | 1.268 [1.250–1.273] | 3.379 [3.061–3.402] | 103/104 | 72,086 |
| video | 120.236 [117.549–122.567] | 140.328 [140.283–140.485] | 753/796 | 438,634 |

On video the GPU completed 438,634 of 642,481,426 fine expansions (0.068%). The 43 offered windows that hit a limit ran on the CPU. The integrated route took 16.7% longer by the median. StickHub also took longer. No window on ecc83-pp qualified and its timing ranges overlapped. These three boards screen this bounded implementation.
