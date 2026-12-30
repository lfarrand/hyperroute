# Item 202. Apple M4 Pro functional check, 30 December 2026

Base `2829a362f608ff4308aba81e9cd347aa33ee9af8`, macOS 27.3.1 (26C91), Apple Clang 21.0.0.
Metal reported `Apple M4 Pro`, unified memory, 1,024 maximum threads per threadgroup and a
SIMD width of 32. This standalone test measures correctness. Decision 48 reserves the
Metal speed gate for the M5 Max. No production option or default changed.

## Results

Every row below ran on the CPU at 1, 4 and 16 threads and on Metal at 1, 4, 16, 4 and 1
CPU threads. Each Metal call required a completed dispatch and a shared buffer whose
contents address matched the mapped pages. Any unexpected fallback failed the test.

| Synthetic graph | Scores checked per run | Selected | CPU order matches | Conflicts | Wrong scores |
|---|---:|---:|---:|---:|---:|
| 2,560 candidates | 2,560 | 612 | 612 | 0 | 0 |
| 4,096 candidates | 4,096 | 1,024 | 1,024 | 0 | 0 |

| Synthetic carrier | Escape scores | Layer scores over all passes | Escaped pads | Connected nets | Wrong scores |
|---|---:|---:|---:|---:|---:|
| 8 layers, facing pairs | 24,360 | 7,200 | 600 | 300 | 0 |
| 16 layers, facing pairs | 21,960 | 19,200 | 600 | 300 | 0 |
| 16 layers, fixed sides and layers | 38,200 | 320,000 | 10,000 | 5,000 | 0 |

All five Metal runs and all three CPU runs produced SHA-256
`a438596efd2eb2654e7b1c6112130a74f70bb5aec37f25b55b5d881ea8d6ccd2`.
The harness hashes every accepted score, ordered MIS index, chosen escape identity,
assigned layer and both the copper and assignment digests. It checks independence and
maximality and compares the complete ordered index vector with the CPU. The carrier
fixtures use the Item 84 generator and CPU exit connector. The layer solver is a separate
test. Its assignments do not set the connected tracks' layers. Every net passed
`copper_connected()` and `verify_routes()` found zero violations. No KiCad DRC or real-board
run was performed.

Other checks covered saturation at both signed limits, rounding boundaries, illegal
layers, partial SIMD groups, same-net exclusion on and off, tied keys and invalid edges.
Disabling the GPU, exceeding the shared-page budget by one byte, a failed submission,
truncated or corrupt advice and reversed selection order all preserved the CPU answer.
Malformed input dimensions were rejected before scoring.

## Reproduce from the repository root

Use Bash and an external build directory. The CPU executable needs no Metal SDK.
The test uses the pinned CPU library and its separate SHA-256 translation unit.

```bash
export B="$(mktemp -d)"
sandbox-exec -p '(version 1)(allow default)(deny network*)' /bin/bash -e <<'CHECK'
cmake -G Ninja -S . -B "$B/core" -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS="-O3 -Wall -Wextra -Werror -ffp-contract=off"
cmake --build "$B/core" --target kr_core -j8
flags=(-std=c++20 -ffp-contract=off -Wall -Wextra -Werror -Iinclude -I"$B/core/generated" -pthread)
suite=(src/gpu_scoped_metal.cpp tests/test_item202_metal_scoped_gpu.cpp "$B/core/libkr_core.a" src/input_sha256.cpp)
live=(-DKR_TEST_SCOPED_METAL -fobjc-arc src/gpu_scoped_metal_impl.mm -framework Metal -framework Foundation)
clang++ "${flags[@]}" -O3 "${suite[@]}" -o "$B/cpu"
"$B/cpu"
clang++ "${flags[@]}" -O3 "${live[@]}" "${suite[@]}" -o "$B/live"
"$B/live"
for san in address undefined thread; do
  clang++ "${flags[@]}" -O1 -g -fno-omit-frame-pointer -fsanitize="$san" -fno-sanitize-recover=all \
    src/gpu_mis.cpp src/gpu_bga_escape.cpp "${suite[@]}" -o "$B/$san"
  "$B/$san"
done
clang++ "${flags[@]}" -O0 -fprofile-instr-generate -fcoverage-mapping "${live[@]}" "${suite[@]}" -o "$B/cov"
LLVM_PROFILE_FILE="$B/scoped.profraw" "$B/cov"
xcrun llvm-profdata merge -sparse "$B/scoped.profraw" -o "$B/scoped.profdata"
xcrun llvm-cov report "$B/cov" -instr-profile="$B/scoped.profdata" src/gpu_scoped_metal.cpp src/gpu_scoped_metal_impl.mm
CHECK
```

CPU Release, ASan, UBSan and TSan passed at all three thread counts. The sanitizer
builds instrument the harness, facade, both CPU scoring and selection units and SHA-256.
The rest of the core archive is Release. LLVM line coverage was 65/67 (97.01%) in the
facade and 212/218 (97.25%) in the Objective-C++ host. LLVM does not instrument the
runtime-compiled shader.

## Integration notes

Both workloads are class C advice. Supply `kr::gpu::scoped_metal::submit_metal` as
`Options::submit` only in the opt-in Apple target. Pass the graph, metrics and weights
to `evaluate(MisBatch{...}, options)` at the negotiation dispatch site. The existing
post-dispatch hook lacks the metrics. Use the verified scores and canonical indices as
the advisory, preserving the CPU priority and copper checks. For Item 84, call
`evaluate` with the corresponding batch and current weights in the two advisory
scorers. Keep the CPU solvers and propagate `fallback_reason` to the report.

The CPU packs input rows into shared pages and collects the output vectors. Metal
uses those same pages without a staging transfer. The facade recomputes the full CPU
answer for validation, including an extra score pass inside the Item 84 solvers.
Production integration, device selection and end-to-end performance remain open.
