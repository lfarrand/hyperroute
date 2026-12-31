# Item 146: Linux `x86_64` Hardened `libstdc++`, Static Analysis, and AVX2 Mutation Kill-Rate Audit (`ub-3`)

Run on 30-31 December 2026 (completed `2026-12-31T03:28:36Z`) at pinned base commit `2829a362f608ff4308aba81e9cd347aa33ee9af8` with zero tracked source edits.
Host: `ub-3` (Ubuntu 26.04.1 LTS, Linux `7.0.0-56-generic x86_64`, Intel(R) N100, 4 logical CPUs, `avx`/`avx2`/`avx_vnni` present, `avx512` absent).
All builds, CTest runs, static analysis, and mutation runs executed in an offline mount/network namespace (`unshare --mount --net` with loopback only).
All durations below are Linux `ub-3` shared-host CI-cost estimates; they make no StudyPC or router speed claim (`speed_claim: null`).

## Summary

| Check | Scope | Result | Elapsed (s) | Notes |
| --- | --- | --- | ---: | --- |
| Hardened Release build | `g++-14` 14.3.0, `-O3 -Wall -Wextra -Werror -ffp-contract=off -D_GLIBCXX_ASSERTIONS -D_FORTIFY_SOURCE=2` | Pass (`959/959` C++ TUs) | 3,134.08 | Zero `-U_GLIBCXX_ASSERTIONS`/`-U_FORTIFY_SOURCE`/`-w` overrides |
| Unhardened Release build | `g++-14` 14.3.0, `-O3 -Wall -Wextra -Werror -ffp-contract=off` | Pass (`959/959` C++ TUs) | 6,981.20 | Baseline comparison build on identical commit |
| Hardened `[golden]` suite | `kr_tests '[golden]'` (`29` cases, `3/3` `test_golden.cpp`) | **Pass (`12/12` hashes, `0` mismatches)** | 8.22 | `1,762` assertions, `0` failures, `0` skips |
| Unhardened `[golden]` suite | `kr_tests '[golden]'` (`29` cases, `3/3` `test_golden.cpp`) | **Pass (`12/12` hashes, `0` mismatches)** | 5.83 | Bit-for-bit identical session hashes to hardened build |
| Hardened full CTest | `5,660` targets (`5,429` Catch2 + `1` browser + `230` Python) | **`5,632` distinct pass, `26` skip, `2` fail, `0` `_GLIBCXX_ASSERTIONS` traps** | 6,881.31 + 3.83 | `5,625` initial (`-j 2`) + `7/9` serial rerun; failures `#4284`, `#5317` (see below) |
| Unhardened full CTest | `5,660` targets (`5,429` Catch2 + `1` browser + `230` Python) | **`5,633` pass, `26` skip, `1` fail** | 5,008.41 + 0.50 | Identical `26` opt-in skips; `#4284` fails identically |
| `clang-tidy-18` (GUI) | `33` `src/gui_*.cpp` files (`--warnings-as-errors='*'`) | **Pass (`0` project diagnostics)** | 141.54 | `907` non-user-code warnings suppressed by `.clang-tidy` |
| `clang-tidy-18` (Core) | `23` router/geometry/verify/SIMD/sparse/SPICE `.cpp` files | **Pass (`0` project diagnostics)** | 170.98 | `1,134` non-user-code warnings suppressed by `.clang-tidy` |
| `cppcheck` 2.19.0 (Core) | `23` core `.cpp` files (`--enable=warning,performance,portability`) | **Exit `0` (`0` errors, `40` warnings)** | 195.95 | Report-only; breakdown recorded in `results.json` |
| Mutation reporter tests | `tests/python/test_mutation.py` | **Pass (`13/13`)** | 1.41 | Verified offline and directly |
| Standalone `tests/mutation.py` | Isolated temporary copy (`main()`) | **Unscored (`[761/956]` compile failure)** | 3,798.71 | Upstream drift: omits `experiments/` needed by `tests/test_gpu_bga_escape.cpp:16` |
| Hardened x86-64/AVX2 mutation | `tests/mutation.py:measure(source, hard)` | **`8/8` killed (`100.0%`), `0` survived, `1` not tested (`avx512`)** | 650.23 | Includes `src/exact_copper_simd_avx2.cpp` (`avx2` killed); `5/5` source hashes restored |
| Release x86-64/AVX2 mutation | `tests/mutation.py:measure(source, release)` | **`8/8` killed (`100.0%`), `0` survived, `1` not tested (`avx512`)** | 692.36 | Identical `8/8` kill rate (`100.0%`); `6/6` restored baseline cases passed |

### Linux `ub-3` CI-Cost Estimate vs Ordinary Release

- **Build wall time (`g++-14`, `-j 4`):** hardened `3,134.08 s` vs ordinary Release `6,981.20 s` (delta `-3,847.12 s`). Concurrent background jobs on this 4-core host drove load averages above `20` during the later baseline build, so wall time on `ub-3` cannot isolate pure compile-time hardening overhead.
- **Full CTest wall time (`-j 2`, `5,660` targets):** hardened `6,881.31 s` (`+3.83 s` serial rerun) vs ordinary Release `5,008.41 s` (`+0.50 s` serial rerun), a delta of `+1,872.90 s` (`+37.4%`) on initial pass (`+1,876.23 s` including serial reruns), likewise subject to shared-host contention.
- **`[golden]` suite wall time (`29` cases):** hardened `8.22 s` vs ordinary Release `5.83 s` (delta `+2.39 s`, `+41.0%`), with identical `12/12` session hashes.
- **Scope caveat:** These numbers are Linux `ub-3` CI-cost estimates only (`speed_claim: null`) and make no StudyPC or solver performance claim.

## Hardened `libstdc++` Failure Attribution (Zero Hardening Traps)

Scanning `hard-first.txt`, `hard-rest.txt`, `hard-serial.log`, and `release.xml` confirmed **0 `_GLIBCXX_ASSERTIONS` traps** across all `5,660` CTest targets.

1. **`#4284` (`KiCad plots rotated artwork and detects changes on a partly covered back stencil`, `tests/test_non_pad_aperture_verify.cpp:225,283`) — pre-existing environment mismatch (fails in both `hard` and `release`):**
   Ubuntu 26.04's `kicad-cli` emits `%TF.GenerationSoftware,KiCad,Pcbnew,10.0.9-10.0.9~ubuntu26.04.1*%`, which does not contain the exact substring `KiCad,Pcbnew,10.0.9*`. That executes `SKIP("Live aperture test needs KiCad 10.0.9")` inside `CHECK(check(original).empty())`, which Catch2 reports as an unexpected exception.
2. **`#5317` (`Parallel native workers initialize sandbox and offload cleanly`, `tests/test_ai_native_worker.cpp:735`) — intermittent Catch2 `OutputRedirect` assertion race (not a `libstdc++` assertion):**
   Failed in `hard-ctest` and `hard-serial` with Catch2's `catch_output_redirect.hpp:40` assertion `Assertion '!m_redirectActive && "redirect is already active"' failed` (`SIGABRT`). Passed in `release-ctest` (`0.02 s`), and passed `3/5` in direct serial probes on the hardened `kr_tests` binary (`2/5` hit the same Catch2 `OutputRedirect` assertion).

The other `7` initial `-j 2` failures in `hard-ctest` (`#5031`, `#5126`-`#5130`, `#5480`) all passed on serial rerun (`hard-serial`) and in `release-ctest`. All `26` CTest skips are identical opt-in live KiCad/ngspice/demo tests in both `hard` and `release`.

## Static Analysis (`clang-tidy-18` & `cppcheck`)

- `clang-tidy-18 --verify-config --config-file=.clang-tidy` passed with `No config errors detected.` Enabled checks in `.clang-tidy`: `bugprone-branch-clone`, `bugprone-integer-division`, `bugprone-sizeof-expression`, `performance-for-range-copy`, scoped to project headers via `HeaderFilterRegex: '(^|/)(include/kr/|src/[^/]+\.hpp$|tests/[^/]+\.hpp$)'`.
- `33` GUI files (`src/gui_*.cpp`) under `--warnings-as-errors='*'`: `0` errors, `0` project diagnostics (`907` non-user-code system/third-party header warnings intentionally filtered by `.clang-tidy`).
- `23` core files (`src/router*.cpp`, `src/geometry.cpp`, `src/verify.cpp`, `src/exact_copper_simd{,_avx2,_avx512}.cpp`, `src/sparse_{lu,solver_dispatch}.cpp`, `src/spice_sim.cpp`): `0` errors, `0` project diagnostics (`1,134` non-user-code system/third-party header warnings intentionally filtered by `.clang-tidy`).
- `cppcheck 2.19.0` on the `23` core files (`--std=c++20 --enable=warning,performance,portability --template=gcc -DKR_EXACT_SIMD_X86_64=1 -DNDEBUG`): exit `0`, `0` errors, `40` report-only warnings (`16` `danglingTempReference`, `12` `invalidPointerCast`, `2` `oppositeInnerCondition`, `2` `accessMoved`, and `1` each of `duplInheritedMember`, `returnByReference`, `passedByValueCallback`, `nullPointer`, `arrayIndexThenCheck`, `iterateByValue`, `passedByValue`, `useInitializationList`).

## x86-64 / AVX2 Mutation Kill-Rate Audit (`tests/mutation.py`)

### Upstream Runner Finding (Not Modified on Pinned Base)

Running `python3 -u tests/mutation.py` directly failed during the isolated temporary-tree build at `[761/956]` (`3,798.71 s`, exit `1`): `tests/test_gpu_bga_escape.cpp:16` includes `../experiments/gpu_bga/connections.hpp`, while `tests/mutation.py:120` copies only `("cmake", "docs/troubleshooting", "fuzz", "include", "src", "tests", "tools")` and omits `experiments/`. This is recorded as an unscored runner drift finding without modifying tracked files.

### Direct `measure(source, build)` Audit on Hardened and Release Builds

| ID | Source | Section | Hardened (`hard`) | Release (`release`) | Killing Catch2 Test |
| ---: | --- | --- | --- | --- | --- |
| 1 | `src/geometry.cpp` | `null` | killed | killed | `point and segment distances` |
| 2 | `src/geometry.cpp` | `null` | killed | killed | `segments_intersect agrees in all eight orders and rejects disjoint boxes` |
| 3 | `src/geometry.cpp` | `null` | killed | killed | `polygon containment` |
| 4 | `src/verify.cpp` | `null` | killed | killed | `routed copper keeps the routed margin from routed copper, the full margin from pads` |
| 5 | `src/verify.cpp` | `null` | killed | killed | `routed copper keeps the routed margin from routed copper, the full margin from pads` |
| 6 | `src/verify.cpp` | `null` | killed | killed | `verifier rejects touching copper even at zero clearance` |
| 7 | `src/exact_copper_simd.cpp` | `reference` | killed | killed | `Via scans include the squared distance limit` |
| 8 | `src/exact_copper_simd_avx2.cpp` | `avx2` | **killed** | **killed** | `Via scans include the squared distance limit` |
| 9 | `src/exact_copper_simd_avx512.cpp` | `avx512` | unavailable | unavailable | `not tested (avx512 unavailable on Intel(R) N100)` |

- **Testable kill rate:** `8/8` (`100.0%`), `0` survived, `1` not tested (`avx512` absent on Intel N100), identical on both `hard` and `release`.
- **Restoration integrity:** All `5/5` mutated source files matched their pre-run SHA-256 digests bit-for-bit after both runs, and all `6/6` baseline Catch2 cases passed after rebuilding the restored tree.

Complete machine-readable evidence is recorded in [results.json](results.json) and validated by `tests/python/test_item146_x86_64_record.py`.
