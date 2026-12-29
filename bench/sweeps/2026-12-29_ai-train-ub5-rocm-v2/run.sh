#!/usr/bin/env bash
# Run once in an authorized fresh campaign. Existing results are checked separately.
set -euo pipefail
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-v2/env.sh
test -f "$R/v2/authorization.json"
test ! -e "$R/v2/selection.json"
test ! -e "$R/v2/opening.json"
test ! -e "$R/v2/gates"
test ! -e "$R/v2/routes"
mkdir -p "$R/circuits" "$R/mixed/ledger-tools"
for f in circuit_memory local_circuit_llm local_certification local_circuit_eval; do
  git show "733d7e1e84f173bedfc74d3fd2c291aaf9109839:tools/$f.py" > "$R/mixed/ledger-tools/$f.py"
done
python "$S/device.py"
python "$V/intake.py" trees
python "$V/intake.py" audit
python "$V/intake.py" enroll
python "$V/prepare.py" train valid
for i in 1 0; do
  python "$V/fit_v2.py" "$i"
  HIP_VISIBLE_DEVICES="" ROCR_VISIBLE_DEVICES="" python "$V/replay_v2.py" "$i" cpu
done
for t in a b; do python "$V/graph_v2.py" "$t"; done
for i in 1 0; do python "$V/replay_v2.py" "$i" valid; done
python "$V/replay_v2.py" select
python "$V/freeze.py"
python "$V/prepare.py" sealed
python "$V/graph_v2.py" sealed
for i in 1 0; do python "$V/qualify_v2.py" "$i"; done
python "$V/audit_v2.py"
python "$V/packs_v2.py" publish
