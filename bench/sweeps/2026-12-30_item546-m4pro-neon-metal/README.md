# Item 546. NEON and Metal field updates on Apple M4 Pro

30 December 2026, base `2829a362f608ff4308aba81e9cd347aa33ee9af8`.
All 48 [M4 Pro profiles](results.json) match the first 16 columns of the
[M5 Max record](../2026-12-29_item546-m5max-neon-metal/results.json).
Each Mac used its own one-worker scalar reference. The M5 Max record contains
error norms, so the cross-device check compares those norms and storage counts.
The byte comparisons below cover the M4 Pro only.

| Backend | Peak field error, M4 Pro | Peak field error, M5 Max | Peak complex S11 error, M4 Pro | Peak complex S11 error, M5 Max |
|---|---:|---:|---:|---:|
| Scalar CPU | 0 | 0 | 0 | 0 |
| Arm64 NEON | 0 | 0 | 8.290355155370796e-16 | 8.290355155370796e-16 |
| Metal software binary64 | 0 | 0 | 8.290355155370796e-16 | 8.290355155370796e-16 |

- Each backend ran combined and separate absorber passes with compact and
  expanded coefficients. The 9 × 5 × 9 coupon, 25 × 13 × 9 dense region and
  129 × 65 × 9 grid ran 16 steps with absorber depths (2, 1, 2). All six
  final field components matched at every node. Probe traces, energy and stop
  conditions agreed. NEON processed 2,070,384 pairs per large-grid run.
- The 25 × 2 × 2 line ran 800 steps with a 50 Ω reference and 100 Ω load.
  The maximum of |S11 − S11_ref| across valid bins at 64, 80 and 96 GHz
  occurred at 64 GHz. NEON and Metal gave identical complex values. Their
  compensated transforms differed from scalar by at most 3.388132e-21 W
  in incident or accepted power. No physical verdict changed.
- Metal used 64-bit integer arithmetic in groups of 64 lanes. The GPU test
  matched all 1,048,576 input pairs for addition, multiplication and division
  by positive spacing, comparing NaNs by class. The largest shared allocation
  was 6,320,472 bytes against a 14,302,248,960-byte device limit. Both host
  and device peaks include this allocation. Tests refused caps one byte below
  the measured peaks and a mismatched device name.

## Repeatability

**5/5 consecutive runs** produced identical 45,386,496-byte streams with SHA-256
`60a70a47a816dc9a8c586877aa4a5a5ac7b5f15aae41a0a48369122551f3547b`.
Each stream follows record order, with six little-endian binary64 values per
final node or one real/imaginary pair per S11 bin. The capture adds writes
to a test translation unit compiled from stdin and links the same Release
library. All five sets of profiles agreed with the unmodified test executable.
The separate profile digests cover compact JSON of `rows` without whitespace
or a trailing newline. A null metric does not apply to that workload.

## Reproduce

Run from the repository root with Apple Clang 21, CMake 4.5.2, Ninja and
CMake's fetched Catch2 3.7.1. The Mac mini ran macOS 27.3.1 (26C91) on AC
power with power mode 0. It was in use, including concurrent compilation.
We discarded all diagnostic times. No exclusive timing, 29-board routing or
DRC sweep ran. Item 546 remains in progress pending workload timing. Scalar stays the default.

The Release executable passed **78 FDTD cases (6,940 assertions)** including
the long Metal transform and both record cases. The additional filter passed
54 cases including field mesh, golden sessions and the CPU RF coupon.
The five hardware-specific HIP and Vulkan cases were excluded.

```sh
set -e
pmset -g batt
pmset -g | grep powermode
B=/tmp/hr546-m4pro-build
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_GUI=OFF \
  -DKR_WERROR=ON -DKR_FDTD_METAL=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_CXX_FLAGS="-Wall -Wextra -Werror"
cmake --build "$B" --target kr_tests --parallel 10
T="$B/tests/kr_tests"
caffeinate -dims "$T" '[fdtd_accel],[fdtd_cpu],[fdtd_port]' > "$B/core.log"
caffeinate -dims "$T" '[fdtd_checkpoint],[fdtd_extract],[fdtd_matching],[fdtd_multiport_tdr],[fdtd_radiation],[fdtd_uncertainty]' > "$B/related.log"
caffeinate -dims "$T" '[fdtd_metal],[fdtd_metal_long]' > "$B/hardware.log"
caffeinate -dims "$T" '[fdtd_record_cpu],[fdtd_record_metal]' > "$B/record.log"
caffeinate -dims "$T" '[field_mesh],[golden],[rf_record],[em3d_radiation],*NEON*,Metal can run*,Pro routing respects discrete budgets*' > "$B/additional.log"
tail -n 3 "$B"/{core,related,hardware,record,additional}.log
```

For the five binary captures, continue in the same shell.

```sh
C="$B/_deps"
awk '
  /emit\(n, r.steps/ {print "std::fwrite(run->fields.data(), 48, run->fields.size(), stderr);"}
  /emit\(m.x.size/ {print "for (const auto& b : run->bins) std::fwrite(&b.s11.value(), 16, 1, stderr);"}
  {print}
' tests/test_fdtd_accel.cpp |
  clang++ -O3 -DNDEBUG -std=c++20 -ffp-contract=off -DKR_FDTD_METAL=1 \
    -Iinclude -I"$C/catch2-src/src" -I"$C/catch2-build/generated-includes" \
    -x c++ -c - -o "$B/capture.o"
clang++ "$B/capture.o" "$B/libkr_core.a" "$C/catch2-build/src/libCatch2Main.a" \
  "$C/catch2-build/src/libCatch2.a" -framework Metal -framework Foundation -o "$B/capture"
for i in 1 2 3 4 5
do
  caffeinate -dims "$B/capture" '[fdtd_record_cpu],[fdtd_record_metal]' \
    > "$B/capture-$i.log" 2> "$B/output-$i.bin"
  tail -3 "$B/capture-$i.log"
  shasum -a 256 "$B/output-$i.bin"
done
wc -c "$B"/output-*.bin
python3 -m unittest tests/python/test_item546_m4pro_record.py
```
