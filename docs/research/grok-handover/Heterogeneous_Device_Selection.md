# Heterogeneous Device Selection for the KiCad Trace Router

**Context**: The router must inspect the local system at runtime and choose the most performant device (CPU or specific GPU) for each task or phase. Different operations may prefer different devices (e.g., irregular graph search on GPU, sequential DRC or small-board work on CPU). Multi-backend support (Metal, HIP/ROCm, CUDA, Vulkan, SYCL, OpenCL) is required.

This document outlines the detection layer, affinity model, runtime scheduler, and integration points with the existing Rust workspace and GPU kernel foundations.

## 1. Device Detection & Enumeration Layer

At startup (or on first use), enumerate all available compute devices across backends.

### Backend-Specific Enumeration

| Backend | Key APIs | Properties to Capture |
|---------|----------|-----------------------|
| **HIP/ROCm** | `hipGetDeviceCount`, `hipGetDeviceProperties` | Name, totalGlobalMem, multiProcessorCount, warpSize, maxThreadsPerBlock, clock rates, LDS limits |
| **CUDA** | `cudaGetDeviceCount`, `cudaGetDeviceProperties` | Similar to HIP |
| **Metal** | `MTLCopyAllDevices()`, device properties | Name, recommendedMaxWorkingSetSize, maxThreadsPerThreadgroup, hasUnifiedMemory |
| **OpenCL** | `clGetPlatformIDs`, `clGetDeviceIDs`, `clGetDeviceInfo` | Type (CPU/GPU), maxComputeUnits, globalMemSize, localMemSize |
| **SYCL** | `sycl::device::get_devices()`, selectors | Vendor, type, max work-group size, global memory |
| **Vulkan Compute** | `vkEnumeratePhysicalDevices`, properties | Queue family compute support, memory heaps |
| **CPU** | `std::thread::hardware_concurrency()`, sysconf or platform APIs | Core count, cache sizes, SIMD width (AVX-512 / NEON), memory bandwidth estimate |

### Normalized Device Descriptor

```rust
struct DeviceInfo {
    id: DeviceId,
    backend: BackendKind,          // Hip, Cuda, Metal, OpenCL, Sycl, Vulkan, Cpu
    name: String,
    device_type: DeviceType,       // DiscreteGpu, IntegratedGpu, Cpu
    compute_units: u32,
    global_memory_bytes: u64,
    local_memory_bytes: u64,       // LDS / shared
    max_workgroup_size: u32,
    wavefront_size: u32,           // 32 or 64
    peak_memory_bandwidth_gbs: f32, // estimated or queried
    peak_compute_flops: f64,       // rough
    has_unified_memory: bool,
    is_available: bool,
}
```

Store the list in a process-wide `DeviceRegistry`. Prefer discrete GPUs over integrated, and higher compute units / memory for large tasks.

## Precedents & References

- **OrthoRoute / OrthoRoute-Metal**: GPU primarily for PathFinder SSSP and via kernels; CPU for orchestration. Automatic provider selection (CUDA → Metal → Vulkan → CPU). Persistent kernels with SIMD block stealing. Good model for hybrid routing.
- **FastGR (VLSI global routing)**: GPU for batch pattern routing, CPU for maze; task-graph scheduler for hybrid load balancing. Reported ~2.5× overall speedup.
- **StarPU**: Mature runtime for task-graph scheduling across CPU/GPU with performance models, data-transfer awareness, HEFT, and work-stealing. Useful reference even if not a dependency.
- **Academic hybrid routing**: Short/high-bandwidth nets often preferred on GPU (BFS-like); longer or more irregular nets on CPU (A*).

## 2. Task Classification & Affinity Model

Classify routing phases by characteristics that influence device preference.

| Task / Phase | Parallelism | Memory Pattern | Irregularity | Typical Preference | Notes |
|--------------|-------------|----------------|--------------|--------------------|-------|
| Board parsing / S-expression | Low | Sequential | Low | **CPU** | I/O bound |
| Netlist / geometry build | Medium | Random | Medium | CPU or GPU | Small boards stay CPU |
| Hierarchical queue / Delta-Stepping SSSP | Very high | Irregular + LDS | High | **Best GPU** | Persistent kernel, block stealing |
| Cost-field / multi-source distance | High | Regular | Medium | GPU | Good vectorization |
| Rip-up & reroute negotiation | High | Mixed | High | GPU | Congestion updates |
| Detailed any-angle / polygonal expansion | Medium-High | Irregular | High | GPU or CPU | Depends on board size |
| Topola-style navmesh / arc post-processing | Medium | Geometric | Medium | CPU or GPU | Constrained Delaunay often CPU-friendly |
| Length / diff-pair tuning | Medium | Sequential per net | Low | CPU | Constraint solving |
| Local DRC checks | Medium | Localized | Medium | CPU | Or GPU for bulk clearance |
| Full KiCad DRC via kicad-cli | External | - | - | CPU (process) | Orchestration only |
| Final SES / .kicad_pcb write | Low | Sequential | Low | **CPU** | |

### Selection Heuristics (Initial)

1. **Board size / density threshold**: Below N nodes or M edges → prefer CPU for most phases (overhead dominates).
2. **Device capability filter**: Require sufficient global memory and LDS for the working set. Discard devices that cannot hold the graph or ROI.
3. **Throughput estimate**:
   - Use a small micro-benchmark (e.g., process 10k–100k edges of a synthetic or real subgraph) on candidate devices at first encounter of a task type.
   - Or a simple cost model: `estimated_time = (work_units / peak_throughput) * irregularity_penalty + data_transfer_cost`.
4. **Historical performance**: Cache measured times per (task_type, device, board_size_bucket) and reuse.
5. **Contention awareness**: If a GPU is already busy with another phase, fall back or queue.
6. **User override**: `--device=hip:0` or `--prefer-cpu` flags.

## 3. Runtime Scheduler

```rust
struct Scheduler {
    registry: DeviceRegistry,
    affinity_cache: HashMap<(TaskKind, DeviceId), f64>,  // measured throughput
    microbench_done: HashMap<TaskKind, bool>,
}

impl Scheduler {
    fn select_device(&mut self, task: &TaskDescriptor) -> DeviceId {
        // 1. Filter capable devices
        // 2. Score by estimated time or cached throughput
        // 3. Prefer higher score; break ties by memory, then discrete over integrated
        // 4. Fall back to CPU if no suitable GPU or overhead too high
    }

    fn run_microbenchmark(&mut self, task_kind: TaskKind, device: DeviceId);
}
```

### Dispatch Flow

1. Phase starts → build `TaskDescriptor` (work estimate, data volume, preferred characteristics).
2. `scheduler.select_device()` returns best `DeviceId`.
3. Backend-specific executor launches the kernel or CPU function.
4. Record actual time for future decisions (EMA update).
5. Data movement only when crossing devices (keep hot data resident when possible).

## 4. Integration with Existing Architecture

- **Rust workspace**: New crate `kr-runtime` or extend `kr-gpu` with a `DeviceRegistry` + `Scheduler`. CPU path lives in `kr-search` / `kr-optimizer` / `kr-drc`.
- **GPU backends**: Each backend (HIP, Metal, etc.) implements a trait:
  ```rust
  trait ComputeBackend {
      fn enumerate() -> Vec<DeviceInfo>;
      fn launch_delta_stepping(...);
      fn launch_cost_field(...);
      // etc.
  }
  ```
- **Wavefront abstraction**: Remains inside GPU backends; the scheduler is above it.
- **Zero-LDS hot path**: Still preferred on GPU; the selection layer decides whether the whole phase goes to GPU or stays on CPU.
- **Fallback**: Every GPU kernel has a deterministic CPU reference implementation for correctness and small-problem performance.

## Backend Preference Order

For a given task, prefer:
1. Native high-performance backend for the hardware (HIP/ROCm on AMD, Metal on Apple Silicon, CUDA on NVIDIA).
2. Portable backends (Vulkan compute, SYCL, OpenCL).
3. Multi-threaded CPU.

Always keep a deterministic CPU reference implementation for every GPU kernel.

## Architecture-Aware Scoring

- **Unified Memory (Apple M5 Max)**: Transfer cost is near-zero. GPU is preferred more readily for medium and larger boards.
- **Discrete GPU (RX 9700 XT)**: Account for PCIe transfer cost. Prefer GPU only when compute intensity outweighs data movement (large Delta-Stepping iterations, congestion maps kept resident). Prefer keeping hot data resident on the chosen GPU across rip-up iterations to amortize transfers.

## 5. Practical Considerations for Target Hardware

- **RX 9700 XT (RDNA)**: Excellent for large irregular graph work via HIP. Prefer for Delta-Stepping and congestion negotiation on complex 10–20 layer boards.
- **M5 Max (Metal)**: Strong unified memory and high bandwidth. Excellent for medium-to-large boards; may win on data-movement-heavy phases.
- **Multi-GPU**: If present, partition independent nets or regions across devices, or use the highest-scoring single device for simplicity in v1.
- **CPU (high-core)**: Still best for parsing, small boards, sequential constraint solving, and final cleanup.

## 6. Validation & Tuning

- Benchmark suite with boards of varying size and density.
- Log device chosen + measured time for each phase.
- Compare against forced-CPU and forced-GPU baselines.
- Target: automatic selection matches or beats the best fixed choice for the majority of boards.

## Data Residency & Caching

- Keep hot structures (graph, congestion maps, ROI bitmaps) resident on the selected GPU across iterations whenever possible.
- Cache micro-benchmark results and measured throughputs (edges/s or nodes/s) per `(device, task_kind, size_bucket)` so subsequent runs skip probing.
- Optional lightweight probe (e.g., gpu-probe style VRAM check) before full backend initialization.

## 7. Recommendations & Next Steps

1. Implement device enumeration for HIP and Metal first (primary user platforms), then OpenCL/Vulkan/SYCL.
2. Add a simple size-based heuristic + optional micro-benchmark for the first GPU-accelerated phase (Delta-Stepping or cost field).
3. Keep the scheduler lightweight; avoid heavy ML models in the critical path.
4. Document measured crossovers (CPU faster below X edges, GPU faster above) once real kernels exist.
5. Expose selection decisions in logs and optional UI for debugging.

This design keeps the router portable across the requested backends while ensuring each task runs on the device that delivers the best performance on the local machine.
