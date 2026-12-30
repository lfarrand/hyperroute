# Item 810 Linux x86-64 runtime on ub-5

On 2026-12-30 two builds produced identical 23,319,955-byte ZIPs. Both SHA-256
digests were `78cbcf4ee9ebad316973c85021c50690d0e3f53d13bf18a8362b65b2d31114f0`.
The worker came from HyperRoute `2829a362f608ff4308aba81e9cd347aa33ee9af8`
and the installed lfarrand/llama.cpp SDK was `1.2.0-dev` at `379017bc`.

[verify.json](verify.json) records the ELF hashes, dependency graph, loader
mappings, model hashes and worker replies. All eight ELF files have exactly
`DT_RPATH=$ORIGIN`, no RUNPATH and no absolute dynamic paths. With an empty
`LD_LIBRARY_PATH`, every non-system dependency resolved beside the worker.
The archive stores each shared object as a regular file under its SONAME.

The fresh extraction passed the sandboxed self-test, reported CPU, Vulkan,
llama.cpp, mtmd and ONNX Runtime, and made zero network syscalls under
`strace -f -qq -e trace=network -e signal=none`. Device index 1 selects the
RX 7900 XTX on this host. The worker offloaded 37 of 37 layers and generated
`4` for `2 + 2 = ` with a one-digit grammar. The FP32 CPU ONNX run matched
all 15 reference logits exactly, starting with `5.296875`. This run checked
mtmd availability only.

## Reproduce from the repository root

The run used Ubuntu 26.04.1, Python 3.14.4, patchelf 0.18.0, GNU binutils
2.46 and strace 6.19. The host supplies glibc, GCC runtimes including
OpenMP, the Vulkan loader and the GPU driver. Keep the GGUF, ONNX graph and
reference vectors outside the runtime. Timing fields vary between runs.

```sh
set -e
out=/tmp/hr810-linux
mkdir -p "$out"
worker="$HOME/hr-build/lfarrand-llama-worker/hyperroute-ai-worker"
sdk="$HOME/ai-runtime-sdk/lfarrand-llama.cpp"
revision=$(git -C "$sdk-src" rev-parse HEAD)
gguf="$HOME/hr-ai-training/ub5-v6/gguf/Qwen3-4B/Q4_K_M.gguf"
guidance="$HOME/hr-ai-training/ub5-v5/guidance/a"
tool=tools/package_linux_ai_runtime.py
for name in first second; do
  python3 "$tool" --worker "$worker" --sdk "$sdk" --llama-commit "$revision" \
    --output "$out/$name.zip"
done
sha256sum "$out/first.zip" "$out/second.zip"
cmp "$out/first.zip" "$out/second.zip"
python3 "$tool" --verify-archive "$out/first.zip" --compare "$out/second.zip" \
  --sha256 78cbcf4ee9ebad316973c85021c50690d0e3f53d13bf18a8362b65b2d31114f0 \
  --vulkan-index 1 --expect-device "RX 7900 XTX" --gguf "$gguf" \
  --onnx "$guidance/hyperroute_tier2_routability_v5.onnx" \
  --vectors "$guidance/vectors.json" > "$out/verify.json"

export HR810_LIVE=1 COVERAGE_FILE="$out/.coverage" PYTHONDONTWRITEBYTECODE=1
python3 -m unittest tests/python/test_package_linux_ai_runtime.py
python3 -m coverage run --include="$tool" -m unittest tests/python/test_package_linux_ai_runtime.py
python3 -m coverage report -m --fail-under=95 "$tool"
python3 tools/check_version.py --sources
python3 tools/check_local_paths.py
git diff --check
```

All 13 tests passed with 211 of 212 executable packager lines covered.
Without `HR810_LIVE=1`, the hardware test skips and the ELF tests use
small shared libraries built with `cc`.

## Steward integration

Use the `runtime` object in `ai_runtime_manifest.json` for the shared
packager's loader manifest. Preserve the worker's executable mode and
keep all seven libraries adjacent. Pin the ZIP digest independently before
verification because the verifier executes the extracted worker. Route
model licensing, notices, signing and release approval through the existing
release process. This standalone verification does not grant release approval.
