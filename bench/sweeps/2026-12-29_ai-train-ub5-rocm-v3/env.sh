# Source from the root of the 9f5214c32 worktree. Only code is reused.
umask 077
export R="$HOME/hr-ai-training/ub5-v3" P="$HOME/hr-ai-training/ub5"
export V="$PWD/bench/sweeps/2026-12-29_ai-train-ub5-rocm-v3"
export S="$PWD/bench/sweeps/2026-12-29_ai-train-ub5-rocm-7900xtx"
export TMPDIR="$R/tmp" HF_HOME="$R/hf" XDG_CACHE_HOME="$R/cache"
export ROCR_VISIBLE_DEVICES=GPU-e1669a0b308181e6 HIP_VISIBLE_DEVICES=0
unset PYTHONOPTIMIZE
export PYTHONDONTWRITEBYTECODE=1 PYTHONPATH="$V:$R/support:$S:$PWD/tools"
export HF_HUB_OFFLINE=1 OMP_NUM_THREADS=5 TOKENIZERS_PARALLELISM=false KR_ROUTER="$P/build/hyperroute"
source "$P/venv-rocm/bin/activate"
