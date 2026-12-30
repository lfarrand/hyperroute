#!/usr/bin/env bash
# Requires the approved local evidence and the initial campaign's verified inputs.
set -euo pipefail
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-mixed/env.sh
test -f "$R/mixed/authorization.json"
test ! -e "$R/mixed/selection.json"
bash "$M/bootstrap.sh"
python "$M/scope.py" enroll
python "$M/boards.py" 48
python "$M/graph.py"
python "$M/corpus.py"
python "$M/electrical.py"
for i in 1 0; do
  python "$M/fit.py" "$i"
done
bash "$M/controls.sh"
for i in 1 0; do
  python "$M/qualify.py" "$i"
done
python "$M/audit.py"
python "$M/report.py"
python "$M/check_packs.py"
