# WGPU Native Integration for Multi-Backend Trace Router

**Context**: Exploration of wgpu-native / the pure-Rust `wgpu` crate as a portable compute host API for the KiCad external trace router. Builds directly on the WGSL shader interop analysis. Provides a single-source WGSL path that runs natively over Vulkan, Metal, and DX12 without vendor SDKs, fitting the heterogeneous device selection model and the zero-LDS wavefront.hpp design.

## 1. Overview

`wgpu` is a pure-Rust implementation of the WebGPU API that runs **natively** on:

- **Vulkan** (Windows, Linux, Android)
- **Metal** (macOS, iOS)
- **DX12** (Windows)
- GLES / OpenGL (fallback)
- WebGPU / WebGL2 on wasm

There is also **wgpu-native**, which exposes the same functionality via a C API (based on the WebGPU-native headers) for non-Rust languages.

For the router’s Rust workspace this is an ideal portable compute backend:

- No vendor SDK required for the Vulkan + Metal + DX12 path.
- WGSL kernels (already mapped to `wavefront.hpp` subgroup helpers) are the single source of truth.
- Adapter enumeration and feature/limit queries integrate cleanly with the existing heterogeneous device selection logic.
- Competitive performance for fused or large-dispatch kernels once the modest dispatch overhead is amortized.

**Position in the stack** (consistent with prior analyses):

| Rank | Backend | Role |
|------|---------|------|
| 1 | Native HIP (RDNA) / Metal / CUDA | Peak performance on matching hardware |
| 2 | AdaptiveCpp / SYCL | High-performance multi-vendor single binary |
| 3 | **wgpu (Vulkan + Metal + DX12)** | Pure-Rust portable compute tier |
| 4 | Direct Vulkan (SPIR-V via naga) | When wgpu overhead is undesirable |
| 5 | OpenCL / CPU | Always-available fallback |

## 2. Practical Rust Integration Path

```toml
# Cargo.toml
[dependencies]
wgpu = "30"          # or latest stable
pollster = "0.4"     # block on async adapter/device requests
bytemuck = "1"
```

Minimal compute setup (adapted from official hello-compute):

1. **Instance + Adapter**
   ```rust
   let instance = wgpu::Instance::new(&wgpu::InstanceDescriptor::default());
   let adapter = instance
       .request_adapter(&wgpu::RequestAdapterOptions {
           power_preference: wgpu::PowerPreference::HighPerformance,
           force_fallback_adapter: false,
           compatible_surface: None,
       })
       .await
       .expect("no adapter");
   ```
   For precise selection, enumerate adapters and score them (compute units, discrete vs integrated, SUBGROUP support, memory, PCIe vs UMA) exactly as described in `Heterogeneous_Device_Selection.md`. Prefer the user’s RX 9700 XT (Vulkan) or M5 Max (Metal).

2. **Device with required features**
   ```rust
   let required_features = wgpu::Features::SUBGROUP
       | wgpu::Features::SUBGROUP_BARRIER;   // optional
   let (device, queue) = adapter
       .request_device(&wgpu::DeviceDescriptor {
           label: Some("router-compute"),
           required_features,
           required_limits: wgpu::Limits::default()
               .using_alignment(adapter.limits()),
           memory_hints: Default::default(),
           trace: wgpu::Trace::Off,
       })
       .await
       .expect("device");
   ```

3. **Shader module from WGSL**
   ```rust
   let module = device.create_shader_module(wgpu::include_wgsl!("delta_stepping.wgsl"));
   ```

4. **Storage buffers** for the graph (nodes, edges, distances, settled bits, hierarchical queues/buckets). Use `BufferUsages::STORAGE | COPY_DST | COPY_SRC` (and `MAP_READ` when needed).

5. **Bind group + compute pipeline**
   ```rust
   let pipeline = device.create_compute_pipeline(&wgpu::ComputePipelineDescriptor {
       label: Some("delta-stepping"),
       layout: Some(&pipeline_layout),
       module: &module,
       entry_point: Some("main"),
       compilation_options: Default::default(),
       cache: None,
   });
   ```

6. **Dispatch**
   ```rust
   let mut encoder = device.create_command_encoder(&Default::default());
   {
       let mut pass = encoder.begin_compute_pass(&Default::default());
       pass.set_pipeline(&pipeline);
       pass.set_bind_group(0, &bind_group, &[]);
       pass.dispatch_workgroups(num_workgroups, 1, 1);
   }
   queue.submit([encoder.finish()]);
   ```

Readback via `map_async` + `poll` or, for higher throughput, staging buffers and persistent mapping where the backend supports it.

## 3. Subgroup ↔ wavefront.hpp Mapping

Request `Features::SUBGROUP` (available on Vulkan, Metal, and DX12 in current wgpu). On RDNA via Vulkan this yields Wave32-style subgroup operations that map 1:1 to the existing thin helpers:

| wavefront.hpp | WGSL | Notes |
|---------------|------|-------|
| exclusive_scan | `subgroupExclusiveAdd` | Perfect match |
| exclusive_scan_and_total | `subgroupExclusiveAdd` + `subgroupAdd` | |
| reduce / butterfly_reduce | `subgroupAdd` / `subgroupShuffleXor` | |
| broadcast | `subgroupBroadcast` / `subgroupBroadcastFirst` | |
| ballot + compact | `subgroupBallot` + `countOneBits` / exclusive add | Zero-LDS enqueue |
| lane id / size | `@builtin(subgroup_invocation_id)`, `@builtin(subgroup_size)` | Force 32 with `@subgroup_size(32)` when `subgroup_size_control` is available |

All operations are register-based. Control flow must be subgroup-uniform. This preserves the zero-LDS hot path documented for RDNA.

`@subgroup_size(32)` (and the corresponding pipeline compilation option) is supported on Vulkan backends that expose the feature; Metal does not allow forcing subgroup size in the same way, but Apple Silicon SIMD groups are typically 32.

## 4. Performance Characteristics

Real-world reports and micro-benchmarks (gfx-rs discussions, academic comparisons, LLM dispatch studies):

- **Dispatch overhead**: ~24–36 µs on Vulkan, ~32–71 µs on Metal (wgpu-native). Higher than CUDA/HIP but fully amortized for large Delta-Stepping phases that process thousands of nodes/edges per dispatch.
- **Kernel throughput**: Often within 5–30 % of hand-written Vulkan or Metal once kernels are fused. In some large-model cases wgpu has matched or exceeded previous direct-Vulkan implementations after optimization. Absolute peak on the RX 9700 XT remains native HIP (especially with rdna-fast).
- **Apple Silicon**: Metal backend is strong; recent wgpu versions have closed earlier gaps versus MoltenVK.
- **RDNA (RX 9700 XT)**: Vulkan path is the relevant one. Subgroup size is typically 32. Timestamp queries are available for profiling.
- **Occupancy / limits**: Default `maxComputeWorkgroupStorageSize` = 16 KB (can request higher). Max workgroup invocations = 256. Prefer the zero-LDS subgroup path so these limits are rarely constraining.

**Optimization guidance**:
- Fuse phases (bucket relaxation + enqueue + steal) into fewer larger dispatches.
- Reuse pipelines and bind groups across iterations.
- Prefer storage-buffer atomics for cross-workgroup coordination.
- Use timestamp queries (`Features::TIMESTAMP_QUERY`) for phase-level profiling.

## 5. Persistent Kernels & Delta-Stepping Patterns

WebGPU / wgpu does **not** provide CUDA-style cooperative persistent launches that stay resident across host submissions in the same way. Practical patterns that still work well:

- **Fixed grid + internal loop**: Launch a modest number of workgroups (sized to occupancy) that loop over a work queue using storage atomics and subgroup ballots until a global termination flag is set. Multiple such “epochs” are submitted as separate dispatches.
- **Multi-dispatch ADDS / Near-Far**: Each bucket or distance range is a separate dispatch; hierarchical queues live in storage buffers. This matches the existing asynchronous bucketing design.
- **Block stealing**: Intra-workgroup / intra-subgroup via ballots and exclusive scans; cross-workgroup via atomic counters in storage. No grid-wide barrier is available inside a single dispatch (same limitation as Metal).

These patterns are identical to those already validated for the Metal and SYCL tiers.

## 6. Heterogeneous Device Selection Integration

Adapters expose:

- Backend (Vulkan / Metal / DX12 / …)
- Features (especially `SUBGROUP`)
- Limits (workgroup size, storage size, subgroup min/max)
- Device type (discrete / integrated) and memory characteristics
- Adapter name (useful for preferring “Radeon RX 9700” or “Apple M5”)

Scoring function (pseudocode):

```text
score = 0
if discrete: score += 100
if features.contains(SUBGROUP): score += 50
if high_performance_preference: score += 30
if name matches preferred GPU: score += 200
if UMA and small board: score += 20   // reduce transfer cost
// subtract estimated transfer cost for discrete PCIe
```

The scheduler already chooses CPU vs GPU per phase; wgpu simply becomes another GPU backend that can be selected when native HIP/Metal is unavailable or when a pure-Rust portable path is preferred.

## 7. Caveats Specific to Target Hardware

| Hardware | Backend | Notes |
|----------|---------|-------|
| RX 9700 XT (RDNA) | Vulkan | Excellent. Wave32 subgroups. Prefer zero-LDS. Native HIP still faster for absolute peak. |
| M5 Max | Metal | Excellent. SIMD-group size typically 32. No forced `@subgroup_size` but practical size is stable. |
| Both | — | No native f32 atomics (use integer CAS or bitcast). Workgroup barriers only. Timestamp queries available on Vulkan; limited on Metal. |

Additional practical notes:

- Pipeline caching (`Features::PIPELINE_CACHE`) is currently Vulkan-only.
- Indirect dispatch is supported and useful for dynamic work sizes.
- Shader compilation is done via naga (WGSL → SPIR-V / MSL); compilation time is negligible for long-running routing jobs.

## 8. Recommendation

1. Add the `wgpu` crate as the pure-Rust portable compute backend.
2. Author (or generate) the critical Delta-Stepping / bucket / scan kernels in WGSL, reusing the subgroup mapping already documented in `WGSL_Shader_Interop.md` and `wavefront.hpp`.
3. In the device selector, treat a high-performance adapter that supports `SUBGROUP` as a first-class GPU option ranked after native HIP/Metal/CUDA and AdaptiveCpp.
4. Keep the hot path zero-LDS. Use workgroup memory only for structures that exceed a single subgroup, applying the same consecutive / padding / XOR-swizzle rules already written for RDNA.
5. Profile with timestamp queries and rocprof (on the HIP path) to confirm the portable tier remains within acceptable distance of the peak path.

This gives the router a single WGSL source that runs efficiently on the user’s RX 9700 XT (via Vulkan) and M5 Max (via Metal) with no additional vendor SDKs, while preserving the ability to drop down to native HIP or Metal when maximum performance is required.

**Related artifacts**:
- `WGSL_Shader_Interop.md` – language-level mapping and ranking
- `Heterogeneous_Device_Selection.md` – device scoring and task affinity
- `AdaptiveCpp_HIP_Backend.md` / `SYCL_Backend_Support.md` – adjacent portable tiers
- RDNA LDS / bank-conflict guides – still apply when workgroup memory is used
