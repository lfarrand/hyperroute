# A GPU wavefront for HyperRoute's backward distance field

On 2026-11-25 an Apple M5 Max (Metal) and Lee's AMD Radeon RX 9070 XT (Vulkan) ran the same WGSL compute kernel. It computed the cost of reaching a goal from each cell of a small window. The comparison used the production `FineBackwardHeuristic` from `main` at `cf53e5e`. This is a correctness screen for plan item 19. End-to-end speed is still to be measured on Lee's PC.

| CPU reference on the same 40 synthetic windows | Different lookup values out of 1,371 |
|---|---:|
| Exhaust the window | 0 |
| Production stopping policy, source key + 16 and 250,000-expansion ceiling | 22 across 3 windows |
| Stop after three expansions, to exercise early termination | 1,102 |

A finished distance field can give a different answer from the heuristic the router actually queried. At early termination, the CPU returns settled distances where available and computes a lower bound from the stopping key elsewhere. That bound can change the forward heap order and which nodes a fixed budget visits. The 22 differences occurred on windows too small to hit 250,000 expansions. Identical lookup values for the full fields include 446 unreachable cells. This checks the public lookup after the CPU's rounding slack. It does not check raw internal distance bits, chosen copper or a complete SES. [CPU heuristic](../../../src/heuristic.hpp) · [Production call](../../../src/router_search.cpp) · [Metal capture](apple-metal.json) · [Vulkan capture](windows-vulkan.json)

## Where the time could come from

- **Independent connections.** On an earlier PC capture of `video`, the existing disjoint batches offered 1.079× negotiation expansion-work parallelism even with unlimited workers. That estimate holds the schedule and work fixed. Putting those same batches on a GPU leaves little work to run concurrently. Larger boards with wider independent regions need their own batch-width distribution. [CPU profile and batching analysis](../../../docs/PERFORMANCE.md#why-video-runs-on-one-thread-2026-11-22-lees-pc)
- **Distance fields.** They offer independent cells and no shared parent updates. The coarse and fine heuristics together accounted for 9.31% of active CPU samples on that same historical capture. This share includes more than the kernel tested here and is a sample of CPU activity, not elapsed wall time. It gives little reason to expect a distance-field substitution alone to deliver item 19. [CPU profile](../../profiles/2026-11-22_video-single-thread/README.md)
- **Expansion inside a single fine-search window.** This reaches the main search during negotiation and the late phases. An equal-cost proposal can still change the winning parent, incoming direction and recent-via state. The CPU uses a heap ordered by cost then node index, accepts strictly cheaper updates and can reopen a node. A GPU frontier that returns the same shortest distance alone does not establish the same route. Item 30's fixed-point search changed routed counts on four demos. Preserve the CPU's costs and ordering for the next replay. [Search loop](../../../src/router_search.cpp) · [Heap order](../../../src/astar_heap.hpp) · [Fixed-point experiment](../../../docs/PERFORMANCE.md#item-30-function-profile-and-fixed-point-search-costs-on-lees-pc-not-kept)

For a 3× end-to-end gain a kernel must remove at least two thirds of baseline wall time including all added costs. Even at 10× acceleration with free setup it must cover at least 74.1% of baseline wall time (`1 - f + f/10 <= 1/3`). The latest demo PC record gives a current functional reference for video of 715,034,267 expansions, 1,347 routed and zero new violations. Its author flags two distinct timing levels on the PC, so run a fresh paired control. [Demo record](../../history/pc/0013_2026-11-25_pr-98-explicit-pad-binding-on-windows-after-graphics-fixes_b9ea331.json)

## Reproduce the correctness check

Run these commands in this directory. The C++ program emits the fixtures and the CPU lookup values. The GPU check requires a hardware adapter. It prints the adapter and backend used. The recorded run used Apple Clang 21.0.0 and Python 3.11.18.

```sh
c++ -std=c++20 -O2 -ffp-contract=off -I ../../../src reference.cpp -o /tmp/item19-reference
python3 -m venv /tmp/item19-venv
/tmp/item19-venv/bin/python -m pip install wgpu==0.31.1 numpy==2.4.6
/tmp/item19-venv/bin/python check.py /tmp/item19-reference
```

On StudyPC, from this directory in a developer PowerShell with Clang and Python 3.11:

```powershell
clang++ -std=c++20 -O2 -ffp-contract=off -I ../../../src reference.cpp -o "$env:TEMP/item19-reference.exe"
py -3.11 -m venv "$env:TEMP/item19-venv"
& "$env:TEMP/item19-venv/Scripts/python.exe" -m pip install wgpu==0.31.1 numpy==2.4.6
$env:WGPU_BACKEND_TYPE = "Vulkan"
& "$env:TEMP/item19-venv/Scripts/python.exe" check.py "$env:TEMP/item19-reference.exe"
```

On StudyPC the two Vulkan runs produced identical reports. Windows and macOS also emitted identical CPU fixtures and reference lookups after CRLF was normalized to LF (SHA-256 `7337ae2c50baf5931c829bbedebc6411d3588298e72adde938fef47ba1676694`). With zero full-field mismatches on both GPUs, the differences against the capped CPU reference occur at the same cells on both.

The Windows run used the files from `a6b3dc2`, Clang 23.1.6 with the Visual C++ developer environment, Python 3.11.9 and Radeon driver 32.0.32029.2010. The CPU reported 16 cores and 32 logical processors. The experiment and its Python environment are under `D:/hr-gpu-item19-a6b3dc2`; the existing PC checkout was on a separate branch and the run used files exported from the experiment commit.

The seeded windows span one to four layers. They include blocked cells, ties, multiple goals, via-only windows and non-integral costs. The CPU supplies pre-rounded straight, diagonal and via edge costs. One workgroup relaxes the window synchronously for at most one pass per edge of a simple path; one pass reads only the preceding distances. Nonnegative costs are stored as binary32 bits with a separate unreachable test. Dispatches cover at most 256 cells and materialize all costs up front. Actual routing builds costs on demand, uses directional penalties and exact edge checks, and can stop early. This deliberately simple solver exposes those differences before investing in tiling or runtime integration.

## Next experiment

1. Capture actual `video` windows at the current CPU head with sources, goals, traversal permissions and costs, and CPU settled order and stopping key. Sample negotiation and post-negotiation separately, including small searches and budget exits. Count simultaneously ready nodes after removing parent dependencies and conflicting writes. Measure how much wall time those windows represent on the PC. That establishes whether a within-window kernel has enough work to justify dispatch.
2. For a promising replay, compare parents, directions, reopen decisions, expansion counts, stop state and returned path. Include tied costs, clipped windows, disallowed layer changes and via-spacing history. For a heuristic replay, require identical lookup bits including early exits. Repeat on Vulkan/Windows and Metal/macOS. Larger windows may amortize dispatch or overflow workgroup memory; record window dimensions, frontier width, bytes transferred and memory per window to identify that crossover.
3. Once a kernel passes replay and covers enough of the run, compare complete router processes on the same DSNs and options on Lee's PC, with initialization, upload, dispatch, waits and readback inside the timer. Keep the GPU work legal to skip for small inputs, with an identical CPU path. Run one router at a time, at least three interleaved rounds per variant, both suites, with `--large-pages`. Record medians and ranges for each of the 29 boards, SES equivalence, expansions, KiCad connectivity and new DRC. Apply the existing 3× `video` decision rule to those end-to-end measurements. [Plan item 19](../../../docs/PLAN.md#19-gpu-backend-spike-with-a-gono-go)
