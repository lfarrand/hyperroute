set -eu
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-v4/env.sh
mkdir -p "$R"/{tmp,manifests,support,circuits,logs}
for name in neon codex; do
  cp "docs/research/ai-training-sources-round2-$name-2026-12-29/new_sources_manifest.json" "$R/manifests/$name.json"
done
for f in boards corpus scope graph; do
  cat "bench/sweeps/2026-12-29_ai-train-ub5-rocm-mixed/$f.py" > "$R/support/$f.py"
done
mv "$R/support/corpus.py" "$R/support/mixed_corpus.py"
