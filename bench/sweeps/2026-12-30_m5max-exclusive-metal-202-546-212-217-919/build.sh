#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu
R="$(cd "$(dirname "$0")" && pwd)"
: "${B:?external build root}" "${CATCH:?Catch2 source}"
common=(-std=c++20 -O3 -ffp-contract=off -fobjc-arc -framework Metal -framework Foundation)
catch=(-I"$CATCH/src" -I"$B/main/_deps/catch2-build/generated-includes")
libs="$B/main/_deps/catch2-build/src"
base=(-I. -Isrc -Iinclude -I"$B/main/generated")
clang++ "${common[@]}" "$R/probe.mm" -o "$B/probe"
clang++ "${common[@]}" -DINJECT -dynamiclib "$R/probe.mm" -o "$B/qos.dylib"
clang++ "${common[@]}" "${base[@]}" "${catch[@]}" -DKR_FDTD_METAL "$R/fields.cpp" \
  "$B/main/libkr_core.a" "$B/main/libkr_worker_io.a" "$libs/libCatch2.a" -o "$B/546"
clang++ "${common[@]}" "${base[@]}" "$R/raster.cpp" "$B/main/libkr_core.a" "$B/main/libkr_worker_io.a" -o "$B/212"
clang++ "${common[@]}" "${base[@]}" "${catch[@]}" tests/test_exact_raster.cpp \
  tests/test_fdtd_accel.cpp tests/test_gpu_placer.cpp -DKR_FDTD_METAL \
  "$B/main/libkr_core.a" "$B/main/libkr_worker_io.a" "$libs/libCatch2Main.a" "$libs/libCatch2.a" -o "$B/tests"
cd "$B/item202"
fixture=tests/test_item202_metal_scoped_gpu.cpp
sed 's/auto r = sm::evaluate(batch, opt);/auto r = observed::timed(batch, opt);/' "$fixture" > "$B/observed.inc"
grep -q 'observed::timed' "$B/observed.inc"
scoped=(-I. -Iinclude -Itests -I"$B" -I"$B/b202/generated" -DKR_TEST_SCOPED_METAL
        src/gpu_scoped_metal_impl.mm src/gpu_scoped_metal.cpp src/input_sha256.cpp "$B/b202/libkr_core.a")
clang++ "${common[@]}" "$R/scoped.cpp" "${scoped[@]}" -o "$B/202"
clang++ "${common[@]}" "$fixture" "${scoped[@]}" -o "$B/test202"
cd "$B/item919"
mat=(-I. -Iinclude -I"$B/b919/generated" -DKR_FDTD_METAL src/fdtd_materials_metal.mm
     src/fdtd_materials.cpp src/keymap_presets.cpp src/input_sha256.cpp "$B/b919/libkr_core.a")
clang++ "${common[@]}" "${catch[@]}" -DMATERIAL "$R/fields.cpp" "${mat[@]}" \
    "$libs/libCatch2.a" -o "$B/919"
clang++ "${common[@]}" "${catch[@]}" tests/test_phase_cz_cx_fdtd_materials_keymaps.cpp \
    "${mat[@]}" "$libs/libCatch2Main.a" "$libs/libCatch2.a" -o "$B/test919"
