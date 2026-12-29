#!/usr/bin/env bash
# Execute once in a fresh, authorized v4 location after intake and owner review.
set -euo pipefail
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-v4/env.sh
test -f "$R/authorization.json"
for f in opening.json selection.json examples graphs gates guidance Qwen3-4B Qwen2.5-1.5B-Instruct; do
  test ! -e "$R/$f"
done
python -m device
python "$V/intake.py" enroll
cmake -S . -B "$R/build" -G Ninja -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG"
cmake --build "$R/build" -j3 --target kr_core kr_worker_io hyperroute
c++ -std=c++20 -ffp-contract=off -Wall -Wextra -Werror -O2 -Iinclude -Isrc "$V/check.cpp" \
  "$R/build/libkr_core.a" "$R/build/libkr_worker_io.a" -o "$R/check"
python "$V/prepare.py" graphs train valid
python "$V/prepare.py" examples train valid
python "$V/evidence.py"
python "$V/preflight.py"
python "$V/channels.py"
python "$V/check_development.py"
for i in 1 0; do
  python "$V/fit.py" "$i"
  HIP_VISIBLE_DEVICES="" ROCR_VISIBLE_DEVICES="" OMP_NUM_THREADS=6 python "$V/replay.py" "$i" cpu
done
for t in a b; do python "$V/network.py" "$t"; done
for i in 1 0; do python "$V/replay.py" "$i" valid; done
python "$V/replay.py" select
python "$V/freeze.py"
python "$V/prepare.py" graphs sealed
python "$V/prepare.py" examples sealed
python "$V/network.py" sealed
python "$V/qualify.py"
python "$V/packs.py"
python "$V/report_v4.py"
