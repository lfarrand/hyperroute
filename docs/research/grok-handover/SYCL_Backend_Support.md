# SYCL Backend Support for the KiCad Trace Router

**Context**: Investigation of SYCL as one of the multi-backend GPU options (alongside Metal, HIP/ROCm, CUDA, Vulkan, OpenCL) for the high-performance external KiCad router. Focus on suitability for persistent Delta-Stepping kernels, wavefront primitives, LDS/local memory on RDNA, device selection, and integration with the existing heterogeneous design and wavefront abstraction.

## 1. SYCL Implementations Overview

| Implementation | Primary Strength | AMD RDNA | NVIDIA | Intel | Apple / Metal | CPU | Notes |
|----------------|------------------|----------|--------|-------|---------------|-----|-------|
| **AdaptiveCpp** (hipSYCL) | Multi-vendor single binary, often competitive or better performance | Strong (HIP / amdgcn SSCP) | Strong (CUDA/PTX) | Good | Experimental Metal backend | OpenMP accelerated | Preferred for our multi-vendor needs; single-pass JIT; PCUDA mode |
| **Intel oneAPI / DPC++** | Best on Intel Arc/Xe, mature libraries (oneMKL) | Via plugins / Level Zero | Via Codeplay plugins | Native (Level Zero) | Limited | Good | Stronger when targeting Intel heavily |
| **Codeplay oneAPI plugins** | NVIDIA / AMD extensions | Supported | Supported | - | - | - | Complements oneAPI |

**Recommendation**: Use **AdaptiveCpp** as the primary SYCL implementation for the router. It provides the broadest coverage (AMD + NVIDIA + Intel + experimental Apple) in a single binary and has demonstrated competitive performance versus native compilers.

CMake 4.5 (experimental, late 2026) now has native SYCL language support, simplifying builds with AdaptiveCpp, open-source DPC++, and Intel icpx.

## 2. Mapping to Router Kernels

### Subgroups ↔ Wavefronts

SYCL 2020 subgroups map directly to hardware warps/wavefronts.

- Query size at runtime: `sub_group::get_local_range()` or device info.
- On RDNA (Wave32 preferred): typically 32. AdaptiveCpp / HIP report `{32}` by default even when Wave64 is possible.
- Standard group algorithms available and well-supported:
  - `sycl::reduce_over_group`
  - `sycl::exclusive_scan_over_group` / inclusive variants
  - `sycl::group_broadcast`, `shuffle`, `shuffle_xor`, `shuffle_up`/`down`
  - Barriers: `group_barrier`

These map cleanly onto the existing thin `wavefront.hpp` helpers (`exclusive_scan`, `exclusive_scan_and_total`, `broadcast`, `butterfly_reduce`). A SYCL specialization can call the subgroup primitives directly; zero-LDS paths remain fully expressible.

### Local Memory ↔ LDS / Shared Memory

- `sycl::local_accessor<T>` (or `group_local_memory`) allocates per-work-group local memory.
- On RDNA this is LDS (32 banks × 4 B). Bank-conflict rules and mitigations (consecutive/lane-id indexing, +1 padding, XOR swizzle) apply identically.
- Same capacity limits (~64 KB usable per workgroup on RDNA).
- Prefer the zero-LDS hot path (pure subgroup communication) exactly as with HIP/Metal. Use local memory only for larger staging/tiles when needed.

### Persistent / Long-Running Kernels

- Persistent-thread style (fixed number of work-groups looping until work is exhausted, with atomics for queues and block stealing) is expressible with `nd_range` + local memory + atomics + subgroup primitives.
- No true grid-wide barrier inside a single kernel (same limitation as CUDA/HIP without cooperative launch). Use atomics and careful termination protocols, or multiple kernel launches.
- **SYCL Graph** (experimental extension, stronger on Intel) reduces launch overhead for repeated phases (e.g., many Delta-Stepping iterations or negotiation rounds). Useful but not required for v1.
- AdaptiveCpp offers low-overhead execution modes that help with frequent short kernels.

### Atomics & Queues

- `sycl::atomic_ref` (device scope, relaxed) for hierarchical queues, settled bits, and block stealing.
- Prefer USM (`malloc_device` / `malloc_shared`) over buffer-accessor model for atomic-heavy kernels; historical AdaptiveCpp issues with inefficient atomics on the buffer path on AMD have been noted (USM path is fine).

## 3. Device Enumeration & Selection

Fits directly into the design in `Heterogeneous_Device_Selection.md`.

```cpp
// Example custom selector (simplified)
class RouterDeviceSelector : public sycl::device_selector {
public:
    int operator()(const sycl::device& dev) const override {
        if (!dev.is_gpu()) return -1;
        // Score by compute units, memory, vendor preference, etc.
        auto cus = dev.get_info<sycl::info::device::max_compute_units>();
        auto mem = dev.get_info<sycl::info::device::global_mem_size>();
        // Higher score preferred; negative rejects
        return static_cast<int>(cus + mem / (1ull << 30));
    }
};
```

- Enumerate with `sycl::device::get_devices()`.
- Capture vendor, compute units, global/local memory, subgroup sizes, max work-group size.
- Architecture awareness (UMA on Apple Silicon vs discrete PCIe on RX 9700 XT) remains important; AdaptiveCpp Metal backend reports unified memory.
- Backend preference order remains: native (HIP on AMD, Metal on Apple, CUDA on NVIDIA) → SYCL (AdaptiveCpp) → other portable → CPU.

## 4. Performance Portability Notes

- Graph algorithm studies (coloring, connected components, etc.) show SYCL reaching roughly 60–100% of native CUDA/HIP depending on device and optimization effort.
- AdaptiveCpp frequently matches or exceeds vendor compilers on many kernels; claims of competitive or better geo-mean performance exist in release notes.
- For irregular, latency-sensitive work (Delta-Stepping with hierarchical queues, atomics, persistent loops), native HIP/Metal/CUDA still expected to deliver the absolute peak on the primary targets (RX 9700 XT, M5 Max).
- SYCL is excellent as the high-quality portable tier covering additional vendors and providing a single-source reference path.

## 5. Integration Path

- **C++ kernel layer**: Keep the thin `wavefront.hpp` abstraction. Provide a SYCL specialization that uses subgroups and `local_accessor`. Native specializations (HIP, Metal, CUDA) remain for peak performance.
- **Rust workspace**: Call into the C++ backend via a stable C/FFI or C++ interop boundary. Device registry in Rust scores SYCL devices alongside HIP/Metal/CUDA devices.
- **Build**: AdaptiveCpp (`acpp`) or Intel `icpx` with appropriate targets (`--hipsycl-targets` or equivalent). CMake 4.5 native SYCL support helps.
- **Interop**: AdaptiveCpp allows mixing native HIP/CUDA code inside SYCL kernels via macros for critical RDNA-specific paths if absolute peak is required later.

## 6. Limitations & Caveats

- **RDNA consumer support**: Official ROCm support for latest RDNA (especially RDNA4 / RX 9700 XT) can lag; community/nightly + tools like rdna-fast help. AdaptiveCpp follows ROCm/HIP capabilities.
- **Apple Metal backend**: Experimental in AdaptiveCpp (macOS 26 / Apple Silicon focused). Native Metal remains preferred for M5 Max; SYCL Metal is a useful secondary portable path.
- **Compile times**: Higher than pure HIP/CUDA.
- **Persistent kernel control**: Slightly less direct than native (no cooperative groups equivalent in base SYCL); atomics + careful design work.
- **Bank-conflict tools**: Same as native; profile with vendor tools (rocprof, etc.) underneath the SYCL runtime.
- **Experimental features**: SYCL Graph, some advanced group algorithms — usable but verify maturity.

## 7. Recommendations

1. Treat SYCL (via AdaptiveCpp) as a first-class portable backend for broader hardware coverage.
2. Implement the wavefront helpers first with subgroup primitives so the same source works for SYCL and can be specialized for native.
3. Keep native HIP (RDNA) and Metal (Apple) as the peak-performance paths on the user’s primary machines.
4. Integrate device selection so the heterogeneous scheduler can choose a SYCL device when it scores highest (or when native is unavailable).
5. Validate early with a small Delta-Stepping micro-benchmark on RX 9700 XT (HIP vs AdaptiveCpp) and on M5 Max (Metal vs AdaptiveCpp Metal) to quantify any gap.
6. Document measured crossovers and prefer the zero-LDS path regardless of backend.

## Summary

SYCL provides a mature, standards-based, single-source path that covers the requested multi-backend spectrum (especially with AdaptiveCpp). Subgroup primitives and local memory map cleanly onto the existing wavefront and LDS designs. It is an excellent portable layer; native HIP/Metal/CUDA remain preferred for absolute peak performance on the primary target GPUs. The design integrates cleanly with the heterogeneous device selection already outlined.
