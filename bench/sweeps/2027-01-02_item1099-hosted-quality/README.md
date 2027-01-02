# Item 1099: Complete hosted code quality checks on `main`

Date: 2027-01-02
Base commit: `origin/main` `cc7cdce8fad4ddb34684054ab7da03299c839f65`
Reconciles: Plan Item 146 / PR [#326](https://github.com/lfarrand/hyperroute/pull/326) and
[2026-12-20 Item 146 quality audit](../2026-12-20_item146-quality-audit/README.md)

## Summary

All four optional hosted jobs in [`.github/workflows/quality.yml`](../../../.github/workflows/quality.yml)
— `codeql` (C++ and Python), `clang-tidy`, `hardened`, and `mutation` — ran to completion and passed
on `main` (`cc7cdce8f`) in `workflow_dispatch` run
[`53264940609`](https://github.com/lfarrand/hyperroute/actions/runs/53264940609).
These workflows remain optional and are not added to the required checks in `.github/workflows/ci.yml`.
All wall-clock durations below are GitHub-hosted `ubuntu-24.04` runner times and make no PC or router
speed claim (`speed_claim: null`).

| Job | Job link | Result | Started (UTC) | Completed (UTC) | Duration (s) | Key output |
| --- | --- | --- | --- | --- | ---: | --- |
| `codeql (c-cpp, manual)` | [164952153201](https://github.com/lfarrand/hyperroute/actions/runs/53264940609/job/164952153201) | Pass | `07:15:14Z` | `08:58:05Z` | 6,171 | CodeQL 2.27.7, artifact `18455509671`, `cpp.sarif` (`1,575,550` B), `26` findings (all `cpp/integer-multiplication-cast-to-long`, triaged below) |
| `codeql (python, none)` | [164952153456](https://github.com/lfarrand/hyperroute/actions/runs/53264940609/job/164952153456) | Pass | `07:15:14Z` | `07:23:57Z` | 523 | CodeQL 2.27.7, artifact `18452666643`, `python.sarif` (`1,341,359` B), `8` findings (`7` false positives, `1` fixed with regression test) |
| `clang-tidy` | [164952153583](https://github.com/lfarrand/hyperroute/actions/runs/53264940609/job/164952153583) | Pass | `07:15:21Z` | `07:34:45Z` | 1,164 | Clang `18.1.3`, `634` files processed, `0` errors, `0` GUI warnings under `--warnings-as-errors='*'`, `35` report-only warnings on non-GUI changed files |
| `hardened` | [164952153526](https://github.com/lfarrand/hyperroute/actions/runs/53264940609/job/164952153526) | Pass | `07:15:15Z` | `08:37:06Z` | 4,911 | GCC `13.3.0` `-D_GLIBCXX_ASSERTIONS`, `13/13` mutation reporter tests, `6,210` passed / `43` skipped / `6,253` total CTest (`0` failed, `1,116.43 s` CTest) |
| `mutation` | [164952153463](https://github.com/lfarrand/hyperroute/actions/runs/53264940609/job/164952153463) | Pass | `07:15:14Z` | `08:00:34Z` | 2,720 | GCC `13.3.0` Ninja, `13/13` reporter tests, **Detected `9/9` faults (`100%`), Survived: `0`, Not tested: `0`, Unavailable processor paths: `none`** |

## Hosted `main` run history (25 Dec 2026 to 2 Jan 2027)

The 2026-12-20 audit recorded the first 21 `push` runs on `main` (22–26 Dec, `51197771544` through
`51966323242`), all of which skipped `mutation`. Extending the hosted record through `cc7cdce8f`
shows 16 additional runs before `53264940609`: 15 `push` runs (all skipping `mutation`) and 1
scheduled run (`52301002837`, which failed during CMake configuration before testing any fault).
Pre-Jan-1 workflow artifacts were pruned by repository storage cleanup, so `53264940609` (`main`
`cc7cdce8f`) provides the live downloadable `main` SARIF artifacts (`18455509671` and `18452666643`),
cross-checked against `53095093951` (`merge-train-31` `13ccc4dfb`, artifacts `18397990736` and
`18392965385`), which has identical rule counts (`26` C++ and `8` Python).

| Date (UTC) | Run | Event | Head | Overall | CodeQL C++ (s) | CodeQL Python (s) | `clang-tidy` (s) | `hardened` (s) | `mutation` (s) |
| --- | --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| 2026-12-25 | [51768074906](https://github.com/lfarrand/hyperroute/actions/runs/51768074906) | `push` | `3d8fec021` | failure | 2,236 | 400 | [56 fail](https://github.com/lfarrand/hyperroute/actions/runs/51768074906/job/160038664762) | 1,771 | skipped |
| 2026-12-27 | [52102620938](https://github.com/lfarrand/hyperroute/actions/runs/52102620938) | `push` | `a4783c5f7` | failure | 2,048 | 369 | [187 fail](https://github.com/lfarrand/hyperroute/actions/runs/52102620938/job/161106872239) | 2,172 | skipped |
| 2026-12-27 | [52115320674](https://github.com/lfarrand/hyperroute/actions/runs/52115320674) | `push` | `59002284c` | success | 2,455 | 373 | 26 | 1,651 | skipped |
| 2026-12-28 | [52195973229](https://github.com/lfarrand/hyperroute/actions/runs/52195973229) | `push` | `2b1a688af` | success | 2,497 | 373 | 59 | 2,162 | skipped |
| 2026-12-28 | [52206238291](https://github.com/lfarrand/hyperroute/actions/runs/52206238291) | `push` | `6eead8c65` | failure | 1,903 | 348 | [65 fail](https://github.com/lfarrand/hyperroute/actions/runs/52206238291/job/161439299645) | 1,878 | skipped |
| 2026-12-28 | [52262018965](https://github.com/lfarrand/hyperroute/actions/runs/52262018965) | `push` | `4257e46dc` | success | 3,030 | 352 | 29 | 2,069 | skipped |
| 2026-12-28 | [52275392429](https://github.com/lfarrand/hyperroute/actions/runs/52275392429) | `push` | `33d725382` | success | 2,595 | 417 | 341 | 2,661 | skipped |
| 2026-12-28 | [52289662135](https://github.com/lfarrand/hyperroute/actions/runs/52289662135) | `push` | `930db4da9` | success | 2,302 | 401 | 55 | 2,201 | skipped |
| 2026-12-28 | [52301002837](https://github.com/lfarrand/hyperroute/actions/runs/52301002837) | `schedule` | `930db4da9` | failure | skipped | skipped | skipped | skipped | [41 fail](https://github.com/lfarrand/hyperroute/actions/runs/52301002837/job/161747589962) |
| 2026-12-28 | [52331243067](https://github.com/lfarrand/hyperroute/actions/runs/52331243067) | `push` | `9b2e07d86` | success | 3,303 | 396 | 1,030 | 2,318 | skipped |
| 2026-12-28 | [52366760735](https://github.com/lfarrand/hyperroute/actions/runs/52366760735) | `push` | `5a072ef23` | success | 3,438 | 426 | 363 | 2,718 | skipped |
| 2026-12-28 | [52412526024](https://github.com/lfarrand/hyperroute/actions/runs/52412526024) | `push` | `11a6c508a` | success | 3,822 | 495 | 238 | 2,664 | skipped |
| 2026-12-29 | [52496265469](https://github.com/lfarrand/hyperroute/actions/runs/52496265469) | `push` | `ffbc73ad5` | success | 2,836 | 398 | 246 | 3,624 | skipped |
| 2026-12-29 | [52534063703](https://github.com/lfarrand/hyperroute/actions/runs/52534063703) | `push` | `de12c4f16` | success | 3,915 | 369 | 405 | 2,899 | skipped |
| 2026-12-29 | [52568660860](https://github.com/lfarrand/hyperroute/actions/runs/52568660860) | `push` | `58e4409cb` | success | 3,560 | 500 | 754 | 3,600 | skipped |
| 2026-12-30 | [52703805396](https://github.com/lfarrand/hyperroute/actions/runs/52703805396) | `push` | `ab7ba1b75` | success | 4,163 | 449 | 275 | 2,736 | skipped |
| 2026-12-30 | [52831637530](https://github.com/lfarrand/hyperroute/actions/runs/52831637530) | `push` | `781b00cf1` | success | 6,368 | 518 | 933 | 4,541 | skipped |
| 2026-12-31 | [53040776296](https://github.com/lfarrand/hyperroute/actions/runs/53040776296) | `push` | `cc7cdce8f` | cancelled | [5,547 cancel](https://github.com/lfarrand/hyperroute/actions/runs/53040776296/job/164239399583) | 434 | 922 | 3,919 | skipped |
| 2027-01-02 | [53264940609](https://github.com/lfarrand/hyperroute/actions/runs/53264940609) | `workflow_dispatch` | `cc7cdce8f` | **success** | **6,171** | **523** | **1,164** | **4,911** | **2,720** |

## Root causes and corrections of historical failures

1. **25 Dec `clang-tidy` failure ([51768074906 / 160038664762](https://github.com/lfarrand/hyperroute/actions/runs/51768074906/job/160038664762), `3d8fec021`, `56 s`):**
   - Error: `tests/route_checks.hpp:11:10: error: 'kr/board.hpp' file not found [clang-diagnostic-error]`.
   - Root cause: CMake writes `compile_commands.json` only for compiled translation units. Passing a header directly to `clang-tidy-18 -p build` caused its fallback interpolator to pick an unrelated test fixture TU lacking `-Iinclude`.
   - Correction: Commit `33d725382` (Merge Train 21, #476) added `tools/clang_tidy_db.py` to synthesize exact compile commands for headers and test helpers, and wired it into `.github/workflows/quality.yml`.
2. **27 Dec `clang-tidy` failure ([52102620938 / 161106872239](https://github.com/lfarrand/hyperroute/actions/runs/52102620938/job/161106872239), `a4783c5f7`, `187 s`):**
   - Errors: `src/gui_app.hpp:11:10: error: 'imgui.h' file not found` and `tests/motor_trial.hpp:5:10: error: 'kr/region_infer.hpp' file not found`.
   - Root cause: Prior to `33d725382`, `quality.yml` configured CMake without `-DKR_BUILD_GUI=ON` or GLFW/OpenGL headers (omitting ImGui include directories) and without `tools/clang_tidy_db.py`.
   - Correction: Commit `33d725382` (Merge Train 21, #476) installed `libglfw3-dev` and `libgl-dev`, enabled `-DKR_BUILD_GUI=ON`, and ran `tools/clang_tidy_db.py`.
3. **28 Dec `clang-tidy` failure ([52206238291 / 161439299645](https://github.com/lfarrand/hyperroute/actions/runs/52206238291/job/161439299645), `6eead8c65`, `65 s`):**
   - Error: `src/gui_quick_canvas.hpp:10:10: error: 'imgui.h' file not found [clang-diagnostic-error]`.
   - Root cause: Pushed at `02:00Z` before Merge Train 21 (`33d725382`, `10:24Z`); same missing `-DKR_BUILD_GUI=ON` and `tools/clang_tidy_db.py`. Every subsequent `clang-tidy` run on `main` (`52275392429` through `53264940609`) passed.
4. **28 Dec scheduled `mutation` failure ([52301002837 / 161747589962](https://github.com/lfarrand/hyperroute/actions/runs/52301002837/job/161747589962), `930db4da9`, `41 s`):**
   - Error: `CMake Error: Not a file: <tmp>/source/cmake/build_commit.cmake` (`CMakeLists.txt:240`).
   - Scoring rule: `0` tested, `0` detected, `passed: false` (setup failure can never count as a pass).
   - Correction: `de12c4f16` (Merge Train 26) added `cmake/`, `docs/troubleshooting/`, `fuzz/`, and `tools/` to `tests/mutation.py`; `cc7cdce8f` (Merge Train 30) added `experiments/`; Item 1099 adds explicit `copy_build_tree()` verification of `cmake/build_commit.cmake` and all `cmake/*.cmake` inputs, pre-mutation site/control checks, zero-tested refusal, and `evaluate_hosted_mutation_job()`.
5. **31 Dec `codeql (c-cpp, manual)` cancellation ([53040776296 / 164239399583](https://github.com/lfarrand/hyperroute/actions/runs/53040776296/job/164239399583), `cc7cdce8f`, `5,547 s`):**
   - Cause: Cancelled during `2027-01-01` queue cleanup while evaluating query `3/61`.
   - Resolution: Superseded by full green run [`53264940609`](https://github.com/lfarrand/hyperroute/actions/runs/53264940609) on the exact same commit `cc7cdce8f`.

## CodeQL Python SARIF disposition (`53264940609`, artifact `18452666643`)

File: `python.sarif` (`1,341,359` bytes, SHA-256 `e8ce818819bf08e4b7a579dbd64c69aa6362a572851ce057b4afdee4f5f028d5`),
CodeQL `2.27.7`, **8 findings total** (`6` `py/path-injection`, `1` `py/insecure-protocol`, `1` `py/http-response-splitting`).

| # | Rule | Location | Disposition | Rationale / action |
| ---: | --- | --- | --- | --- |
| 1 | `py/path-injection` | `tools/studio_render_hub.py:68` | False positive (hardened) | `validate()` rejects `\`, `:`, `\x00`, empty, and dot-prefixed segments; `snapshot()` walks with `os.open(..., O_RDONLY \| O_DIRECTORY \| O_NOFOLLOW, dir_fd=parent)`. |
| 2 | `py/path-injection` | `tools/studio_render_hub.py:71` | False positive (hardened) | Leaf opened with `O_RDONLY \| O_NOFOLLOW \| O_NONBLOCK` via validated `dir_fd`; `os.fstat` enforces `S_ISREG` and `MAX_INPUT`. |
| 3 | `py/path-injection` | `tools/studio_render_hub.py:79` | False positive (hardened) | Non-`dir_fd` fallback explicitly rejects `is_symlink()` and `is_junction()` per validated segment. |
| 4 | `py/path-injection` | `tools/studio_render_hub.py:81` (`col 16`) | False positive (hardened) | Fallback verifies `path.resolve(strict=True).is_relative_to(root)` before opening. |
| 5 | `py/path-injection` | `tools/studio_render_hub.py:81` (`col 70`) | False positive (hardened) | Same line `is_file()` guard after `resolve(strict=True).is_relative_to(root)`. |
| 6 | `py/path-injection` | `tools/studio_render_hub.py:83` | False positive (hardened) | Opens file only after `validate()`, symlink/junction checks, `resolve().is_relative_to(root)`, and `fstat` regular-file check. |
| 7 | `py/insecure-protocol` | `tools/service_isolation.py:285` | **Fixed + regression test** | `ssl.create_default_context()` did not explicitly pin minimum TLS version. Updated `tools/service_isolation.py` to set `context.minimum_version = ssl.TLSVersion.TLSv1_2` and added assertion in `tests/python/test_service_isolation.py`. |
| 8 | `py/http-response-splitting` | `tools/studio_render_hub.py:195` | False positive (hardened) | `json.dumps(metadata, sort_keys=True, separators=(",", ":"))` defaults to `ensure_ascii=True`, escaping `\r`, `\n`, and control characters so header injection cannot occur. |

## CodeQL C++ SARIF disposition (`53264940609`, artifact `18455509671`)

File: `cpp.sarif` (`1,575,550` bytes, SHA-256 `0b01be3c28f45665e306b036ac580b0f12bd3d2af824418f1b75ea0fc2c276f5`),
CodeQL `2.27.7`, **26 findings total**, all `cpp/integer-multiplication-cast-to-long` (`0` memory-safety,
use-after-free, buffer-overflow, or injection findings).

| # | Location | Narrow -> wide | Disposition | Rationale |
| ---: | --- | --- | --- | --- |
| 1 | `src/serdes_com.cpp:948` | `unsigned int` -> `size_t` | Benign (bounded) | Bounded COM eye symbol count multiplied by `1` or `2`. |
| 2 | `src/serdes_com.cpp:949` | `unsigned int` -> `size_type` | Benign (bounded) | Bounded COM samples-per-UI `m` times validated symbol count. |
| 3 | `src/serdes_com.cpp:925` | `int` -> `size_type` | Benign (bounded) | Index `(i - first) * m` bounded by FFT length computed on line 923. |
| 4 | `src/studio_pcb_surface_baker.cpp:288` | `float` -> `double` | Benign (float widening) | Finite pixel blur sample times small filter weight accumulated in `double`. |
| 5 | `src/studio_pcb_surface_baker.cpp:417` | `unsigned int` -> `size_type` | False positive (guarded) | Guarded on line 414 by `8ull * b.width * b.height <= opt.texture_budget`. |
| 6 | `src/studio_rt_pathtracer.cpp:480` | `unsigned int` -> `size_t` | Benign (bounded) | Validated render dimensions (`width, height <= 4096`). |
| 7 | `src/studio_rt_pathtracer.cpp:913` | `unsigned int` -> `size_type` | Benign (bounded) | Validated render dimensions (`width, height <= 4096`). |
| 8 | `src/thermal_transient_nl.cpp:358` | `unsigned int` -> `unsigned long` | False positive (guarded) | Guarded on line 357 by `p.nx <= 128 && p.ny <= 128 / p.nx` (`<= 128`). |
| 9 | `src/gpu_wave_tables_hip.cpp:61` | `unsigned int` -> `long` | Benign (bounded) | Wave grid dimensions validated against `b.cells.size()` before indexing. |
| 10 | `src/gpu_wave_tables_hip.cpp:41` | `unsigned int` -> `unsigned long` | Benign (bounded) | Wave grid dimensions validated against `b.cells.size()` and `uint32` bounds. |
| 11 | `src/hip_wave_tables.cpp:21` | `int` -> `size_t` | False positive (guarded) | Guarded on line 17 by `I(g.width) * g.height > INT32_MAX / g.layers`. |
| 12 | `src/panel_packing_opt.cpp:309` | `int` -> `int64_t` | Benign (bounded) | Small sheet kit count times `yield_per_mille` (`<= 1000`). |
| 13 | `src/pdn_cavity.cpp:183` | `int` -> `size_type` | Benign (bounded) | Bounded plane mesh dimensions `nx * ny`. |
| 14 | `src/router_bounds.cpp:150` | `float` -> `double` | Benign (float widening) | Finite via cost times finite transition multiplier promoted to `double`. |
| 15 | `src/router_search.cpp:3601` | `float` -> `double` | Benign (float widening) | Finite via cost times finite transition multiplier promoted to `double`. |
| 16 | `src/ai_native_worker_main.cpp:712` | `unsigned int` -> `unsigned long` | False positive (guarded) | Guarded on line 711 by `image.width <= 4096 && image.height <= 4096`. |
| 17 | `src/ai_native_worker_main.cpp:716` | `unsigned int` -> `unsigned long` | False positive (guarded) | Guarded on line 711 (`4096 * 4096 * 4 = 67,108,864 << 2^32`). |
| 18 | `src/antenna_feed_audit.cpp:38` | `int` -> `size_type` | Benign (bounded) | Small fixed FDM mesh dimensions `nx = 3 * n + 1`, `ny = nx + metal`. |
| 19 | `src/antenna_feed_audit.cpp:46` | `int` -> `size_type` | Benign (bounded) | Small fixed FDM banded matrix `size * (nx + 1)`. |
| 20 | `src/command_predictor.cpp:136` | `unsigned int` -> `unsigned long` | Benign (bounded) | Fixed-point prior (`<= 1,000,000`) times small smoothing weight (default `2`). |
| 21 | `src/copper_density.cpp:373` | `int` -> `size_type` | Benign (bounded) | Bounded copper density raster `r.rows * r.columns`. |
| 22 | `src/em3d_radiation.cpp:236` | `double` -> `long double` | Benign (float widening) | Finite intensity times solid angle accumulated in `long double`. |
| 23 | `src/escape_site_density.cpp:124` | `int` -> `size_type` | False positive (guarded) | Guarded on line 120 by `cols * rows <= 1000000`. |
| 24 | `src/escape_site_density.cpp:125` | `int` -> `size_type` | False positive (guarded) | Guarded on line 120 by `cols * rows <= 1000000`. |
| 25 | `src/exact_raster.cpp:99` (`col 42`) | `unsigned int` -> `int64_t` | False positive (guarded) | Packed coordinate `x * p.pitch` validated in packed-range check before loop. |
| 26 | `src/exact_raster.cpp:99` (`col 55`) | `unsigned int` -> `int64_t` | False positive (guarded) | Packed coordinate `y * p.pitch` validated in packed-range check before loop. |

## Hosted mutation results (`53264940609`, job `164952153463`)

- Runner: GitHub-hosted `ubuntu-24.04` (image `20261129.29.1`), GCC `13.3.0`, Ninja.
- Reporter self-test before mutations: `13/13` passed (`0.784 s`).
- Unchanged controls: all 6 distinct Catch2 control cases passed before any mutation ran (`reference`, `avx2`, and `avx512` sections all present).
- Result: **Detected `9/9` faults (`100.0%`). Survived: `0`. Not tested: `0`. Unavailable processor paths: `none`.**

| ID | Source | Required CPU path | Status | Killing Catch2 test |
| ---: | --- | --- | --- | --- |
| 1 | `src/geometry.cpp` | `null` | detected | `point and segment distances` |
| 2 | `src/geometry.cpp` | `null` | detected | `segments_intersect agrees in all eight orders and rejects disjoint boxes` |
| 3 | `src/geometry.cpp` | `null` | detected | `polygon containment` |
| 4 | `src/verify.cpp` | `null` | detected | `routed copper keeps the routed margin from routed copper, the full margin from pads` |
| 5 | `src/verify.cpp` | `null` | detected | `routed copper keeps the routed margin from routed copper, the full margin from pads` |
| 6 | `src/verify.cpp` | `null` | detected | `verifier rejects touching copper even at zero clearance` |
| 7 | `src/exact_copper_simd.cpp` | `reference` | detected | `Via scans include the squared distance limit` |
| 8 | `src/exact_copper_simd_avx2.cpp` | `avx2` | detected | `Via scans include the squared distance limit` |
| 9 | `src/exact_copper_simd_avx512.cpp` | `avx512` | detected | `Via scans include the squared distance limit` |

This reconciles the earlier local runs (`ub-5`: `9/9`; `ub-3`: `8/8` with `avx512` unavailable; M1 Max: `7/7` with `avx2` and `avx512` unavailable) with the first complete hosted `main` run (`9/9`).

## Reporter and test hardening (Item 1099)

- `tests/mutation.py`:
  - Added `copy_build_tree(root, source)` verifying `CMakeLists.txt`, `cmake/build_commit.cmake`, `cmake/HyperRouteAiRuntime.cmake`, every `cmake/*.cmake` file, all required build directories, and all mutation sources before CMake configure.
  - Added `measure_report(source, build)` validating all unchanged controls and every unique mutation site before altering any source file, explicitly recording `tested`, `detected`, `missed`, `not_tested`, and `unavailable_paths`, refusing to pass if `tested == 0`, and keeping `measure()` backwards-compatible.
  - Added optional `--json-out` reporting that records `passed: false` (`tested: 0, detected: 0`) on setup/control failure while still raising non-zero.
  - Added `evaluate_hosted_mutation_job(job_conclusion, log_text)` ensuring a `skipped` job, failed setup, missing summary, or zero-tested run can never count as a detection or pass.
- `tests/python/test_mutation.py`: expanded to 19 tests covering build-copy verification and missing-file rejection, pre-mutation control/site checks, unavailable path reporting, zero-tested refusal, `--json-out`, hosted job skip/setup-failure rejection, and workflow optionality (verifying `quality.yml` jobs are not added to `ci.yml`).
- `tools/service_isolation.py` and `tests/python/test_service_isolation.py`: fixed CodeQL `py/insecure-protocol` by setting `context.minimum_version = ssl.TLSVersion.TLSv1_2` with a unit regression test.
- Machine-readable evidence in [results.json](results.json) is validated by `tests/python/test_item1099_hosted_quality.py`.
