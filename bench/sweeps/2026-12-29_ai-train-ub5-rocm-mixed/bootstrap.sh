#!/usr/bin/env bash
set -euo pipefail
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-mixed/env.sh
mkdir -p "$R/mixed/ledger-tools" "$R/sources"
git show edf8f7e9ab1a8eb560bf2349111d30d31514acca:bench/sweeps/2026-12-29_ai-train-m5max-mlx-lora/train_m5max_mlx.py > "$R/mixed/upstream.py"
for f in circuit_memory local_circuit_llm local_certification local_circuit_eval; do
  git show "733d7e1e84f173bedfc74d3fd2c291aaf9109839:tools/$f.py" > "$R/mixed/ledger-tools/$f.py"
done
python "$M/scope.py" stage
