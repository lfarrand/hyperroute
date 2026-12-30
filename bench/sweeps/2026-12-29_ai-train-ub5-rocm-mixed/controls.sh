#!/usr/bin/env bash
set -euo pipefail
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-mixed/env.sh
for i in 1 0; do
  python "$M/fit.py" "$i" --human > "$R/logs/human-fit$i" 2>&1
  ROCR_VISIBLE_DEVICES="" HIP_VISIBLE_DEVICES="" python "$M/replay.py" "$i" cpu > "$R/logs/mixed-cpu$i" 2>&1 &
  cpu=$!
  python "$M/replay.py" "$i" valid > "$R/logs/mixed-valid$i" 2>&1
  wait "$cpu"
done
python "$M/replay.py" select
