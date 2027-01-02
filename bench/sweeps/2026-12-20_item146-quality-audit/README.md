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

## Main runs from 22 to 26 December 2026

Commit `1eb80e959` includes PR #326. The first push to `main` with that commit ended at `107efbb9b`.
GitHub recorded 21 pushes through `3fbd1cfd2`. The workflow passed on 20 of them.

On 25 December, the step **Check changed C++ files** failed in `clang-tidy` on `3d8fec021`.
The next six runs passed. Each `clang-tidy` job compares the head commit with its parent.
These results do not confirm a correction for the failed step.

The table gives the day in UTC and the duration of each job in seconds, from `started_at` to `completed_at`.
The jobs ran in parallel. Each job passed unless the table shows a failure.
The last two columns give the artifact IDs for `codeql-c-cpp` and `codeql-python`.

Each `hardened` log shows eight Python tests of the mutation reporter before the C++ tests.
CTest reported zero failures in each run. The totals include the cases that CTest skipped.
The CTest duration is part of the job duration.

| Day | GitHub run | Head | CodeQL C++ (s) | CodeQL Python (s) | `clang-tidy` (s) | `hardened` (s) | CTest pass / skip / total | CTest (s) | C++ ID | Python ID |
|---|---|---|---:|---:|---:|---:|---:|---:|---|---|
| 22 | [51197771544](https://github.com/lfarrand/hyperroute/actions/runs/51197771544) | `107efbb9b` | 1344 | 411 | 84 | 1385 | 1598 / 3 / 1601 | 334.47 | 17608585953 | 17605628862 |
| 23 | [51224570095](https://github.com/lfarrand/hyperroute/actions/runs/51224570095) | `2008e9010` | 1499 | 324 | 46 | 1527 | 1651 / 3 / 1654 | 385.97 | 17619447016 | 17618027543 |
| 23 | [51231814118](https://github.com/lfarrand/hyperroute/actions/runs/51231814118) | `50cb49738` | 1943 | 349 | 66 | 1218 | 1675 / 3 / 1678 | 265.14 | 17623500150 | 17621197727 |
| 23 | [51243578212](https://github.com/lfarrand/hyperroute/actions/runs/51243578212) | `99e13dbdb` | 1501 | 412 | 29 | 920 | 1685 / 3 / 1688 | 214.63 | 17625174655 | 17625698307 |
| 23 | [51264189093](https://github.com/lfarrand/hyperroute/actions/runs/51264189093) | `30abf17ce` | 1560 | 361 | 23 | 1577 | 1721 / 3 / 1724 | 383.63 | 17635622013 | 17634895185 |
| 23 | [51300784894](https://github.com/lfarrand/hyperroute/actions/runs/51300784894) | `b8e9b19e5` | 1467 | 408 | 74 | 1152 | 1749 / 3 / 1752 | 253.62 | 17650972943 | 17647279905 |
| 23 | [51308260617](https://github.com/lfarrand/hyperroute/actions/runs/51308260617) | `dd72f691d` | 1429 | 347 | 25 | 1553 | 1750 / 3 / 1753 | 371.87 | 17654117218 | 17652271749 |
| 23 | [51370520125](https://github.com/lfarrand/hyperroute/actions/runs/51370520125) | `55e431881` | 2160 | 362 | 139 | 1578 | 1791 / 3 / 1794 | 379.42 | 17679629929 | 17678906952 |
| 23 | [51412751188](https://github.com/lfarrand/hyperroute/actions/runs/51412751188) | `8e971e1e7` | 1589 | 375 | 34 | 1063 | 1810 / 3 / 1813 | 245.87 | 17698439177 | 17696669535 |
| 23 | [51440512744](https://github.com/lfarrand/hyperroute/actions/runs/51440512744) | `dcdaee337` | 2117 | 341 | 49 | 1349 | 1812 / 3 / 1815 | 305.82 | 17711755707 | 17707869686 |
| 24 | [51498127349](https://github.com/lfarrand/hyperroute/actions/runs/51498127349) | `ca6278a21` | 1710 | 347 | 42 | 1302 | 1904 / 3 / 1907 | 314.04 | 17734160914 | 17730864854 |
| 24 | [51538739691](https://github.com/lfarrand/hyperroute/actions/runs/51538739691) | `8014f3786` | 1895 | 383 | 30 | 1005 | 1963 / 3 / 1966 | 237.00 | 17749708214 | 17748228067 |
| 24 | [51572284329](https://github.com/lfarrand/hyperroute/actions/runs/51572284329) | `be97fdadd` | 1644 | 348 | 28 | 1201 | 1990 / 3 / 1993 | 266.04 | 17764253060 | 17761923061 |
| 24 | [51586056466](https://github.com/lfarrand/hyperroute/actions/runs/51586056466) | `c1cbf41b0` | 2268 | 351 | 24 | 1246 | 2040 / 3 / 2043 | 270.60 | 17770636617 | 17767999520 |
| 25 | [51768074906](https://github.com/lfarrand/hyperroute/actions/runs/51768074906) | `3d8fec021` | 2236 | 400 | [56 fail](https://github.com/lfarrand/hyperroute/actions/runs/51768074906/job/160038664762) | 1771 | 2081 / 3 / 2084 | 440.27 | 17843197490 | 17841876947 |
| 25 | [51809215179](https://github.com/lfarrand/hyperroute/actions/runs/51809215179) | `6bd19235e` | 1957 | 383 | 25 | 1330 | 2215 / 3 / 2218 | 300.61 | 17859740751 | 17857897110 |
| 25 | [51834227678](https://github.com/lfarrand/hyperroute/actions/runs/51834227678) | `dcdda265e` | 2613 | 365 | 52 | 2206 | 2348 / 6 / 2354 | 647.72 | 17872006749 | 17869664978 |
| 25 | [51861775866](https://github.com/lfarrand/hyperroute/actions/runs/51861775866) | `6d53097ab` | 2322 | 432 | 35 | 1710 | 2415 / 6 / 2421 | 474.38 | 17879657343 | 17877468756 |
| 26 | [51922889265](https://github.com/lfarrand/hyperroute/actions/runs/51922889265) | `b99eefc90` | 2385 | 377 | 37 | 2470 | 2463 / 6 / 2469 | 687.69 | 17904107342 | 17902801702 |
| 26 | [51948907811](https://github.com/lfarrand/hyperroute/actions/runs/51948907811) | `7684f177a` | 2986 | 389 | 40 | 1624 | 2489 / 6 / 2495 | 451.97 | 17914109757 | 17912626534 |
| 26 | [51966323242](https://github.com/lfarrand/hyperroute/actions/runs/51966323242) | `3fbd1cfd2` | 2444 | 436 | 33 | 1800 | 2539 / 6 / 2545 | 472.97 | 17920483253 | 17918953329 |

## Open checks

GitHub skipped `mutation` on all 21 pushes. GitHub lists no `schedule` or `workflow_dispatch` run of this workflow on `main` in this period.
The first Monday after the merge is 28 December. The schedule specifies 04:17 UTC.
The local result of 9/9 gives no CI total or duration for the mutation sample.

Item 146 stays in progress. The CI record still needs the mutation run link and duration.
It also needs the counts of faults that the tests detected, missed or did not check.

We checked the artifact IDs only. The review of both reports and the failed `clang-tidy` step remains open.

## Reconciliation (2027-01-02, Plan Item 1099)

All open hosted checks above are now closed in
[2027-01-02 Item 1099 hosted quality evidence](../2027-01-02_item1099-hosted-quality/README.md):
hosted `workflow_dispatch` run [`53264940609`](https://github.com/lfarrand/hyperroute/actions/runs/53264940609)
on `main` (`cc7cdce8f`) passed all five jobs — including the first complete hosted `mutation` run
(`9/9` detected, `0` survived, `0` not tested, `2,720 s`), downloaded and triaged both live C++
(`26` findings, artifact `18455509671`) and Python (`8` findings, artifact `18452666643`, with the
`py/insecure-protocol` alert in `tools/service_isolation.py` fixed and regression-tested) SARIF
reports, and documented the root causes and Merge Train 21/26/30 fixes for the 25/27/28 Dec
`clang-tidy` and 28 Dec `mutation` setup failures.
