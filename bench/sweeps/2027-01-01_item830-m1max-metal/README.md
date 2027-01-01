# Item 830. Apple M1 Max, 1 January 2027

The opt-in Metal paths passed the M1 Max parity checks. The default router
produced the same session bytes on all 29 boards. The M4 Pro and M5 Max
still need live parity checks and exclusive timing runs. Keep the experiment
opt-in until the M5 Max gate in the plan passes.

Base `13ccc4dfb756507ea5ead2422ae0d3c07f9b932f`, plus the item 830 changes
in this commit. Apple Clang 21.0.0, arm64 Release, C++20, `-O3 -DNDEBUG
-ffp-contract=off`, ordinary pages. No CLI or routing default changed.

## Live checks

The M1 Max reported Apple7, Metal 4 and residency sets on macOS 27.3.1.
It supports software Metal ray queries. Hardware ray tracing starts at
Apple9. The default M1 path refits the CPU tree. A separate test also used
Metal's emulated ray queries to exercise the in-place refit API.

| Check | M1 Max result |
|---|---|
| Class A | 25,595 candidates, 5,488 directed edges, zero differences |
| GPU dispatch and ICB | Zero cell or edge differences, including empty, inactive, 4,096 and 4,097 active entries |
| Class B | Five snapshots of 5,120 boxes, zero missed and zero extra box pairs |
| CPU exact clearance | 428 capsule contacts across five edits, zero missed in the CPU and Metal refits, equal to fresh builds after exact filtering |
| Determinism | Each timeline repeated the same SHA-256 five times and across four concurrent submissions |
| SIMD-group projection | Maximum absolute error 0.000265489 against FP64, tolerance 0.01 |
| Capability fallback | Live Apple7 fenced and Metal 4 submissions. Apple8 to Apple10 selection tested with synthetic capabilities |

The Class B test uses `gpu::scoped::exact_pairs`, which uses 128-bit products
for these coordinates on Apple Clang. It compares each broad phase to the
exhaustive box list and checks that list contains every exact contact.
The refit-only test skips the second tree. The projection test uses the
16 by 16 dense layer directly. The batch test feeds it the first 256
occupancy bits. The test covers one scoring layer. It does not load a trained model.

The SHA-256 of ordered edges, cell counts and scores was
`3bfb52a8585d0b1f64c4c59cd88e144102bfab5c6cd0a1bd03ee4b06c5d01cba`
on both timelines. The standalone projection repeated
`7e2a6d16238ccf727240f7d7136e589e964bcdfea7bc445f919b30c5e9601ac6`.
The M1 Max selected SIMD-group matrices. A separate compatibility check
compiled and ran the cooperative tensor shader on this Metal 4 runtime.
Only an Apple10 run can qualify the M5 accelerator.

## Exclusive synthetic timing screen

Each arm handled 32 waves of 8,193 candidates on 4,096 boxes. The timer
covers submission through the return of all CPU-visible results, including
buffer setup and readback. All arms used the same ICB, dense layer and
weights. A submitted each wave separately with fences and events. F used
one fenced batch. B used a single Metal 4 batch with a reusable command
allocator and queue. The first comparison changes batch size and queue
setup as well as the timeline. The second holds the batch size fixed.

| Comparison | Arm | Minimum ms | Median ms | Maximum ms | Range ms | Spread |
|---|---|---:|---:|---:|---|---:|
| Per wave vs batch | A | 483.960 | 509.923 | 511.973 | [483.960..511.973] | 5.49% |
| Per wave vs batch | B | 5.693 | 6.398 | 7.603 | [5.693..7.603] | 29.85% |
| Equal batches | F | 23.589 | 24.605 | 25.398 | [23.589..25.398] | 7.35% |
| Equal batches | B | 5.485 | 6.584 | 7.586 | [5.485..7.586] | 31.90% |

These short runs have high relative spread. The ranges are separate in
both screens. They say nothing about whole-board routing time or M5 speed.
All 20 measured batches matched the CPU exactly with binary-fraction
weights and produced SHA-256
`1e69f4a7a3c82ff6a8b5b83656a26bab20e76c315b3d73eed0298b3db6c651cc`.

The [per-wave comparison](screen-A.json) and [equal-batch comparison](screen-F.json)
include the raw nanoseconds, environment checks and clock drift. Each block
discarded a warm-up pair and alternated arm order for five pairs. Each
process also warmed up its own pipeline. One host submission thread ran at
`QOS_CLASS_USER_INTERACTIVE`. The Mac had AC power, automatic power mode,
nominal thermal state, eight performance cores and two efficiency cores.
The harness used the timing guard and process checks from `tools/ab_bench.py`
and ran `tools/bench.py --check-env` before and after each block.

To repeat from the repository root, set `BUILD` to the Release build directory.

```sh
D=bench/sweeps/2027-01-01_item830-m1max-metal
export PATH=/Applications/KiCad/KiCad.app/Contents/MacOS:$PATH
KPY=/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3
clang++ -O3 -DNDEBUG -Wall -Wextra -Werror -ffp-contract=off -std=c++20 -Iinclude \
  "$D/screen.cpp" "$BUILD/libkr_core.a" "$BUILD/libkr_worker_io.a" \
  -framework Foundation -framework Metal -o "$BUILD/screen"
for arm in A F; do
  caffeinate -dims "$KPY" "$D/run_screen.py" "$BUILD/screen" "$arm" > "$BUILD/screen-$arm.json"
done
```

## Default routing and tests

The [29-board replay](sessions.json) used the saved KiCad 10.0.9 DSNs and
project rule arguments from the [M1 Max repeat](../2026-12-30_item283-m1max-29board-repeat/README.md).
Each input passed its saved hash and host version checks. With eight threads
on an in-use Mac, all 29 full session SHA-256 hashes and all 5,007,410,822
expansions matched the [31 December reference](../2026-12-31_studypc-exclusive-m2-slot4-29boards-and-tail/baseline_29boards.json).
The CLI binary hash stayed unchanged through the final rebuild. These
replays support no timing claim.

KiCad 10.0.9 re-imported all 29 sessions. We ran DRC on the stripped,
newly routed and previously routed boards with both error and warning
severities. On all 29 boards, the reported physical findings matched the
previously routed board, including multiplicity. Against stripped inputs,
23 verdicts were clean. Six remain unknown because the input reports hit
the limit of 499 unconnected items. These were `kit-dev-coldfire-xilinx_5213`,
`video`, `glasgow_revC`, `haasoscope_pro_max_test`, `orangecrab_ext_pll`
and `ulx3s`. Glasgow and ULX3S also hit the 199 library warning limit.
ColdFire showed one dangling via and five off-centre track warnings.
Video showed two off-centre track warnings. All eight were present on
the prior routed boards. The record retains the six unknown verdicts.

KiCad's bundled Python 3.9 needed postponed evaluation of annotations to
import `tools/drc_physical_compare.py`. The local runner enabled that
compiler flag in memory. The comparison code and thresholds are unchanged.

Apple Clang built the Release CLI and GUI with warnings as errors. The
focused Catch2 executable linked the golden, Apple CQ, scoped Metal, wave
table and Metal explanation tests. Release and ASan/UBSan each passed
42 cases and 51,150 assertions. The item 830 cases also passed Metal API
validation. The CQ tests passed with network access denied. GCC 16.2
compiled the portable implementation and CQ tests with warnings as errors.
The portable Clang sanitizer run passed 12 cases.

LLVM coverage on added executable production lines was 379/393 (96.4%)
on the Apple path and 398/411 (96.8%) with the portable run included.
The combined count includes 303/316 Objective-C++ and 95/95 portable C++
lines. It excludes shader strings. Device absence and driver failure paths
account for the uncovered lines.
