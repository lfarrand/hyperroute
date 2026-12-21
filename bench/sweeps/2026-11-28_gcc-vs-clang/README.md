# GCC with libstdc++ against Clang with the MSVC STL on Lee's PC (2026-11-28)

Lee asked whether C++23, or GCC and its standard library (libstdc++), could make HyperRoute
faster. This run answers the compiler and library part with a measurement. No router source
changed.

**Result: the same speed and the same routes.** Sum of medians 176.07 s (GCC) against
176.09 s (Clang). No board is resolved. Every session and every expansion count is identical
in all 48 runs.

## Set-up

- Source: `main` at `111d29b`, built twice outside the clone by [build.cmd](build.cmd).
- **gcc**: GCC 16.2.0, MinGW-Builds `x86_64-posix-seh-ucrt-rt_v14-rev1`
  (`C:\ProgramData\mingw64\mingw64\bin`), libstdc++, `-O3 -ffp-contract=off` (Release and the
  project's flags), `-static` so the program needs no MinGW DLL, `-DKR_WERROR=ON`, tests on.
- **clang**: Clang 23.1.6 with the MSVC STL (Visual Studio 18 `vcvars64`), the same flags as
  item 32's `build32.cmd`, `-DKR_WERROR=ON`.
- Lee's PC: AMD Ryzen 9 9950X3D2, 16 cores, 32 threads, Windows 11 Pro, **in use**.
- [run_ab.cmd](run_ab.cmd): `tools/ab_bench.py --require-identical`, 3 interleaved rounds,
  router options `--threads 32 --large-pages`, on the 8 demo DSNs of
  `D:\hr-clang-2026-11-21\round_1` (the same files as item 32).
- Large pages: both builds report `"status": "ok"` and no refused block (video: 2.34 GB, all in
  2 MB pages). `src/page_alloc.cpp` tests `_WIN32`, not `_MSC_VER`, so MinGW takes the same path.

## Checks

- Both builds: no warning with warnings as errors.
- GCC build: `ctest -j 16`, **353 of 353 pass**, the golden session hashes included.
- Both builds route the same: `--require-identical` passed (exit 0).

## Times (wall seconds, median and range of 3)

From [ab.out](ab.out); every run is in [ab.json](ab.json).

| board | clang | gcc | gcc vs clang |
|---|---|---|---|
| ecc83-pp | 0.17 [0.16..0.17] | 0.17 [0.16..0.17] | 1.01x (not resolved) |
| complex_hierarchy | 0.36 [0.36..0.37] | 0.37 [0.36..0.37] | 0.99x (not resolved) |
| multichannel_mixer-unrouted | 0.80 [0.79..0.82] | 0.79 [0.78..0.80] | 1.01x (not resolved) |
| pic_programmer | 1.01 [0.94..1.01] | 0.98 [0.92..1.05] | 1.02x (not resolved) |
| StickHub | 1.46 [1.42..1.52] | 1.46 [1.42..1.47] | 1.00x (not resolved) |
| interf_u | 8.89 [8.85..9.16] | 8.67 [8.47..8.96] | 1.02x (not resolved) |
| kit-dev-coldfire-xilinx_5213 | 38.93 [38.32..40.32] | 38.01 [37.23..38.64] | 1.02x (not resolved) |
| video | 124.47 [123.83..125.48] | 125.62 [125.16..130.24] | 0.99x (not resolved) |
| **sum of medians** | **176.09** | **176.07** | **1.00x** |

## What it means

- The compiler and the standard library are not where the time is. This agrees with item 32
  (Clang, MSVC, mimalloc, LTO, PGO: 5% or less) and with the 2026-11-20 micro A/B on the cloud
  machine (Clang 18 against GCC 13).
- Before the `std::max` fix of 2026-11-23, libstdc++ avoided a non-inlined MSVC STL call that
  cost Windows 1.17x. With that fix in, the MSVC STL and libstdc++ are level on this code.
- C++23 has no feature that targets the hot path (the open list and the grid reads). Moving the
  build to C++23 would only drop the older compilers that `README.md` lists.

## What was not run

- KiCad DRC: not run again. The sessions are identical to the Clang build's byte for byte, so
  the DRC result cannot differ.
- GCC with link-time or profile-guided optimisation on Windows.
- A quiet PC.

## Files

`build.cmd` and `run_ab.cmd` now find the source tree from the script folder; `ab.out` (the summary table); `ab.json` (every run).
