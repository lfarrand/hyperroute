# AdaptiveCpp HIP Backend for AMD RDNA

**Context**: Focused exploration of AdaptiveCpp’s support for AMD GPUs via the HIP/ROCm backend. Relevant for the KiCad router’s multi-backend GPU plans, especially the user’s RX 9700 XT (RDNA) with nightly ROCm + rdna-fast. Builds on the broader SYCL analysis.

## 1. Compilation Flows for AMD

AdaptiveCpp offers two main ways to target AMD GPUs:

### Generic SSCP (default, preferred)

```bash
acpp --acpp-targets=generic -O3 -o app app.cpp
# or simply: acpp -O3 -o app app.cpp  (generic is the default in recent versions)
```

- Single-pass: kernels extracted as backend-independent LLVM IR at compile time and embedded in the binary.
- At runtime the IR is JIT-compiled to amdgcn code for the actual device.
- Advantages: fastest compile times, highest portability (same binary can also run on NVIDIA, Intel, CPU, experimental Metal), usually the best performance after JIT optimizations and adaptivity.
- Requires AdaptiveCpp’s LLVM version ≤ the LLVM version shipped with ROCm. ROCm ≥ 5.3 recommended.

### HIP interoperability multipass

```bash
acpp --acpp-targets=hip:gfx1100,gfx1201 -O3 -o app app.cpp
# or hip.integrated-multipass / hip.explicit-multipass
```

- Uses the clang HIP frontend. Host and device compilation are more tightly coupled to HIP.
- Targets specified as `gfxXYZ` (e.g. `gfx1100` for RDNA3, `gfx1200`/`gfx1201` for RDNA4).
- Advantages: maximum interoperability with native HIP code and libraries (can mix SYCL and HIP in the same translation unit, call rocPRIM etc.).
- Disadvantages: longer compile times, less portable binary (pre-compiled for specific gfx targets), slightly less benefit from AdaptiveCpp’s latest JIT/adaptivity features.
- Prefer this flow only when tight HIP interop or specific architecture flags are required.

**Recommendation for the router**: Prefer the generic SSCP flow for the SYCL/AdaptiveCpp path. Use the HIP multipass flow only for experimental native interop on hot paths.

## 2. Mapping to Hardware Primitives

| SYCL concept | AMD / HIP equivalent | Notes on RDNA |
|--------------|----------------------|---------------|
| `sycl::sub_group` | Wavefront | Typically reports size 32 (Wave32). HIP does not fully support Wave64 mode on RDNA; AdaptiveCpp follows this. |
| Group algorithms (`exclusive_scan_over_group`, `reduce_over_group`, `shuffle`, `broadcast`) | Hardware shuffles / `ds_bpermute` | Map cleanly; zero-LDS path remains viable. |
| `sycl::local_accessor` / local memory | LDS (Local Data Share) | Same 32-bank rules and mitigations (consecutive indexing, +1 padding, XOR swizzle). Capacity limits identical (~64 KB usable). |
| `sycl::atomic_ref` (device scope) | Native HIP atomics | Prefer USM (`malloc_device`) over buffer-accessor model for best atomic performance on AMD. |
| Work-group barrier | `__syncthreads()` equivalent | Full support. |

The thin `wavefront.hpp` helpers can be specialized for AdaptiveCpp using subgroup primitives with essentially the same source as a pure HIP version.

## 3. Performance Relative to Native HIP

- AdaptiveCpp (especially the generic SSCP path with adaptivity) is frequently within ~0–10% of native HIP/clang on many kernels; sometimes equal or better after JIT optimizations.
- On AMD Instinct (MI210 etc.) studies have shown near-identical performance to HIP for compute-bound and bandwidth-bound kernels.
- Instant submission mode (`ACPP_ALLOW_INSTANT_SUBMISSION`) and higher adaptivity levels reduce runtime overhead for short or frequently launched kernels (relevant for iterative Delta-Stepping / negotiation phases).
- Shared USM performance can be sensitive to XNACK availability; device USM is preferred for maximum control and predictable performance.
- Historical notes: aggressive instruction interleaving by LLVM can occasionally hurt memory-bound kernels on AMD; profile if unexpected bandwidth drops appear.

For the absolute hottest paths on RX 9700 XT, native HIP is still expected to have a small edge (lower abstraction, direct control of DPP where available, exact LDS scheduling). AdaptiveCpp HIP is a very strong portable alternative.

## 4. RDNA / RDNA4 / RX 9700 XT Support

- Target names follow ROCm: `gfx1100` (RDNA3), `gfx1200`/`gfx1201` (RDNA4 discrete, including RX 9070 / 9700 series).
- Recent ROCm support matrices list gfx1200/gfx1201 with HIP SDK support.
- AdaptiveCpp’s generic SSCP and HIP backends inherit ROCm/HIP capabilities. With the user’s nightly ROCm + rdna-fast, targeting the RX 9700 XT is feasible.
- Subgroup size remains 32 by default (Wave32 preferred on RDNA).
- LDS bank conflicts behave identically to native HIP; the same mitigation techniques already analyzed apply.

## 5. Persistent Kernels & Irregular Workloads

- Persistent-thread style (fixed number of work-groups, hierarchical queues via atomics, block stealing, long-running loops) is fully expressible.
- Subgroup scans and ballots work for compact enqueue.
- Local memory can be used for private per-work-group staging if needed; zero-LDS remains preferred for the hot path.
- SYCL Graph / instant submission helps with launch overhead across many iterations.
- No fundamental limitations versus native HIP for Delta-Stepping-style algorithms; the main difference is a small possible overhead from the SYCL runtime and JIT.

## 6. Integration with the Router

- **Device selection**: AdaptiveCpp devices appear via normal SYCL enumeration. The heterogeneous scheduler (see `Heterogeneous_Device_Selection.md`) can score them alongside native HIP devices.
- **Backend ranking suggestion**:
  1. Native HIP (peak on RX 9700 XT, full control, rdna-fast).
  2. AdaptiveCpp (generic SSCP or HIP targets) — excellent portable high-performance path that also covers other vendors.
  3. Other portable backends, then CPU.
- **wavefront.hpp**: Provide an AdaptiveCpp/SYCL specialization using subgroup primitives. Keep native HIP specialization for the peak path.
- **Interop**: When absolute peak is required on a critical kernel, AdaptiveCpp’s HIP multipass flow allows mixing native HIP code.
- **Build**: `acpp` with `--acpp-targets=generic` (or explicit `hip:gfx1201` for testing). Link against the AdaptiveCpp runtime.

## 7. Practical Recommendations

1. Use AdaptiveCpp’s generic SSCP flow as the primary SYCL path for AMD (and multi-vendor) coverage.
2. Validate early with a small Delta-Stepping or reduction micro-benchmark: native HIP vs AdaptiveCpp generic on the RX 9700 XT.
3. Prefer device USM and the zero-LDS subgroup path.
4. Keep native HIP as the preferred backend when the heterogeneous selector chooses the RX 9700 XT for peak performance.
5. Profile bank conflicts, occupancy, and launch overhead as with native code; AdaptiveCpp does not hide these issues.
6. For distribution, AdaptiveCpp’s deployment model (`acpp --acpp-deploy`) plus the generic JIT makes shipping a single binary that works on AMD (and other vendors) practical.

## Summary

AdaptiveCpp’s HIP backend (especially via the generic SSCP JIT path) provides a high-quality, competitive way to target AMD RDNA GPUs from SYCL. Performance is typically very close to native HIP, subgroups and local memory map cleanly to Wave32 and LDS, and RDNA4 targets are reachable with recent ROCm. It is an excellent portable tier for the router while native HIP remains the preferred peak-performance path on the RX 9700 XT.
