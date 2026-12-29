# Source from the campaign worktree root.
export R="$HOME/hr-ai-training/ub5"
export S=bench/sweeps/2026-12-29_ai-train-ub5-rocm-7900xtx
export TMPDIR="$R/tmp" UV_CACHE_DIR="$R/cache" HF_HOME="$R/hf" XDG_CACHE_HOME="$R/cache"
export ROCR_VISIBLE_DEVICES=GPU-e1669a0b308181e6 HIP_VISIBLE_DEVICES=0
unset PYTHONOPTIMIZE
export PYTHONDONTWRITEBYTECODE=1 PYTHONPATH="$R/bx:$PWD/tools"
export HF_HUB_OFFLINE=1 OMP_NUM_THREADS=6 TOKENIZERS_PARALLELISM=false
export KR_ROUTER="$R/build/hyperroute"
source "$R/venv-rocm/bin/activate"
