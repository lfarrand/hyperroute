# WGSL Shader Interop for Multi-Backend Trace Router

**Context**: Exploration of WGSL (WebGPU Shading Language) as a portable compute shader layer for the KiCad external trace router. It supports multi-backend GPU goals (Metal, HIP/ROCm, CUDA, Vulkan, SYCL, OpenCL) by authoring kernels once and translating via naga/tint, or running through a WebGPU runtime (wgpu-native / Dawn). Aligns with the zero-LDS wavefront.hpp abstraction, RDNA LDS bank-conflict optimizations, heterogeneous device selection, and persistent Delta-Stepping kernels.

## 1. Overview

WGSL provides a portable, strongly validated compute (and graphics) shader language with first-class **subgroup** (wavefront / SIMD-group) support. Key properties for the router:

- Explicit address spaces, bindings, and resource model that maps cleanly to Vulkan descriptor sets / Metal argument buffers / HIP buffers.
- Subgroup primitives that are register-based (no LDS / workgroup memory required for intra-wave communication).
- Translation path: WGSL → SPIR-V (Vulkan), MSL (Metal), HLSL, GLSL via mature compilers.
- Runtime options: wgpu-native (Rust core, C bindings) or Dawn (Chrome) give a full WebGPU host API over Vulkan / Metal / DX12 without requiring vendor SDKs for the portable tier.

**Position in the stack**: After native HIP (peak on RDNA), Metal (peak on Apple), and CUDA, and alongside SYCL/AdaptiveCpp as a highly portable high-performance tier. Competitive for many compute workloads (often within 5–20 % of hand-written native when kernels are fused); dispatch overhead is measurable (24–70 µs) so fusion and persistent kernels matter.

## 2. Compilation & Interop Flows

| Path | Tool | Output | Notes |
|------|------|--------|-------|
| WGSL → SPIR-V | **naga** (wgpu, pure Rust) | SPIR-V | Full compute, workgroup, atomics, subgroups. Primary for pure-Rust Vulkan path. |
| WGSL → SPIR-V / MSL / HLSL | **tint** (Dawn) | SPIR-V, MSL, HLSL | Chrome/Dawn reference. |
| WGSL → SPIR-V | jflib-wgsl, simple_wgsl, russl, etc. | SPIR-V | Additional pure-Rust or lightweight options. |
| SPIR-V → WGSL | naga / tint + spirv-webgpu-transform | WGSL | Useful when porting existing Vulkan/SPIR-V kernels. |
| Runtime | wgpu-native / Dawn | Vulkan / Metal / DX12 | Host API; bind groups ↔ descriptor sets. |

Practical recommendation for the router:

1. Author hot kernels in WGSL (or generate them from a shared abstraction that also targets HIP/Metal).
2. Use naga to emit SPIR-V for a native Vulkan backend, or ship the WGSL and let wgpu-native handle translation + execution.
3. For Apple, the same WGSL can be lowered to MSL via naga or run through wgpu’s Metal backend.
4. No vendor SDK required for the Vulkan/Metal portable path.

Bind groups map directly to Vulkan descriptor sets; storage buffers hold the graph (nodes, edges, distances, buckets); workgroup memory is used only when hierarchical aggregation exceeds subgroup size.

## 3. Subgroup ↔ wavefront.hpp Mapping (Zero-LDS Hot Path)

Enable with `enable subgroups;`. Optionally `enable subgroup_size_control;` + `@subgroup_size(32)` to force Wave32 (preferred on RDNA).

| wavefront.hpp / HIP / Metal | WGSL Built-in | Notes |
|-----------------------------|---------------|-------|
| exclusive_scan / prefix sum | `subgroupExclusiveAdd` | Perfect match (u32/i32/f32) |
| exclusive_scan_and_total | `subgroupExclusiveAdd` + `subgroupAdd` | |
| reduce / sum | `subgroupAdd` | |
| broadcast | `subgroupBroadcast` / `subgroupBroadcastFirst` | |
| butterfly_reduce / XOR swizzle | `subgroupShuffleXor` | Ideal for reduction trees and bank-conflict-free patterns |
| shuffle up/down | `subgroupShuffleUp` / `Down` | |
| ballot / votes | `subgroupBallot`, `subgroupAll`, `subgroupAny` | + `countOneBits` for compact enqueue |
| lane id / size | `@builtin(subgroup_invocation_id)`, `@builtin(subgroup_size)` | Typically 32 on RDNA via Vulkan/WebGPU |
| elect leader | `subgroupElect` | |

All operations are register-based. No barriers or workgroup memory required within the subgroup. Control flow must be subgroup-uniform.

This keeps the hot path identical to the existing thin `wavefront.hpp` helpers and the RDNA zero-LDS design.

## 4. Limits vs RDNA LDS Goals

- Default `maxComputeWorkgroupStorageSize` = 16384 bytes (16 KB). Modern GPUs (including RDNA) support more via adapter limits; Vulkan shared memory is often 32–64+ KB. Prefer the zero-LDS subgroup path so this limit is rarely hit.
- Max workgroup invocations = 256 (default). Workgroup size dimensions up to 256/256/64.
- Subgroup size: typically 32 on AMD RDNA (Wave32 preferred). `@subgroup_size` control is widely available.
- Atomics: `atomic<u32>` / `atomic<i32>` in storage or workgroup. No native f32 atomics (use bitcast + CAS). Suitable for distance updates / atomicMin in SSSP.
- Barriers: `workgroupBarrier()` / `storageBarrier()` are workgroup-scoped only. No cross-workgroup barrier (same limitation as Metal). Global phases of Delta-Stepping require multiple dispatches or atomic-based coordination.
- Bank conflicts: avoided by staying zero-LDS. If workgroup shared is used, apply consecutive/lane-id indexing, +1 padding, or XOR swizzle exactly as documented in the RDNA LDS guides.

## 5. Relevance to Persistent Delta-Stepping / Block Stealing

- **Intra-wave**: subgroups for exclusive scans on buckets, reductions for totals, ballots + exclusive scan for compact enqueue/steal, XOR shuffles for butterfly reductions.
- `@subgroup_size(32)` aligns with RDNA Wave32 preference.
- **Hierarchical queues**: `var<workgroup>` + `workgroupBarrier()` only when the structure exceeds a single subgroup.
- **Cross-workgroup**: multiple dispatches + storage atomics for bucket coordination and block stealing (no grid-wide barrier inside one kernel).
- Storage buffers for the graph (edges, distances, settled flags, hierarchical queues).
- Persistent threads: fixed number of workgroups looping until work is exhausted, using atomics and subgroup ballots for local queues.

## 6. Ranking in Heterogeneous Device Selection

| Tier | Backend | Strength | When to Prefer |
|------|---------|----------|----------------|
| Peak | Native HIP (RDNA) / Metal / CUDA | Absolute best performance, vendor-specific features | Large boards, hot pathfinding phases on matching hardware |
| High portable | SYCL / AdaptiveCpp | Multi-vendor single binary, competitive with native | Broad GPU coverage without per-vendor kernels |
| Portable compute | **WebGPU / WGSL (wgpu-native / Dawn)** | No vendor SDK, Vulkan+Metal+DX12, competitive for fused kernels | Linux/Windows/macOS fallback, potential browser/demo, pure-Rust path |
| Intermediate | Direct Vulkan (SPIR-V) | Full control | When wgpu overhead is undesirable but SPIR-V is desired |
| Fallback | OpenCL / CPU | Always available | Small boards, orchestration, post-processing |

wgpu/Dawn vs native Vulkan/Metal is typically within 5–20 % for well-written compute once kernels are fused (dispatch overhead 24–70 µs). Hand-tuned native still wins for absolute peak (tensor cores, specialized atomics, lower launch cost). Adequate for routing pathfinding on complex multilayer boards.

## 7. Sample Kernel Sketch (Bucket / Scan Step)

```wgsl
enable subgroups;
enable subgroup_size_control;

@group(0) @binding(0) var<storage, read_write> dist: array<f32>;
@group(0) @binding(1) var<storage, read_write> bucket: array<atomic<u32>>;
@group(0) @binding(2) var<storage, read> edges: array<u32>; // simplified

@subgroup_size(32)
@compute @workgroup_size(32)
fn main(
  @builtin(subgroup_invocation_id) lane: u32,
  @builtin(global_invocation_id) gid: vec3<u32>
) {
  // ... load edge, compute candidate new_dist
  let better = /* new_dist < current */;
  let mask = subgroupBallot(better);
  let prefix = subgroupExclusiveAdd(select(0u, 1u, better));
  let total = subgroupAdd(select(0u, 1u, better));
  // use prefix / total to compact-enqueue into bucket via atomic without LDS
  let neigh = subgroupShuffleXor(/* val */, 1u); // example XOR
}
```

## 8. Recommendation

Add WebGPU/WGSL (via wgpu-native or Dawn) as a portable compute backend tier after native HIP/Metal/CUDA and alongside SYCL/AdaptiveCpp. Map `wavefront.hpp` helpers to the subgroup builtins so the hot path remains zero-LDS and identical across backends. Generate or author kernels in WGSL for the Vulkan/Metal portable path; use naga for SPIR-V interop when a pure Vulkan backend is preferred. Document the ranking in the heterogeneous device selection logic so the scheduler can fall back to the WebGPU tier when a vendor-specific backend is unavailable or when portability is prioritized.

This completes the multi-backend foundation for the high-performance external KiCad router while preserving the RDNA-optimized zero-LDS design for the critical Delta-Stepping pathfinding kernels.
