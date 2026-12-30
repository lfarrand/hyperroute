# Item 778 · Linux RX 7900 XTX live qualification

**Release blocked.** Item 776 returned **FAIL** at the trusted policy
check. All weights remain inactive and `release_approved` is false.
[The dossier](dossier.md) gives per-gate outcomes and the full timing
tables. [The JSON dossier](dossier.json) is the exact tool output.
[The observations](results.json) include input digests, the runtime
manifest, both 766 reports, worker responses, the 770 measurements and
prior Item 634 decisions. The Markdown supplement follows the generated
report and is outside its self-digest.

## Provenance and isolation

- Built commit `9f973897bb179a88c2e0389202e3bd3c1dbe6504` in an isolated worktree using
  CMake Release with `KR_AI_RUNTIME_AUTO_DETECT=ON`. The SDK prefix
  combined the existing llama.cpp Vulkan and CPU libraries, mtmd built
  from the matching checkout without video, and ONNX Runtime 1.32.0
  with matching C headers. No source edits were made to the worker.
  The Release worker passed the native and golden run of
  `kr_tests "[native-worker],[golden]"` with 3,121 assertions in 37 cases.
  The external test build used precompiled headers for the core and test
  targets and disabled optimisation for those targets and Catch2.
- The native probe found Vulkan and CPU with all three compile flags
  enabled. The log identified RADV NAVI31 on PCI 0000:06:00.0 and 37/37
  GPU layers for Vulkan, 0/37 for CPU. CPU inference uses the worker's
  fixed single thread. The external drivers use four threads. Builds
  used at most four jobs with a temperature-dependent CPU quota.
  The host was shared, including a concurrent test build. The k10temp
  monitor sampled every three seconds. Its observed peak was 92.375 °C.
- Compared the archived v6 Item 763 results at
  `6bec4bec1dc26b635b51b3a0ffb7086708ec63d9` with the local Item 634 report
  for every model and arm. Rehashed all three plain Fast GGUFs, the
  research pack and its embedded Q8_0 model. No training, activation,
  signing, or access to retired splits occurred.
- Item 766 ran with `--unshare` for CPU and Vulkan. The separate worker
  runs used the same tool's native protocol, board and gate functions.
  Separate parser calls rejected the real pack after the 12-byte header,
  before either parser needed a key. The archived aggregate fails the
  Item 776 schema check and the live matrices lack release bindings.
  The 8k report occupied the Vulkan input slot, alongside all three
  context reports. No policy or release inventory was fabricated.
  Each cold/cached ratio is one observation, including first-use costs.
  The v5 GNN ran separately on its stored verification vector using
  ONNX Runtime CPU. No input reshaping or replacement model was used.

## Reproducing the development screen

Run `ai_moe_kv_bench.py` in live driver mode at capacities 2,048, 8,192
and 16,384. Use the verified v6 Fast 4B Q8_0 model, a single sequence,
512-token batches, greedy sampling, FlashAttention enabled and matching
K and V types for FP16, Q8_0 and Q4_0. Each observation starts a fresh
process. Each arm has one excluded warm-up and three measured rounds
in forward, reverse, forward order. Recheck the GPU name, all 37 layers,
FlashAttention and both cache types in each runtime log.

The driver prefills capacity minus 32 tokens with the v6 validation
USB-PD board text under the three-token user header. It reads logits
synchronously, times prefill through first greedy selection and divides
31 further decode steps by elapsed time. It retains capacity minus 96
tokens, checks the KV positions and replays the last 64 prompt tokens
for cached TTFT. Each pair therefore has one cold request and one hit.
Timings exclude loading and tokenisation. The 10 ms sysfs poll records
whole-card usage, including other processes, from launch through exit.
Peaks are sample maxima. KV allocation comes from the Vulkan runtime
log. The driver records peak process RSS in MiB.

Score zero-based v6 validation rows 0–4, 12–16 and 24–28 using the original
chat tokens and up to 32 greedy output tokens. Also score rows 0–4
after the first capacity minus 192 board-prompt tokens, a newline and
the original query without its user header. This gives 15 distinct
questions and 20 presentations per arm per round. Compare stripped raw
text with the exact target, counting missing-evidence refusals separately.
Run the v6 evidence guard for displayed accuracy and unsupported claims.
`valid-` identifies an original question and `pcb-` its long-context
variant. The guard checks evidence without consulting the target answer.

The [cached sparse model](https://huggingface.co/ISTA-DASLab/Inkling-2-Mini-GSQ-RCO-GGUF/tree/8b0c21abbd86a247864dfe7053506a0cd05441bb)
matched the publisher's SHA-256. The separate llama.cpp driver parses
`--n-cpu-moe` with the upstream common argument parser and uses the same
board text with the model's own tokenizer. Each loaded configuration
runs one warm-up and three timed cold/cached pairs. For this model the
first attempt to trim the existing cache failed a runtime check. The
recorded sweep clears memory and prefills 1,952 tokens anew before
timing the final 64 prompt tokens. No other model was unloaded to make room.

Item 770 suppresses timing comparisons for an in-use slot. The driver
observations here support diagnostics only. The external SDK, harness,
logs, models, binaries and release-input staging remain outside Git.
