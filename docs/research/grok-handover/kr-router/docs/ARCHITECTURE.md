# Architecture

## High-level flow

1. CLI parses arguments and invokes `Router`.
2. Temporary working copy of the input board is created.
3. `DeviceSelector` inspects the local system and chooses the most performant device for the phase
   (GPU Wave32 preferred for pathfinding/congestion; CPU+AVX for parsing/post-process/tiny boards).
4. Graph is built (fixed-point distances, hierarchical queues).
5. Persistent-thread Delta-Stepping runs on the selected backend using the zero-LDS helpers in `wavefront.hpp`.
6. Rip-up-and-reroute outer loop + post-processing.
7. Result is written (SES or updated `.kicad_pcb`).

## Key components

| Component              | Responsibility                                      | Status          |
|------------------------|-----------------------------------------------------|-----------------|
| `wavefront.hpp`        | Portable exclusive scan, reduce, steal, enqueue     | Implemented     |
| `DeviceSelector`       | Runtime device choice + scoring                     | Skeleton        |
| `Router`               | Orchestration, temp copy, I/O                       | Skeleton        |
| Specctra / .kicad_pcb  | Board interchange                                   | Planned         |
| GPU kernels            | Persistent Delta-Stepping (HIP/Metal/…)             | Planned         |
| CPU AVX path           | SIMD scans / queues for small boards                | Planned         |
| Tests                  | Catch2 unit + smoke                                 | Present         |
| Benchmark              | vs freerouting / fastroute / kicad-cli DRC          | Harness present |

## Backend strategy

- Always-available: CPU (AVX2 when detected).
- Primary GPU: HIP/ROCm (RDNA Wave32 locked) for the RX 9700 XT.
- Additional: Metal (Apple Silicon), CUDA, Vulkan/WGSL, SYCL/AdaptiveCpp.
- Selection is dynamic; the same algorithmic contracts are used everywhere.
