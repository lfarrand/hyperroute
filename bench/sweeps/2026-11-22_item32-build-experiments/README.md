# Plan item 32: allocator and profile-guided build on Lee's PC (2026-11-22)

Pull request #69, branch `item-32-build-experiments` at `481a8c1` (`main` `ea758fa` plus the build
options). Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores, 32 threads, Windows 11), **in use throughout**.
Router run with `--threads 32` on the 8 KiCad demos (the DSNs of `D:\hr-clang-2026-11-21\round_1`),
`tools/ab_bench.py --require-identical`, rounds interleaved. Times are wall seconds, median and
range. A difference is called only where three or more runs of each build do not overlap; the
rest is "not resolved", which is not "no difference".

**Every session and every expansion count is identical across all seven builds, in all 222 runs.**

## 1. Clang 23.1.6: default, mimalloc, link-time optimisation, profile-guided (3 rounds)

`pc-ab-clang-mimalloc-lto-pgo.json`. Builds made by `build32.cmd`: `-DKR_MIMALLOC=ON` (mimalloc
v3.7.0 fetched by CMake, built with the same Clang, for the program's `operator new` and
`delete`; `MIMALLOC_VERBOSE=1` shows it initialised), `-DKR_LTO=ON` (`-flto=thin`, lld-link), and
`-DKR_PGO=GENERATE` then `USE` with link-time optimisation. **Training boards: pic_programmer,
StickHub, interf_u**, one run each at 32 threads; counters updated atomically.

| board | base | mimalloc | lto | pgo |
|---|---|---|---|---|
| ecc83-pp | 0.03 [0.02..0.03] | 0.03 [0.03..0.03] | 0.03 [0.02..0.03] | 0.03 [0.02..0.03] |
| complex_hierarchy | 0.25 [0.24..0.31] | 0.28 [0.25..0.31] | 0.26 [0.26..0.29] | 0.26 [0.22..0.30] |
| multichannel_mixer-unrouted | 0.96 [0.96..0.98] | 0.99 [0.97..1.05] | 0.96 [0.92..0.96] | 0.96 [0.91..0.99] |
| pic_programmer | 1.05 [0.98..1.07] | 1.07 [1.05..1.14] | 1.06 [1.04..1.15] | 1.11 [0.92..1.17] |
| StickHub | 1.91 [1.85..2.14] | 2.05 [1.88..2.17] | 1.90 [1.87..2.15] | 1.86 [1.85..2.11] |
| interf_u | 8.98 [8.61..10.71] | 8.68 [8.52..10.64] | 8.89 [8.54..10.81] | 8.46 [8.31..10.03] |
| kit-dev-coldfire-xilinx_5213 | 50.78 [48.59..53.36] | 50.64 [50.26..51.95] | 50.42 [49.94..54.82] | 48.35 [47.30..51.62] |
| video | 153.55 [153.47..154.31] | 156.31 [154.52..176.24] | 152.99 [150.04..154.09] | 151.30 [151.02..151.51] |
| **sum of medians** | 217.5 | 220.1 | 216.5 | 212.3 |

Resolved by the tool: mimalloc slower on video (0.98x); profile-guided faster on video (1.01x).
Nothing else.

## 2. Clang against MSVC 19.52, MSVC `/LTCG`, MSVC profile-guided (3 rounds)

`pc-ab-clang-vs-msvc.json`, builds by `msvc32.cmd` (`/GL`, `/LTCG`, `/GENPROFILE` then
`/USEPROFILE`, same three training boards). The PC was busier than in section 1 (compare the
Clang column with section 1's).

| board | clang | msvc | msvc-ltcg | msvc-pgo |
|---|---|---|---|---|
| ecc83-pp | 0.03 [0.03..0.03] | 0.03 [0.03..0.03] | 0.03 [0.03..0.04] | 0.03 [0.03..0.03] |
| complex_hierarchy | 0.31 [0.28..0.32] | 0.31 [0.30..0.32] | 0.30 [0.29..0.31] | 0.28 [0.28..0.30] |
| multichannel_mixer-unrouted | 1.13 [1.06..1.15] | 1.16 [1.15..1.24] | 1.18 [1.07..1.25] | 1.12 [1.00..1.14] |
| pic_programmer | 1.15 [1.07..1.37] | 1.12 [1.10..1.32] | 1.20 [1.10..1.42] | 1.05 [1.02..1.32] |
| StickHub | 2.25 [2.22..2.34] | 2.23 [2.15..2.49] | 2.25 [2.24..2.45] | 2.18 [2.16..2.25] |
| interf_u | 11.01 [10.09..11.51] | 10.45 [10.45..11.47] | 11.31 [10.73..12.48] | 10.45 [9.72..10.83] |
| kit-dev-coldfire-xilinx_5213 | 59.81 [54.61..61.29] | 59.79 [58.25..60.60] | 62.55 [59.65..64.75] | 52.97 [52.77..58.92] |
| video | 166.55 [144.54..170.40] | 165.91 [163.64..166.06] | 160.38 [159.53..172.24] | 168.55 [142.24..169.83] |
| **sum of medians** | 242.2 | 241.0 | 239.2 | 236.6 |

Resolved by the tool: MSVC slower than Clang on multichannel_mixer (0.97x). Nothing else.

## 3. Clang profile-guided again, the three largest boards (5 rounds)

`pc-ab-clang-pgo-5-rounds.json`, by `run_ab3.cmd`.

| board | base | pgo |
|---|---|---|
| interf_u | 9.43 [8.91..11.79] | 8.77 [8.55..11.58] |
| kit-dev-coldfire-xilinx_5213 | 51.08 [49.81..54.80] | 48.56 [48.26..48.89] |
| video | 149.16 [147.11..170.97] | 147.40 [146.44..179.77] |
| **sum of medians** | 209.7 | 204.7 |

Resolved: coldfire faster (1.05x). interf_u 1.07x and video 1.01x are not resolved.

## What was not run

- A quiet PC. Every figure has it in use; the ranges on video and coldfire are several seconds wide.
- Other training sets (the large boards as training, or more boards).
- `KR_LTO` or `KR_PGO` with GCC or on macOS beyond a build and one board on the cloud machine
  (GCC 13 and Clang 18: sessions identical on StickHub; Clang's also on interf_u-rules).
- The three other re-measurements of the item: instruction sets, the hoisting patch, the gain of
  #42's `norm()` change.

## Files

`build32.cmd`, `run_ab1.cmd`, `msvc32.cmd`, `run_ab3.cmd`: what ran on the PC, as it ran.

## `KR_PGO` under `clang-cl` (review of #69, 20:32 UTC)

The review found that under `clang-cl` the build passed `/clang:-fprofile-generate=...` to the
linker, which CMake runs itself there and which rejects that option. `build32.cmd` used
`clang++.exe`, so that branch had never run. The build file now gives `clang-cl` no link option:
the instrumented objects already name the profile runtime.

Checked on the PC between 20:52 and 20:56 UTC with `clang-cl.exe` 23.1.6 and Ninja, on this branch with
the corrected `CMakeLists.txt` (`clangcl_pgo.cmd` is the script as corrected afterwards: the copy
that ran gave the router a bad command line, exit 64, so the two router runs and the comparison
were repeated by hand with `--input`/`--output`):

- `KR_PGO=GENERATE` configures, builds and links, exit 0; the link line carries no `/clang:`
  option. Routing StickHub at 32 threads writes a `.profraw`, and `llvm-profdata merge` exits 0.
- `KR_PGO=USE` with that profile builds and links, exit 0.
- StickHub's session from the instrumented build, from the profile-guided build and from the
  ordinary `clang++` build (`b-base`) is the same file (SHA-256 `9EE59000...755CE8CE`), written to
  the same file name in three folders, since a session names its own file.

Not checked: the build as it was before the fix (the failure is taken from the review and from
reading the build file, not reproduced), any speed under `clang-cl`, and boards other than
StickHub.
