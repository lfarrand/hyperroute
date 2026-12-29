set -eu
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-v3/env.sh
mkdir -p "$R"/{tmp,manifests,support,circuits,logs}
for src in neon:32d9be5a5bd5311b76ee71b4ee26a79076cd3fb4 codex:bba622607c975fdfc9d43417aeee773b005a2f0a; do
  name=${src%:*}
  git show "${src#*:}:docs/research/ai-training-sources-round2-$name-2026-12-29/new_sources_manifest.json" > "$R/manifests/$name.json"
done
for f in boards corpus scope graph; do
  git show "d3720f52ab9c2061ed53f5634ba2131221173c67:bench/sweeps/2026-12-29_ai-train-ub5-rocm-mixed/$f.py" > "$R/support/$f.py"
done
mv "$R/support/corpus.py" "$R/support/mixed_corpus.py"
