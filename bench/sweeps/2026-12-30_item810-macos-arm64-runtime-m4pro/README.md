# Item 810 · macOS arm64 standalone worker

On 2026-12-30 the Mac mini (Apple M4 Pro, macOS 27.3.1) produced two
byte-identical 49,887,240-byte ZIPs. Both had SHA-256
`74e275da6f4d253d51db1d703b264af7e02be2491889acc87edbf18c04234f24`.
This checks repeat packaging of the same inputs. It makes no claim about
rebuilding those inputs or about speed.

The worker came from HyperRoute `2829a362f608ff4308aba81e9cd347aa33ee9af8`
(input SHA-256 `79e5674c895d8e87c4262654a39de175c6fc62885461c05cb315e67b3838aa53`).
The SDK was lfarrand/llama.cpp `379017bc3909573e259db5376c52aac66bc9072b`
(`1.2.0-dev`) with mtmd, alongside ONNX Runtime 1.22.0.

## Reproduce on the Mac mini

Run from the checkout with Python 3.15.3 and the Apple command line tools.
The SDK's source checkout is beside the installed SDK with the suffix
`-src`. Use `--source` for a different location.

```sh
set -e
d=/tmp/hr810-macos
mkdir -p "$d"
t=tools/package_macos_ai_runtime.py
for i in a b; do
  python3 "$t" --worker "$HOME/hr-build/lfarrand-llama-worker/hyperroute-ai-worker" \
    --sdk "$HOME/ai-runtime-sdk/lfarrand-llama.cpp" --output "$d/$i.zip" > "$d/$i.sha"
done
cmp "$d/a.zip" "$d/b.zip"
shasum -a 256 "$d/a.zip" "$d/b.zip"
DYLD_LIBRARY_PATH="" DYLD_FALLBACK_LIBRARY_PATH="" python3 "$t" \
  --verify-archive "$d/a.zip" --expected-sha256 "$(cat "$d/a.sha")" \
  --compare-archive "$d/b.zip" --gguf "$HOME/hr-blitz/item-755-tools/tiny.gguf" > "$d/verify.json"
python3 "$t" --verify-archive "$d/b.zip" --expected-sha256 "$(cat "$d/b.sha")" > "$d/second.json"
python3 -m unittest tests/python/test_package_macos_ai_runtime.py
export COVERAGE_FILE="$d/.coverage"
python3 -m coverage run -m unittest tests/python/test_package_macos_ai_runtime.py
python3 -m coverage report -m --precision=2 --fail-under=95 tools/package_macos_ai_runtime.py
```

## What passed

- [verify.json](verify.json) records the extracted worker and eight dylibs,
  their hashes, install IDs, run paths and `otool -L` dependencies. Every
  non-system load and dylib ID uses `@loader_path/<basename>`. Each file
  has just one run path, `@loader_path`. All nine passed strict signature
  verification after ad-hoc signing and again after extraction.
- The SDK and ONNX binaries included source paths in diagnostic strings.
  The packager masks their directory bytes in staged `__TEXT,__cstring`
  source filenames without changing offsets. The raw ZIP contained zero
  user-home, local package-manager or mounted-volume prefixes.
- Each worker ran in its own new directory with an empty environment.
  Both reported an enforced sandbox, no fixture, a passing runtime self-test,
  llama.cpp, mtmd, ONNX Runtime and both Metal and CPU. The single-input sum
  returned `3.125`. Named inputs supplied in reverse order returned `[3, -4]`
  for subtraction. The first worker loaded the external GGUF on Metal and
  generated `{"ok":true}` in 11 tokens under a grammar constraint.
- All 12 tests ran and passed. Line coverage was 230/231 (99.57%).

## Steward integration

Keep the standalone audit manifest separate from CMake's runtime descriptor.
The tool reuses Item 316's sorted, fixed-time ZIP writer. Repacking the same
members with the helper from `274604cdd` gave identical bytes. Wire the macOS
step after building the worker and staging its dependencies. Supply a trusted
digest from the build or authenticated release metadata before execution.
Ad-hoc signatures alone do not identify a publisher. Keep the release signing,
licence notices and provenance checks in the release pipeline. The ZIP contains
no model, SDK tools or test data.
