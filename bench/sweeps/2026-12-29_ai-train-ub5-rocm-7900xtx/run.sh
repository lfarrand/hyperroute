#!/usr/bin/env bash
set -euo pipefail
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-7900xtx/env.sh
test ! -e "$R/selection.json"
python "$S/device.py"
python "$S/circuits.py"
python "$S/routes.py" 120
python "$S/guidance.py"
for i in 0 1; do
  python "$S/advisor.py" "$i" fit
  python "$S/advisor.py" "$i" cuda
  HIP_VISIBLE_DEVICES="" ROCR_VISIBLE_DEVICES="" python "$S/advisor.py" "$i" cpu
done
python "$S/select_adapter.py"
for i in 1 0; do
  python "$S/advisor.py" "$i" seal
done
python "$S/package.py"
python "$S/verify.py"
