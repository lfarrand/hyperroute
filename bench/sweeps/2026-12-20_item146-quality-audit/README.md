# Item 146: Code quality workflow and initial findings audit

Date: 2026-12-20
Base commit: `origin/main` `5b77f97a` (PR #380)
Pull request: [#326](https://github.com/lfarrand/hyperroute/pull/326) (`item-146-quality-checks`)

## Summary

The [Code quality workflow](../../../.github/workflows/quality.yml) runs four optional jobs:
`codeql` (C++ and Python), `clang-tidy`, `hardened` (`-D_GLIBCXX_ASSERTIONS`), and `mutation`.
The eight required checks in `.github/workflows/ci.yml` do not change.
Production binaries and release builds do not change.

## CI run durations and results on PR #326

| Job | PR #326 run `50548227662` (`715f6909`) | PR #326 run `50599277547` (`4e22384f`) | Notes |
|---|---|---|---|
| `codeql (c-cpp, manual)` | Pass, ~14 min 7 s | Pass, SARIF `48,488` bytes (artifact `17355263108`) | `upload: never`, artifact only |
| `codeql (python, none)` | Pass, ~2 min 11 s | Pass, ~2 min 0 s, SARIF `72,926` bytes (artifact `17355187801`) | `upload: never`, artifact only |
| `clang-tidy` | Failed (`github.event.before` unfetched) | Pass, ~32 s (`08:02:01` to `08:02:33` UTC) | Fixed with `fetch-depth: 2` and `HEAD^1` |
| `hardened` | Pass, 1,057 C++ tests (`184.21 s` CTest) | Pass, 1,057 C++ tests (`222.48 s` CTest) | GCC `-D_GLIBCXX_ASSERTIONS` |
| `mutation` | Skipped on pull request | Skipped on pull request | Runs on Mondays or `workflow_dispatch`; measured locally below |

## Finding 1: `clang-tidy` Catch2 third-party header filter leak (fixed)

In PR #326 run `50599277547` (`clang-tidy`, job `156130307244`), `clang-tidy-18` reported one warning
inside a fetched third-party Catch2 header:

- `build/_deps/catch2-src/src/catch2/catch_tostring.hpp:64:46` (`bugprone-sizeof-expression`)

The previous `HeaderFilterRegex: '(^|/)(include/kr|src|tests)/'` matched `/src/` inside
`build/_deps/catch2-src/src/`.
All project headers in `src/` and `tests/` sit directly under those folders.
`.clang-tidy` now uses `HeaderFilterRegex: '(^|/)(include/kr/|src/[^/]+\.hpp$|tests/[^/]+\.hpp$)'`.
A regression test in `tests/python/test_mutation.py` verifies that project headers match and that
`build/_deps/catch2-src/src/catch2/catch_tostring.hpp` does not match.

## Finding 2: `clang-tidy-18` 24-file local audit (WSL Ubuntu `ext4`)

Tool: Ubuntu `clang-tidy-18` (`18.1.3`) with `.clang-tidy` and `compile_commands.json` from `clang++-18`.

- **Core geometry, verifier, SIMD kernels and PR #326 tests (7 files): 0 errors, 0 warnings.**
  Checked: `src/geometry.cpp`, `src/verify.cpp`, `src/exact_copper_simd.cpp`,
  `src/exact_copper_simd_avx2.cpp`, `src/exact_copper_simd_avx512.cpp`,
  `tests/test_exact_clearance_simd.cpp`, `tests/test_router.cpp`.
- **Newly merged modules from `main` (17 files): 0 errors, 9 informational warnings.**
  Checked: `src/zone_signature.cpp`, `src/fab_profile_audit.cpp`, `src/copperhead_parity.cpp`,
  `src/input_referee.cpp`, `src/board_audit.cpp`, `src/audit_report.cpp`, `src/pour_cost.cpp`,
  `src/gerber_reader.cpp`, `src/altium_reader.cpp`, `src/allegro_reader.cpp`, `src/routing_plan.cpp`,
  `src/cross_format.cpp`, `src/finding_witness.cpp`, `src/power_planes.cpp`,
  `src/operating_power.cpp`, `src/pin_audit.cpp`, `src/thermal_dc.cpp`.

All 9 warnings are benign and remain report-only (no `WarningsAsErrors`):

| File and line | Check | Disposition |
|---|---|---|
| `src/board_audit.cpp:2712` | `bugprone-branch-clone` | Benign: explicit status priority (`Fail`, unevaluated `Unavailable`, `Pass`, empty fallback `Unavailable`). |
| `src/board_audit.cpp:2722` | `bugprone-branch-clone` | Benign: same explicit status priority for reference-plane checks. |
| `src/input_referee.cpp:265` | `bugprone-branch-clone` | Benign: separate board property key groups (`assembly_side` vs `top_only`) both set `board_top_only`. |
| `src/input_referee.cpp:299` | `bugprone-branch-clone` | Benign: separate footprint property key groups both set `comp.top_only`. |
| `src/input_referee.cpp:1268` | `bugprone-branch-clone` | Benign: separate geometric branches (`circle` vs `axes_parallel` vs `axes_perp`) kept readable. |
| `src/routing_plan.cpp:4201` | `bugprone-branch-clone` | Benign: pin/rule pending checks and unrouted/abort checks both set `PlanVerdict::Incomplete`. |
| `src/cross_format.cpp:111` | `bugprone-branch-clone` | Benign: explicit `"W"` unit branch and optional bare-watts branch both set `scale = 1.0`. |
| `src/finding_witness.cpp:114` | `bugprone-integer-division` | Benign: `INT64_MAX / 2` converted to `double` as a coarse saturation guard (truncation is below double ULP). |
| `src/finding_witness.cpp:117` | `bugprone-integer-division` | Benign: `INT64_MIN / 2` converted to `double` as a coarse saturation guard. |

## Finding 3: Hardened libstdc++ (`-D_GLIBCXX_ASSERTIONS`) local check

Compiler: GCC `13.3.0` (`-DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="-D_GLIBCXX_ASSERTIONS"`), native WSL Ubuntu `ext4`.

- Ran `kr_tests` across `[geometry],[verify],[exact_simd],[golden],[cli],[zone_signature],[fab_profile_audit],[cross-format],[finding_locations],[input_referee],[copperhead_parity],[power_planes],[board_audit],[audit_report],[gerber],[altium],[allegro],[fab158]`.
- Result: **1,557,409 assertions in 243 test cases passed** (0 failures, 0 libstdc++ assertion aborts, 14 s).

## Finding 4: Targeted mutation testing (`tests/mutation.py`)

Expanded `tests/mutation.py` from 6 to **9 faults** across all 5 target kernel files:
3 in `src/geometry.cpp`, 3 in `src/verify.cpp`, and 1 each in `src/exact_copper_simd.cpp` (scalar),
`src/exact_copper_simd_avx2.cpp` (AVX2), and `src/exact_copper_simd_avx512.cpp` (AVX-512).

### Surviving mutants turned into regression tests

1. **`src/geometry.cpp` (`if (o1 != o2 && o3 != o4)` -> `||`)** survived `"segments_intersect agrees in all eight orders and rejects disjoint boxes"` because the random walk checked only symmetry, bounding-box overlap, and `dist_segment_segment == 0` (which calls `segments_intersect`). Fixed by adding explicit overlapping-AABB near-miss checks (`{0,0}..{10,10}` against `{1,9}..{4,6}`) in `tests/test_geometry.cpp`.
2. **`src/geometry.cpp` (`if (p.x < x) inside = !inside;` -> `inside = true;`)** survived `"polygon containment"` because the test checked only an exterior point to the right of the square (0 crossings). Fixed by adding an exterior point to the left (`{-1, 1}`, 2 crossings) in `tests/test_geometry.cpp`.
3. **`src/verify.cpp` (`d < need - tol || d <= kZeroGap` -> `d < need - tol`)** survived `"verifier rejects touching copper even at zero clearance"` because the default `RouterOptions` kept `clearance_margin_um = 10` (`need > 0`). Fixed by adding a zero-margin crossing check (`clearance_margin_um = 0`) in `tests/test_router.cpp`.

### Equivalent mutant documented

- **`src/geometry.cpp` (`if (p.x < x) inside = !inside;` -> `if (p.x > x) inside = !inside;`)**:
  Equivalent for every strictly interior or strictly exterior point of a closed simple polygon.
  A horizontal ray to the left and a horizontal ray to the right cross the polygon boundary with the
  same parity (Jordan curve theorem).

### Verification run (native WSL Ubuntu `ext4`, GCC `13.3.0`, Ninja)

- Result: **Detected 9/9 faults. Survived: 0. Not tested: 0.** (Scalar, AVX2, and AVX-512 all ran.)
- Runtime (incremental rebuilds on warm build tree): `72.49 s`.
- File integrity: all 5 mutated files matched their pre-run Git SHA-256 digests bit-for-bit after restoration.

## Remaining steps after merge to `main`

Item 146 stays `in progress` until all four jobs run on `main` (including a `workflow_dispatch` run for `mutation`), both `main` CodeQL SARIF artifacts are inspected, and the `main` run links and `mutation` CI duration are recorded in `docs/PLAN.md`.
