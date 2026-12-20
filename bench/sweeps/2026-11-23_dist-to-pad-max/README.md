# Hot-loop `std::max({0.0, ...})` -> binary `std::max` A/B (2026-11-23, Lee's PC)

Replaces the four hot-loop `std::max(std::initializer_list<double>)` expressions across three lines in `src/router_search.cpp` (two in `dist_to_pad` on lines 2121–2122 for `dx`/`dy`, plus single `(x, y)` decode per node, and two in `make_corridor` on line 1927 for `dx`/`dy`) with nested binary `std::max(0.0, std::max(...))`. On Windows, MSVC's STL dispatches `std::max(initializer_list)` to a non-inlined library routine (`__std_max_element_8` / `_Byte_length` in `vector_algorithms.cpp`), which the `video` active-CPU profile measured at `10.41% + 0.68%` of active CPU.

**Base:** `main` `e5ae357`. **Fix:** `perf-dist-to-pad-max` (`src/router_search.cpp` only; no route or expansion changes). Full KiCad 10.0.8 round-trip record: `pc/0005` in [BENCHMARK_HISTORY.md](../../../docs/BENCHMARK_HISTORY.md) (`171.6 s` total, `2703/2875` routed, `0` new DRC).
**Machine:** Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, 126 GB RAM, Windows 11 Pro; PC in use, no other router running).
**Protocol:** `tools/ab_bench.py --rounds 3 --require-identical` across all 8 KiCad 10.0.8 demos with `--large-pages` (same exported DSNs and `.kicad_pro` rules on both OSes).

## 1. Windows 11 Pro (`Clang 23.1.6 -O3 -ffp-contract=off`, MSVC STL 14.52)

Raw data: [ab_win.json](ab_win.json). All 48 runs (`2 variants x 3 rounds x 8 demos`) produced **byte-identical `.ses` hashes and identical expansions** (`--require-identical` exited 0).

| board | base (s) | fix (s) | fix vs base | expansions |
|---|---:|---:|---|---:|
| `ecc83-pp` | 0.03 [0.03..0.06] | 0.03 [0.03..0.06] | 0.99x (not resolved) | 51,968 |
| `complex_hierarchy` | 0.26 [0.24..0.28] | 0.22 [0.21..0.24] | **1.17x (faster)** | 1,020,459 |
| `multichannel_mixer-unrouted` | 0.96 [0.91..0.99] | 0.80 [0.76..0.82] | **1.21x (faster)** | 5,026,043 |
| `pic_programmer` | 1.02 [0.94..1.19] | 0.90 [0.74..1.02] | 1.13x (not resolved) | 5,311,093 |
| `StickHub` | 1.92 [1.90..2.09] | 1.32 [1.28..1.34] | **1.45x (faster)** | 6,632,984 |
| `interf_u` | 8.65 [8.60..8.93] | 8.22 [8.17..9.56] | 1.05x (not resolved) | 57,178,706 |
| `kit-dev-coldfire-xilinx_5213` | 47.35 [47.09..47.48] | 37.04 [36.86..37.19] | **1.28x (faster)** | 192,475,837 |
| `video` | 140.34 [139.90..140.79] | 122.88 [121.89..124.18] | **1.14x (faster)** | 715,031,871 |
| **sum of medians** | **200.54** | **171.42** | **1.17x (-29.12 s, -14.5%)** | **982,728,961** |

## 2. Linux check (WSL2 Ubuntu 24.04, `GCC 13.3.0 -O3 -ffp-contract=off`, `libstdc++`)

Raw data: [ab_linux.json](ab_linux.json). All 48 runs produced **byte-identical `.ses` hashes** — both between `base` and `fix`, and **8/8 byte-identical to the Windows Clang sessions above**.

| board | base (s) | fix (s) | fix vs base | expansions |
|---|---:|---:|---|---:|
| `ecc83-pp` | 0.05 [0.05..0.05] | 0.05 [0.05..0.05] | 0.98x (not resolved) | 51,968 |
| `complex_hierarchy` | 0.24 [0.23..0.26] | 0.26 [0.23..0.28] | 0.93x (not resolved) | 1,020,459 |
| `multichannel_mixer-unrouted` | 0.85 [0.84..0.90] | 0.86 [0.82..0.88] | 0.99x (not resolved) | 5,026,043 |
| `pic_programmer` | 0.89 [0.78..0.89] | 0.81 [0.79..0.86] | 1.10x (not resolved) | 5,311,093 |
| `StickHub` | 1.25 [1.24..1.29] | 1.24 [1.22..1.26] | 1.01x (not resolved) | 6,632,984 |
| `interf_u` | 8.28 [8.16..8.35] | 8.10 [8.06..8.46] | 1.02x (not resolved) | 57,178,706 |
| `kit-dev-coldfire-xilinx_5213` | 37.96 [37.52..38.56] | 37.45 [37.27..38.38] | 1.01x (not resolved) | 192,475,837 |
| `video` | 128.62 [128.14..128.87] | 128.56 [128.19..129.63] | 1.00x (not resolved) | 715,031,871 |
| **sum of medians** | **178.15** | **177.32** | **1.005x (no regression)** | **982,728,961** |

`libstdc++` already inlined the 3-element `initializer_list` call on Linux (so all 8 Linux boards are `not resolved`, `0.93x`–`1.10x`, zero regression). Removing the MSVC library call eliminates the Windows penalty: `StickHub` drops from `1.92 s` to `1.32 s` (`1.45x`), `coldfire` from `47.35 s` to `37.04 s` (`1.28x`), and `video` from `140.34 s` to `122.88 s` (`1.14x`).
