# ADDS Asynchronous Bucketing: Deep Investigation

**Context:** High-performance external KiCad router research. Building on Delta-Stepping kernel optimizations for Metal (M5 Max) and HIP/ROCm (RX 9700 XT). Focus on Asynchronous Dynamic Delta-Stepping (ADDS) from Wang, Fussell, Lin (PPoPP 2021).

## 1. What is ADDS?

Asynchronous Dynamic Delta-Stepping (ADDS) is a GPU-oriented reformulation of Meyer & Sanders’ Δ-stepping algorithm. It addresses three major limitations of the popular Near-Far GPU SSSP method:

1. **Coarse buckets** (only Near and Far) → poor work efficiency.
2. **BSP model with barriers and double-buffering** → limited parallelism, especially on high-diameter graphs.
3. **Static / offline Δ selection** → suboptimal across diverse graphs and hardware.

ADDS introduces a sophisticated approximate priority queue (worklist) that remains efficiently implementable on GPUs. On an RTX 2080 Ti it delivered an average **2.9× speedup** over the best Near-Far implementation across 226 graphs from Lonestar and SuiteSparse. Later measurements on RTX 3090 reached ~3.5×.

**Paper:** Kai Wang, Donald Fussell, Calvin Lin. “A Fast Work-Efficient SSSP Algorithm for GPUs.” PPoPP 2021.  
**Source:** https://github.com/UCLA-VAST/adds (CUDA implementations in `ads_float` / `ads_int`).

## 2. Core Asynchronous Bucketing Design

### Multi-Bucket Circular Priority Queue
- Fixed **32 buckets** arranged as a circular priority queue.
- Priorities increase from the tail (highest priority / smallest distances) toward the head.
- When the highest-priority bucket empties, the Manager Thread Block advances head and tail pointers so the empty slot is reused.
- The Manager can allocate work from **multiple high-priority buckets** simultaneously (not restricted to a single head bucket).
- Result: much finer-grained approximation of a priority queue than Near-Far’s two buckets → fewer unnecessary edge relaxations.

### Manager Thread Block (MTB)
A single dedicated thread block acts as the central coordinator:

- Reads work items from buckets.
- Assigns batches of work to idle Worker Thread Blocks (WTBs) via **Assignment Flags (AFs)** stored in scratchpad memory.
- Manages all bucket metadata (`resv_ptr`, `read_ptr`, Write Completed Counter).
- Executes a custom dynamic memory allocator.
- Periodically gathers runtime statistics for dynamic Δ adjustment.
- Handles termination detection (two consecutive empty sweeps).

**Delegation pattern:** WTBs process vertices and *write* new work items into buckets, but they never *read* from the buckets themselves. Only the MTB reads. This converts a hard MRMW problem into something that is MRMW in functionality but SRMW in implementation cost.

### Asynchronous Concurrent Access Mechanism
Workers write concurrently without full barriers:

1. **Reservation pointer (`resv_ptr`)**: Each bucket maintains an atomically incremented pointer. A WTB obtains a unique index (or range) into the bucket array and writes there with no contention on the data slots.
2. **Write Completed Counter (WCC)**: Buckets are divided into N-word segments. After a write, the WTB issues a memory fence and atomically increments the WCC for that segment.
3. **Read pointer (`read_ptr`)**: Controlled by the MTB. The MTB only advances past a segment once the WCC indicates the data is fully written.
4. **Assignment Flags**: Idle WTBs poll a small AF in scratchpad. The MTB sets the flag with the location and size of the assigned work array. No global synchronization required for work distribution.

This design avoids double-buffering and BSP barriers, allowing continuous asynchronous progress.

### Dynamic Memory Management
- Buckets grow and shrink dynamically.
- Memory is allocated in **blocks of 64 K 32-bit words**.
- Each bucket holds an array of pointers to these blocks.
- A 32-bit index is split: high 16 bits select the block, low 16 bits give the offset inside the block (page-like indexing).
- Translation caches in scratchpad reduce indirection cost.
- The MTB owns all allocation/deallocation so workers stay focused on relaxation.

### Dynamic Δ Selection
- Initial heuristic (roughly proportional to average edge weight / average degree).
- Runtime adjustment by the MTB based on observed GPU utilization, memory divergence, and “clipping” (when too much work falls into the tail bucket, indicating loss of ordering).
- Increases Δ when under-utilized (more parallelism); decreases it when over-utilized or clipping occurs.
- Settling time prevents thrashing.
- Ablation studies showed that removing dynamic Δ drops the speedup from 2.9× to ~2.4×; limiting to two buckets drops it further.

## 3. Comparison with Near-Far and OrthoRoute-Metal

| Aspect                  | Near-Far                  | OrthoRoute-Metal                  | ADDS                                      |
|-------------------------|---------------------------|-----------------------------------|-------------------------------------------|
| Buckets                 | 2 (Near/Far)             | Simple current-bucket + defer    | 32 circular, dynamically sized            |
| Synchronization         | BSP + barriers           | Persistent + software grid barrier | Fully asynchronous (MTB + polling)       |
| Access pattern          | Double-buffered          | SIMD-compacted enqueue           | resv_ptr + WCC (true concurrent writes)   |
| Δ selection             | Offline                  | Fixed or simple                  | Runtime dynamic                           |
| Memory                  | Fixed arrays             | Fixed frontiers                  | Dynamic 64 K-word blocks                  |
| Work efficiency         | Lower                    | Good on lattices                 | Higher (finer priority)                   |
| Parallelism             | Limited by supersteps    | High (persistent)                | Highest (no barriers)                     |
| Implementation complexity | Low                    | Medium                           | Higher                                    |

OrthoRoute-Metal already demonstrates excellent results on regular PCB lattices with a simpler persistent + single-bucket-defer design. ADDS offers a path to higher work efficiency when the graph is less regular or when many long edges (vias) exist.

## 4. Relevance to PCB Routing Lattices

PCB routing graphs (Manhattan or octilinear lattices, multi-layer with via edges) have properties that make ADDS attractive:

- Bounded degree and relatively regular structure → the work-efficiency gains of multi-bucket scheduling are valuable.
- Repeated SSSP solves (PathFinder negotiation iterations, multi-source cost-to-go fields) → the cost of the MTB and dynamic memory can be amortized.
- Mix of short grid edges and longer via edges → light/heavy classification + multiple buckets helps.
- High-diameter or large ROI subgraphs → asynchronous execution avoids the parallelism collapse that BSP methods can suffer.

**Practical recommendation for `kr-gpu`:**
1. Start with the OrthoRoute-Metal style (persistent threads + simple Delta-Stepping buckets + SIMD/wavefront stealing). It is simpler and already proven on similar graphs.
2. Add multi-bucket support (even a fixed set of 8–16 buckets) as a second step.
3. Introduce an MTB-like coordinator only if profiling shows that barrier overhead or coarse buckets are the bottleneck.
4. Dynamic Δ is high-value once the basic multi-bucket structure exists; the utilization-based heuristic is straightforward to port.
5. Keep integer/fixed-point distances for determinism across Metal and HIP.

## 5. Multi-Backend Portability Notes

- **Metal (M5 Max)**: Unified memory simplifies the dynamic block allocator. SIMD groups can implement the WCC / segment completion efficiently. Persistent kernel + one “manager” threadgroup is natural.
- **HIP/ROCm (RX 9700 XT)**: Wavefront (32/64) operations replace SIMD primitives. LDS can hold Assignment Flags, small WCC arrays, and translation caches. Dynamic allocation still works but should be profiled carefully on discrete memory.
- **CUDA**: Reference implementation already exists in the UCLA-VAST repo.
- **Vulkan / SYCL / OpenCL**: More challenging; start with multi-bucket but synchronous or lightly asynchronous versions before full MTB delegation.

## 6. Key Takeaways for the KiCad Router

- ADDS shows that a sophisticated approximate priority queue *can* be made fast on GPUs by decoupling irregular control (MTB) from regular data-parallel relaxation (WTBs).
- The asynchronous bucketing mechanism (resv_ptr + WCC + AF polling) is the central innovation that removes BSP barriers while still providing multi-bucket work efficiency.
- For PCB lattices the simpler OrthoRoute-Metal design is the right first implementation; ADDS techniques are the logical next optimization layer once basic persistent Delta-Stepping is working and profiled.
- Hybrid use remains unchanged: GPU Delta-Stepping (Near-Far, OrthoRoute-style, or ADDS) supplies discrete guidance; any-angle refinement and arc fitting stay outside the kernel.

## 7. Recommended Next Steps

1. Study the CUDA source in https://github.com/UCLA-VAST/adds (`ads_int` preferred for fixed-point).
2. Prototype a multi-bucket (8–16) persistent Delta-Stepping kernel in Metal, using the existing OrthoRoute-Metal skeleton.
3. Add a simple utilization-based dynamic Δ.
4. Measure work efficiency (edges relaxed per net) and runtime against single-bucket and Near-Far baselines on synthetic multilayer lattices.
5. Port the winning configuration to HIP and integrate as an optional backend in the PathFinder / cost-to-go path.

**Primary references**
- Wang, Fussell, Lin. “A Fast Work-Efficient SSSP Algorithm for GPUs.” PPoPP 2021. (https://www.cs.utexas.edu/~lin/papers/ppopp21.pdf)
- Blog summary: https://lyleluo.github.io/posts/adds/
- Source: https://github.com/UCLA-VAST/adds
- Related: OrthoRoute-Metal kernel internals; Meyer & Sanders 2003; Davidson et al. Near-Far.

## 8. Source Implementation Notes (UCLA-VAST/adds)

Repository: https://github.com/UCLA-VAST/adds  
Primary directories: `ads_int` (integer distances, preferred for determinism) and `ads_float`.  
Key files: `wl.h` (worklist core), `kernel.cu` (SSSP + manager kernels), `support.cu`.

### Worklist Structure (`wl.h`)
- Fixed **NUM_BAG = 32** circular bags.
- Per-bag metadata:
  - `resv_ptr[bag]` — atomic reservation pointer for writers.
  - `done_work_count[bag]`, `write_done[]`, `read_done[]` — segment completion counters.
  - `bk_ptr_array[bag][]` — virtual-to-physical block translation.
- Memory: **BLOCK_SIZE = 64 KB** blocks; **SEG_SIZE = 256** words. Pre-allocation distance of 4 blocks.
- Assignment encoding: 64-bit `agm_buf` packs real pointer, size, grain, bag ID, and sequence bit.
- Separate manager roles inside the worklist logic:
  - **Read Manager** — consumes completed segments.
  - **Assign Manager** — hands work to idle warps/TBs via assignment packets; also drives dynamic Δ.
  - **Alloc Manager** — manages free block bitmap and translation caches.
- Dynamic Δ: `delta_info_broadcast` carries current shifted distance, delta shift, and bag. Adjusted based on utilization and low-delta violations.
- Thread-block cooperation (`tb_coop`) for high-degree vertices.

### Kernel Patterns (`kernel.cu`)
- Separate non-blocking streams: one for worklist initialization (`wl_kernel`), one for the main SSSP kernel.
- Workers call `wl.get_assignment()` to pull work; relax edges; push improved neighbors via `wl.push_work(dst_bag_id, dst)`.
- High-degree vertices: leader election with `__ballot_sync` + warp-level cooperative processing.
- Low-degree vertices: CUB `WarpScan` for redistribution within the warp.
- Integer version uses bit-packing for delta/bag/distance information; float version uses `atomicMin_float`.
- Degree-aware thresholds (`tb_coop_threshold`, `HOR_EDGE`) adapt to average degree.

### Concrete Async Bucketing Flow
1. Worker computes new distance → `dist_to_bag_id_int` maps it to a target bag.
2. `push_work`: leader of a matching-bag group does `atomicAdd` on `resv_ptr[bag]`, translates the virtual index through the block cache, writes the node, then `atomicAdd` on the segment’s `write_done` counter + fence.
3. Read Manager only advances past a segment when `write_done[seg] == SEG_SIZE`.
4. Assign Manager packages completed work into `agm_buf` entries; idle warps poll and claim them.
5. Alloc Manager keeps a free-block bitmap and refreshes translation caches so writers rarely stall.

### Portability Insights for Metal / HIP
- The **reservation pointer + completion counter** pattern is the most reusable piece and maps directly to atomic operations + shared memory / LDS.
- Manager roles can be realized as one or more dedicated threadgroups (or warps) that run persistently alongside workers.
- Full dynamic 64 KB block allocation with translation caches is powerful but heavy; a fixed multi-bucket design with simpler frontiers is a better first port.
- Degree-aware cooperative processing (high-degree leader + low-degree scan) is useful for PCB lattices that mix regular grid edges with higher-degree via nodes.
- Integer / fixed-point distances (as in `ads_int`) are strongly preferred for cross-backend determinism.

These source patterns confirm the paper’s design and give concrete templates for an optional higher-efficiency multi-bucket backend alongside the simpler OrthoRoute-Metal-style persistent kernel.

## 9. Comparison with Near-Far Baseline Code

### Source of the Baseline
In the UCLA-VAST/adds repository the Near-Far baseline is the **LonestarGPU / Galois** implementation (cloned during build and modified by `nf_int.patch` / `nf_float.patch`).  
It is *not* a clean-room reimplementation of Davidson et al.; it is the production-quality LonestarGPU SSSP that already uses a Near-Far-style worklist, then patched for:
- Newer GPU warp primitives (`ballot_sync`, etc.)
- Work-count instrumentation
- Dynamic Δ profiling kernel (`DELTA ≈ 32 * ave_wt / ave_degree`)
- Float support (`atomicMin_float`)

The `nv_int` / `nv_float` directories are separate NVIDIA/nvGRAPH baselines.

### Structural Differences

| Aspect | Near-Far (LonestarGPU baseline) | ADDS (UCLA-VAST) |
|--------|----------------------------------|------------------|
| **Buckets** | 2 (Near / Far) or a simple near-set + far-pile | Fixed circular queue of 32 bags |
| **Synchronization** | BSP supersteps + global barriers; double-buffering of worklists | Fully asynchronous; Manager Thread Block + Assignment Flags; no full barriers |
| **Write path** | Push into a worklist that is swapped at barrier | Atomic `resv_ptr` reservation + segment `write_done` completion counters |
| **Memory** | Pre-allocated fixed-size arrays | Dynamic 64 KB block allocator with virtual-to-physical translation caches |
| **Δ selection** | Offline heuristic (or user-specified); patched version adds a profiler | Runtime dynamic adjustment by the Assign Manager based on utilization |
| **Work distribution** | Worklist + optional load-balancing kernel; warp-level pushes | Dedicated Read / Assign / Alloc managers; degree-aware cooperative processing (high-degree leader + low-degree WarpScan) |
| **Priority fidelity** | Coarse (only two priority classes) | Finer-grained approximate priority queue |
| **Implementation complexity** | Lower; easier to port | Higher (managers, block allocator, caches) |
| **Performance (paper)** | Baseline | Average 2.9× faster on RTX 2080 Ti across 226 graphs |

### Algorithmic Consequences
- **Work efficiency**: Near-Far’s two-bucket design allows many vertices that are not near the current frontier to be processed early (or forces them into large Far piles). ADDS’s 32 bags + dynamic Δ keep the active set closer to the true priority order, reducing redundant edge relaxations.
- **Parallelism**: Near-Far’s BSP barriers serialize the pipeline. On high-diameter graphs or when the Near set becomes small, occupancy drops. ADDS’s asynchronous hand-off keeps workers busy.
- **Overhead**: Near-Far has almost no metadata traffic beyond the worklist itself. ADDS pays for reservation atomics, completion counters, translation caches, and manager logic. On regular, low-diameter lattices this overhead can be noticeable; on irregular or high-diameter graphs the work-efficiency gain usually dominates.

### Relevance to PCB Routing Lattices
PCB lattices (Manhattan / octilinear grids, ROI subgraphs, mixed short grid edges + longer via edges) sit between the two extremes:

- **Near-Far style** (or the even simpler OrthoRoute-Metal persistent + single-bucket-defer) is the better *starting point*. The graphs are regular, degrees are bounded, and ROI extraction already limits working-set size. Lower overhead wins.
- **ADDS-style multi-bucket** becomes attractive when:
  - Many negotiation iterations are run and residual redundant work accumulates.
  - Via edges create longer “jumps” that benefit from finer priority.
  - Multi-source cost-to-go fields expose more irregular frontiers.
- Practical path: implement a persistent Near-Far or OrthoRoute-Metal-style kernel first, then optionally add a lightweight multi-bag layer (8–16 bags) with reservation + completion counters. Full dynamic block allocation and three-manager design can wait until profiling justifies it.

### Key Takeaway
The Near-Far baseline code in the repository is a mature, optimized LonestarGPU worklist that already incorporates many practical GPU techniques (warp-level pushes, optional load balancing). ADDS’s advantage is not raw micro-optimization but the *asynchronous multi-bucket approximate priority queue*. For the KiCad router the simpler Near-Far / OrthoRoute-Metal pattern remains the recommended first implementation; the UCLA-VAST source provides a clear reference for the next efficiency layer.

## 10. Analysis of the Dynamic Delta Heuristic

### Static vs. Dynamic Δ

**Near-Far static heuristic** (Davidson et al. and LonestarGPU baseline):
- Offline / one-time calculation: \(\Delta \approx C \times \frac{\text{average edge weight}}{\text{average degree}}\)
- Typical constant \(C \approx 32\) (or similar small integer).
- Goal: produce a Δ that roughly balances work efficiency and parallelism for the whole run.
- Limitation: a single fixed value is rarely optimal throughout an SSSP execution. Early small frontiers prefer smaller Δ; large or irregular frontiers prefer larger Δ.

**ADDS dynamic Δ** (paper + source):
- Starts with a similar heuristic for the initial value.
- Then continuously adapts at runtime via the Assign Manager / Manager Thread Block.

### Runtime Adjustment Mechanism (from paper + `assign_manager` in `wl.h`)

The Assign Manager tracks two utilization metrics:
- `cur_A` — assigned work relative to available hardware capacity (normalized by number of warps and average degree to account for divergence).
- `cur_P` — work currently being processed.
- Both are smoothed with an exponential moving average.

**Adjustment policy**:
- **Increase Δ** when utilization is low (`cur_P` and total util below thresholds) and enough iterations / bag switches have occurred. Larger Δ groups more vertices into the active set, raising occupancy.
- **Decrease Δ** only after a sustained decline in utilization and when the previous smaller Δ did not produce excessive “low-delta violations” (skew). Smaller Δ improves priority fidelity and reduces redundant work.
- Changes are infrequent. After a change the manager waits a settling period measured in head-bucket switches (naturally scales with Δ).
- Short-term fluctuations are absorbed by varying the number of concurrent high-priority bags (`MAX_CON_BAG`, typically up to 4) rather than immediately changing Δ.

**Clipping avoidance** (critical lower bound):
- If Δ becomes too small, a large fraction of work is clipped into the tail bucket, destroying priority ordering.
- The system enforces that the tail bucket still holds ≥ ~65 % of assigned work. Below this point the heuristic refuses to shrink Δ further.
- Source tracks `low_delta_violations[]` per delta value to ban values that repeatedly cause high skew (`HIGH_CLIP ≈ 0.7`).

### Ablation Evidence
- Disabling dynamic Δ (static Δ only) drops ADDS’s advantage over Near-Far from ~3.5× to ~2.4× (RTX 3090).
- Disabling both dynamic Δ and multi-bucket (static Δ + 2 buckets) drops it further to ~2.2×.
- Dynamic Δ is therefore a meaningful contributor, especially on graphs whose diameter or weight distribution makes a fixed value suboptimal.

### Relevance to PCB Routing Lattices

PCB lattices (Manhattan / octilinear grids, ROI subgraphs, mixed short grid edges + longer via edges) have more regular structure than SuiteSparse graphs, but still exhibit phases:

- Early fan-out / pad escape: small frontier → smaller Δ preferred for work efficiency.
- Dense routing waves or multi-source cost-to-go fields: larger frontiers → larger Δ better for occupancy.
- Via edges and negotiation history can create non-uniform weight distributions.

**Practical recommendations for `kr-gpu`**:
1. **Start simple**: use a fixed, well-chosen Δ (Near-Far heuristic or empirically tuned for the lattice pitch and via costs). This is already sufficient for the OrthoRoute-Metal-style persistent kernel.
2. **Lightweight dynamic Δ**: once multi-bucket support exists, add a simple double/halve rule based on frontier size or observed occupancy. The settling period can be a fixed number of iterations.
3. **Full ADDS-style feedback**: the utilization + clipping + multi-bag damping logic is worth porting only if profiling shows that fixed-Δ versions leave significant performance on the table across different board sizes, densities, or PathFinder iteration counts.
4. Because PCB graphs are regular and ROI-limited, the absolute gain from dynamic Δ is expected to be smaller than on irregular high-diameter graphs, but the mechanism remains a low-risk, high-value optional optimization.

### Key Takeaway
The dynamic delta heuristic is ADDS’s way of tracking the moving optimum between work efficiency and parallelism. It is more sophisticated than Near-Far’s static formula and contributes measurably to the overall speedup. For the KiCad router it is a natural second-stage optimization after a solid persistent multi-bucket kernel is in place, not a prerequisite for the first high-performance implementation.

## 11. Examination of Exponential Moving Averages

### Role of EMAs in the Dynamic Δ Heuristic
The Assign Manager uses exponential moving averages to smooth the raw utilization signals (`cur_A` and `cur_P`) before they drive delta-increase or delta-decrease decisions. This prevents the controller from reacting to short-term noise and creates the hysteresis required for stable adaptation.

### Exact Implementation (from `wl.h`)

```c
#define CONFIG_AVE (1.0f / INC_DELTA_MIN_ITER)

float config_agg_A = 0.0f;
float config_agg_P = 0.0f;
unsigned config_agg_prof_iter = 0;

// Inside the profiling loop of assign_manager:
if (config_agg_prof_iter == 0) {
    config_agg_A = cur_A;
    config_agg_P = cur_P;
} else {
    config_agg_A = (1.0f - CONFIG_AVE) * config_agg_A + CONFIG_AVE * cur_A;
    config_agg_P = (1.0f - CONFIG_AVE) * config_agg_P + CONFIG_AVE * cur_P;
}
config_agg_prof_iter++;

float config_UTL = config_agg_A + config_agg_P;
```

- **Smoothing factor** \(\alpha = \text{CONFIG_AVE} = 1 / \text{INC_DELTA_MIN_ITER}\)
- Typical value of `INC_DELTA_MIN_ITER` is small (around 6), so \(\alpha \approx 1/6 \approx 0.167\).
- Effective memory length is roughly \(1/\alpha\) samples (a few profiling intervals).
- On the first sample the EMA is initialized to the raw value; thereafter the classic recursive form is used.
- After every successful delta change the aggregation counter is reset (`config_agg_prof_iter = 0`), forcing the EMA to re-learn from the new operating point.

### How the Smoothed Values Drive Decisions
- `config_agg_P < low_P` **and** `config_UTL < low_UTL` (and cooldown conditions satisfied) → increase Δ.
- Sustained high utilization after a forgiveness period → decrease Δ.
- The EMA therefore supplies the “sustained” part of the policy. Raw utilization spikes are ignored; only trends that persist for several iterations trigger a change.

### Design Rationale
- Utilization signals on a GPU are noisy (frontier size, warp divergence, memory stalls, concurrent bag count all fluctuate).
- An EMA with a short window gives enough smoothing to avoid thrashing while still reacting within a few bag switches—exactly the timescale on which the rest of the settling logic operates.
- Resetting the EMA after a delta change prevents the old average from biasing the next decision.

### Implications for a PCB-Lattice Implementation

For a lightweight adaptive-Δ controller in Metal or HIP the same pattern is useful and cheap:

1. Maintain two floating-point EMAs (or fixed-point equivalents) for “assigned work” and “processed work” (or simply frontier size / occupancy).
2. Choose \(\alpha\) in the range \(0.1\)–\(0.2\) (or \(1/N\) where \(N\) is the desired settling iterations).
3. Trigger double/halve of Δ only when the smoothed utilization crosses thresholds and a cooldown counter has expired.
4. Reset the EMAs after each Δ change.
5. Because PCB lattices are more regular than SuiteSparse graphs, the raw signals are already smoother; a modest \(\alpha\) (or even a simple moving average of the last 4–8 samples) is usually sufficient.

### Key Takeaway
The exponential moving averages are the noise-rejection component of ADDS’s utilization feedback loop. They are simple, low-overhead, and directly portable. In a KiCad-router kernel they form a natural part of any second-stage adaptive-Δ design, even if the full multi-manager, 32-bag machinery is not adopted.
