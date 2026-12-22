# kicad-router

High-performance heterogeneous autorouter for KiCad.

## Status

**MVP skeleton (v0.1.0)** — research foundation + shippable CLI structure.

This repository contains the design and scaffolding that turns the extensive GPU kernel research
(zero-LDS wavefront helpers, RDNA Wave32, ClusteredReduce, heterogeneous device selection,
AVX CPU path, multi-backend strategy) into a concrete executable.

### What works today

- Cross-platform CMake build (Linux / macOS / Windows, x86_64 / arm64)
- CLI that accepts a board, creates a temporary working copy, selects a device, and writes output
- Heterogeneous device selector (prefers RDNA Wave32 / HIP for pathfinding, falls back to CPU+AVX2)
- Portable `wavefront.hpp` (Metal + HIP/CUDA + host fallback) with exclusive scan, butterfly reduce, block steal, and compacted enqueue
- Catch2 unit + smoke tests
- Benchmark harness skeleton (Python) ready to compare against freerouting / fastroute / others

### What is progressive

- Full Specctra DSN/SES and native `.kicad_pcb` parsers
- Complete persistent-thread Delta-Stepping kernels on GPU backends
- Full DRC, length matching, diff-pairs, curved/any-angle refinement
- Production multi-backend binaries (HIP, Metal, CUDA, Vulkan, SYCL)

## Building

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Optional backends (enable as available on the host):

```bash
cmake -S . -B build -DKR_ENABLE_HIP=ON -DKR_ENABLE_METAL=ON ...
```

## Usage

```bash
./build/kicad-router --input board.kicad_pcb --output routed.kicad_pcb --verbose
./build/kicad-router --list-devices
./build/kicad-router --input board.dsn --output board.ses --backend hip
```

## Design principles (from research)

- Prefer Wave32 on all RDNA devices (lock via HIP `-mwavefrontsize32` or Vulkan subgroup size control).
- Zero-LDS hot path using hierarchical ClusteredReduce / ShuffleXor and the helpers in `wavefront.hpp`.
- Dynamic device selection: GPU for large parallel phases, CPU+AVX for small boards and post-processing.
- Specctra DSN/SES as the primary interchange format for maximum compatibility with existing tools and benchmarks.

## Benchmarking

```bash
python3 benchmarks/bench.py --boards path/to/boards --router ./build/kicad-router
```

Score DRC with `kicad-cli pcb drc` when available so results are comparable to public autorouter benches.

## License

Research prototype — see project documentation for full analysis artifacts.
