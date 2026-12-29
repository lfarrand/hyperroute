#!/usr/bin/env bash
# Run in a fresh campaign location on ub-5. Do not overwrite any prior experiment.
set -euo pipefail
R="$HOME/hr-ai-training/ub5"
S=bench/sweeps/2026-12-29_ai-train-ub5-rocm-7900xtx
test ! -e "$R"
mkdir -p "$R"/{tmp,models,cache,bx,src,logs}
export UV_CACHE_DIR="$R/cache" TMPDIR="$R/tmp" UV_HTTP_TIMEOUT=600
uv venv --python 3.13 "$R/venv-rocm"
source "$S/env.sh"
research=fafabc734eb831b8686176a282d3b322b38969aa
trace=a3592a647be472e419d14c87098adc273a62aba3
pairs=4218cadad5aea18289a727bab2bbffd0738fad79
gate=f4d2347029c3986aa35d7045a5dbbec8c783987a
docs=docs/research/ai-training-circuits-2026-12-29
git show "$research:$docs/training_sources_manifest.json" > "$R/sources.json"
git show "$research:$docs/NOTES.md" > "$R/NOTES.md"
git show "$pairs:tools/ai_dpo_synthetic.py" > "$R/bx/ai_dpo_synthetic.py"
git show "$gate:tools/ai_model_qualify.py" > "$R/bx/ai_model_qualify.py"
git show "$trace:tools/ai_route_trace.py" > "$R/bx/ai_route_trace.py"
git archive "$trace" CMakeLists.txt cmake include src docs/troubleshooting tools | tar -x -C "$R/src"
cmake -S "$R/src" -B "$R/build" -G Ninja -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG"
cmake --build "$R/build" -j6 --target hyperroute
wheel=torch-2.12.1+rocm7.1-cp313-cp313-manylinux_2_28_x86_64.whl
curl -fsSL --retry 5 "https://download-r2.pytorch.org/whl/rocm7.1/${wheel/+/%2B}" -o "$R/$wheel"
echo "0f13bcc0f49f0803cad1afcb7ad93097d53b3059b13a9c2985503511a173e8df  $R/$wheel" | sha256sum -c -
uv pip install --system-certs "$R/$wheel" \
  'https://download-r2.pytorch.org/whl/triton_rocm-3.7.1-cp313-cp313-linux_x86_64.whl#sha256=10f87eb1fc3fe4bbad89697c19a4e0cb8dff91e2610bd3c76a9f1fd18850d3f1' \
  transformers==4.57.6 peft==0.18.1 datasets==5.0.1 accelerate==1.16.0 \
  onnx==1.24.0 onnxruntime==1.32.0 numpy==2.6.0 scipy==1.18.1
python "$S/stage.py"
python "$S/bases.py"
