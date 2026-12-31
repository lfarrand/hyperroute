# M4 Pro development screen and Item 968, 31 December 2026

A cached Inkling-2-Mini model ran the same synthetic pin question 24 times.
The first eight greedy token IDs matched in every trial. This checks one
prompt on this model only. It establishes neither correctness nor parity on
Lite, Fast, Pro or MoE. No project, sealed panel or user pack was used.

## Metal observations

The model was resident. Cold means an empty KV cache. Cached means the
120-token board prefix was decoded and synchronized before starting the
10-token question. Both paths used the identical sequence of token IDs.
TTFT includes batch assembly, synchronized decode and the first greedy sample.
It excludes tokenization, model load, context creation and cache clearing.
Prefill divides 130 tokens by cold decode time before sampling. KV MiB sums
the two Metal KV buffers (8 and 40 layers) reported by llama.cpp. It excludes
weights, compute buffers and other allocations.

Each entry gives the median, [minimum..maximum] and spread (range divided by
median) across three interleaved rounds after a discarded full warm-up.
The arm order rotated each round and the cache order alternated.

| KV | Microbatch | KV MiB | Prefill tokens/s | Cold TTFT ms | Cached TTFT ms |
|---|---:|---:|---|---|---|
| F16 | 1 | 192 | 17.77 [17.59..17.94] 1.96% | 7316.06 [7246.09..7389.50] 1.96% | 568.84 [561.18..581.23] 3.52% |
| F16 | 512 | 192 | 201.51 [195.59..202.81] 3.58% | 645.34 [641.12..664.86] 3.68% | 182.16 [171.65..183.97] 6.76% |
| Q8_0 | 512 | 102 | 200.29 [197.08..202.31] 2.61% | 649.19 [642.70..659.84] 2.64% | 187.95 [177.30..197.78] 10.90% |
| Q4_0 | 512 | 54 | 198.23 [194.79..198.87] 2.06% | 655.91 [653.77..667.60] 2.11% | 184.84 [183.33..184.84] 0.82% |

The microbatch and prefix differences warrant a four-tier run. The timing
differences among cache formats at 512 are **not resolved**. Their ranges
overlap. This screen makes no router, PC, cross-machine or release claim.
[Raw observations](results.json) include nanoseconds, token IDs, hashes and
both environment checks.

## Inventory and reproduction

- Mac mini Mac16,11, Apple M4 Pro, 24 GiB, 12 active cores (8 Performance,
  4 Efficiency), macOS 27.3.1. Exclusive slot per both checks, AC automatic
  mode 0, sleep guarded, nominal thermals, no competing jobs reported.
  Wall and steady clocks differed by 0.000335 s. Interactive QoS, 8 threads,
  49/49 layers offloaded, flash attention, context 1024, batch 512.
- System Python 3.15.2 had no MLX. The oMLX environments had MLX 0.32.5.
  KiCad bundled Python 3.9.13, pcbnew and kicad-cli both 10.0.9.
- No llama CLI tools on PATH. Built llama-bench, llama-imatrix and
  llama-quantize locally from llama.cpp 333ab2e26dcde7a169f85dade54aa1de3845265d
  (1.2.0-dev, AppleClang 21.0.0.21000503). No llama-cli target in this
  configuration. [The probe](screen.cpp) links the same Metal library directly
  so it can synchronize each decode and inspect token identity without a server.
- The local Hugging Face cache held Inkling-2-Mini-UD-IQ3_XXS.gguf
  (11,663,310,784 bytes). No HyperRoute tier GGUF was found in the checked
  locations. Use a local development model only.

From the repository root set LL to that llama.cpp checkout, BUILD to a new
external build directory, K to KiCad.app's Contents directory and MODEL to
the approved development GGUF. For an M5 Max run use 18 threads and repeat
the guarded block separately per tier with fresh output names. Check the
environment before proceeding and discard disturbed blocks as in AGENTS.md.

```sh
set -eu
sweep=bench/sweeps/2026-12-31_m4pro-ai-responsiveness-and-item968
cmake -G Ninja -S "$LL" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release \
  -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_EXAMPLES=OFF -DLLAMA_OPENSSL=OFF \
  -DLLAMA_BUILD_UI=OFF -DLLAMA_BUILD_SERVER=OFF -DGGML_METAL=ON
cmake --build "$BUILD" --parallel 7 --target llama-bench llama-imatrix llama-quantize
bin="$BUILD/bin"
clang++ -O3 -std=c++17 -I"$LL/include" -I"$LL/ggml/include" "$sweep/screen.cpp" \
  -L"$bin" -Wl,-rpath,"$bin" -lllama -lggml -lggml-base -o "$BUILD/screen"
export PATH="$K/MacOS:$PATH"
py="$K/Frameworks/Python.framework/Versions/Current/bin/python3"
shasum -a 256 "$MODEL"
"$py" tools/bench.py --check-env --json "$BUILD/before.json"
caffeinate -dims "$BUILD/screen" "$MODEL" "${THREADS:-8}" \
  >"$BUILD/trials.txt" 2>"$BUILD/metal.log"
"$py" tools/bench.py --check-env --json "$BUILD/after.json"
grep -E 'offloaded|KV buffer size|clock drift' "$BUILD/metal.log"
```

Each row gives round, cache type, microbatch, cached flag, prefix and suffix
lengths, prefill ns, TTFT ns and sampled token IDs. Verify full offload, cache
types and memory in the log for each run.

## Separate quantization smoke test

The local tiny llama.cpp test fixture was converted to BF16. With synthetic
training text and a synthetic exclusion list, both real tool invocations
loaded 35 importance entries from six chunks. The fixture's unusual dimensions
forced fallback quantization on 5/48 tensors for Q8_0 and 36/48 for Q6_K.
These runs only exercise the wrapper. Neither export has dev scores or a
nomination. The hashes in results.json identify the temporary builds.
