# Last-layer KV sharing on HyperRoute Fast, 30 December 2026

**NO-GO for production on these Qwen3-4B weights.** At 32K the 1,024-token
window used 269.094 MiB of KV, 89% less than Q8_0's 2,448 MiB. Each full
cache copied 7/12 records exactly on both models. All three shared windows
and the bounded retrofit scored 0/12 each. With six-line retrieval,
R5 Q8_0 returned all twelve. Keep F16 as the reference for R5 because
native Q8_0 lost one previously correct development choice. The Mac was **in use**.
No speed claim follows from the timings below.

This is an offline engineering screen. It changes no default, pack, release gate
or worker in the repository. Only Round 5 development prompts and synthetic
records were scored. The two weight files, local build products and calibration
data stay outside Git.

## What was tested

The base is the Round 5 unadapted Fast parent. The export is the selected v8
Option B Round 5 Fast rank-8 merge at scale 0.95. Both are BF16 GGUF. SHA-256
was computed over each complete file.

| Model | SHA-256 |
|---|---|
| Qwen3-4B parent | `1accece5c4879f04ba4cd6586fde52cd91b1e237add34ece69743b1d97391c64` |
| Fast R5 | `a105a47ba3e63d52f4b3d5095df891db8af5b37e73c194ef5c18b99fc31a800e` |

The three-way run uses one independently written MLX forward pass. The GGUF
reader materializes BF16 matrix weights as FP16. Norm scales are also cast to
FP16. All arms use the same weights, Q/K RMS normalization, absolute RoPE
positions, 512-token prefill tiles, greedy decoding and Metal attention.

* **A** stores full FP16 K and V.
* **B** stores full Q8_0 K and V. Each 32 values use a half scale and 32 signed
  bytes. The scale is max absolute value divided by 127. Codes round half away
  from zero. Separate code and scale arrays are expanded before MLX attention.
  This differs from the fused ggml Metal kernel. It also differs from MLX affine
  group quantization.
* **C** uses FP16 and shares layer 35 for distant tokens, with W = 1,024 and
  S = 8. Two functional screens pair 512 with 4 and 2,048 with 16. Window and
  sink effects cannot be separated from these three pairs.
* **Fit** repeats C with a bounded, closed-form rank-8 update to the identity
  for each consumer, KV head and K/V channel group. For teacher donor rows X
  and corresponding own-layer rows Y, fit XAB to Y − X using QR and truncated
  SVD. Fit on 2,048 synthetic sensor tokens per model, independently of both
  evaluation sets. Apply to donor reads after RoPE. The 1,146,880 adapter
  parameters add 2.1875 MiB in half precision outside KV. This tests a cheap
  linear retrofit. It does not train the whole network or reproduce upstream
  distillation, learned gates or long-context post-training.

## Attribution and attention rule

Zefan Cai's [Last Layer KV Cache is All You Need](https://zefancai.com/en/blog/lastkv/)
describes learned blending at chunk boundaries and the recurrent dependency
across chunks. The [repository](https://github.com/Zefan-Cai/LastKV/tree/16481546c8b85acbe2e6f663ad0b69990330e0e4)
is [MIT, copyright 2026 LastKV Authors](https://github.com/Zefan-Cai/LastKV/blob/16481546c8b85acbe2e6f663ad0b69990330e0e4/LICENSE).
I found the technical article and implementation, no separate linked archival
paper for this release. The public language checkpoint
[Qwen4 Preview](https://huggingface.co/ZefanCai/LastKV-Qwen4-Preview)
is labeled Apache-2.0. Its donor is layer 27 for ten global layers with
W = 2,048 and S = 1,024. That topology differs from this dense Qwen3 test.
Its published results do not establish Qwen3 accuracy. No upstream code or
checkpoint was imported into this benchmark.

The [generic HF retrofit](https://github.com/Zefan-Cai/LastKV/blob/16481546c8b85acbe2e6f663ad0b69990330e0e4/lastkv/models/hf_retrofit/retrofit.py)
has a sliding mode (`sliding_1c`, default W = 1,024, S = 0), a blend mode
and a combined mode. A consumer maps to the next donor at or above it, falling
back to the last donor. The default donor is the final layer. We use the
sliding rule with nonzero sinks. At zero-based query position t, layer 35
attends to its own entire causal history. Each of layers 0–34 uses its own
rows j below S or with t − W < j ≤ t. For S ≤ j ≤ t − W it uses layer 35's
K and V at j. Every j from 0 to t appears exactly once under a single
softmax over scaled dot products. No future layer output is required within
a tile of at most W tokens. Only completed donor rows are visible.

The local model configurations give the following geometries. The grouped
query head h reads KV head floor(h / group). Head numbers align within a
model. Their learned key and value spaces need not align across depth.

| Model | Layers | Q heads | KV heads | Group | Head dimension | Last index |
|---|---:|---:|---:|---:|---:|---:|
| Qwen3-4B | 36 | 32 | 8 | 4 | 128 | 35 |
| Qwen3-8B | 36 | 32 | 8 | 4 | 128 | 35 |
| Qwen3-30B-A3B | 48 | 32 | 4 | 8 | 128 | 47 |

Only 4B was run. MoE expert routing changes the feed-forward path. Its
different KV grouping needs separate adapters and tests.

## Development results

The 216 choices include 24 missing-evidence questions. The other 96 prompts
test individual fields. We used Round 5 annotations and the non-thinking
Qwen chat frame. Native runs use one grammar-constrained letter. MLX selects
the largest of the same five logits at the final real token in each padded
batch. Losses count individually correct answers lost over all 312 examples,
including any field losses. Compare within each runtime. Different rounding
and attention kernels can change close decisions.

| Weights | Cache | /216 | /96 | Abstain /24 | Guesses | Lost vs F16 | Lost vs Q8_0 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Fast R5 | Native F16 | 210 | 86 | 24 | 0 | 0 | 0 |
| Fast R5 | Native Q8_0 | 209 | 86 | 24 | 0 | 1 | 0 |
| Fast R5 | A F16 | 210 | 86 | 24 | 0 | 0 | 0 |
| Fast R5 | B Q8_0 | 210 | 85 | 24 | 0 | 1 | 0 |
| Fast R5 | C 1024/8 | 210 | 86 | 24 | 0 | 0 | 0 |
| Fast R5 | 512/4 | 210 | 86 | 24 | 0 | 0 | 0 |
| Fast R5 | 2048/16 | 210 | 86 | 24 | 0 | 0 | 0 |
| Fast R5 | 1024/8 fit | 210 | 86 | 24 | 0 | 0 | 0 |
| Base | Native F16 | 186 | 78 | 12 | 12 | 0 | 1 |
| Base | Native Q8_0 | 186 | 78 | 12 | 12 | 1 | 0 |
| Base | A F16 | 185 | 78 | 12 | 12 | 0 | 2 |
| Base | B Q8_0 | 186 | 76 | 12 | 12 | 3 | 0 |
| Base | C 1024/8 | 185 | 78 | 12 | 12 | 0 | 2 |
| Base | 512/4 | 185 | 78 | 12 | 12 | 0 | 2 |
| Base | 2048/16 | 185 | 78 | 12 | 12 | 0 | 2 |
| Base | 1024/8 fit | 185 | 78 | 12 | 12 | 0 | 2 |

The longest prompt has 210 tokens. No consumer ever needs donor history
here, so every shared variant has the same predictions as MLX F16. The fit
branch is inactive at these lengths. No missing-value guesses were made on
R5. Multiple choice cannot certify zero invention in free text. The wrong
non-UNKNOWN counts and prediction digests are in the JSON.

The base made 12 unsupported choices on missing evidence with either native
cache. Its matching native totals hide one lost choice and one gain.
R5 native Q8_0 lost validation index 121 against native F16. MLX B lost
field index 73 against A (combined index 289). Indices are zero-based.
Use the native result for a deployment gate. Retain the R5 F16 reference.

## Long-context record retrieval

Each prefix has exactly N tokenizer IDs. Background rows cycle through
64 pins per device, nets, GPIO functions and voltages. Each length has
three new labeled records at approximately 5%, 54% and 96% of that prefix. Longer prefixes
also contain earlier records as distractors. Every query appends 46 tokens.
The requested line has six fields covering pin, net, alternate function,
supply, absolute maximum and DRC coordinates. It takes 31–33 tokens.
We compare the entire stripped response before the first end-of-message
marker to the complete line. No partial credit, output grammar or retries.
Each position is tested once per model and arm. This is a small deterministic
failure screen, with correlated prefixes.

Each triplet gives beginning, middle and end in order. 1 means exact.

| Weights | Cache | 4K | 8K | 16K | 32K | /12 | Lost vs A | Lost vs B |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Fast R5 | A F16 | 111 | 111 | 001 | 000 | 7 | 0 | 0 |
| Fast R5 | B Q8_0 | 111 | 111 | 001 | 000 | 7 | 0 | 0 |
| Fast R5 | C 1024/8 | 000 | 000 | 000 | 000 | 0 | 7 | 7 |
| Fast R5 | 512/4 | 000 | 000 | 000 | 000 | 0 | 7 | 7 |
| Fast R5 | 2048/16 | 000 | 000 | 000 | 000 | 0 | 7 | 7 |
| Fast R5 | 1024/8 fit | 000 | 000 | 000 | 000 | 0 | 7 | 7 |
| Base | A F16 | 111 | 111 | 001 | 000 | 7 | 0 | 0 |
| Base | B Q8_0 | 111 | 111 | 001 | 000 | 7 | 0 | 0 |
| Base | C 1024/8 | 000 | 000 | 000 | 000 | 0 | 7 | 7 |
| Base | 512/4 | 000 | 000 | 000 | 000 | 0 | 7 | 7 |
| Base | 2048/16 | 000 | 000 | 000 | 000 | 0 | 7 | 7 |
| Base | 1024/8 fit | 000 | 000 | 000 | 000 | 0 | 7 | 7 |

Field hits out of 12 per column. A repeated header is ignored. Compare each field on the
final pipe-delimited line literally, with no unit normalization or merging across lines. A
truncated record may still receive credit for complete fields.

| Weights | Cache | Pin | Net | Alt | Supply | Abs max | DRC xy |
|---|---:|---:|---:|---:|---:|---:|---:|
| Fast R5 | A F16 | 11 | 11 | 11 | 7 | 7 | 7 |
| Fast R5 | B Q8_0 | 9 | 9 | 9 | 7 | 7 | 7 |
| Fast R5 | C 1024/8 | 0 | 0 | 0 | 0 | 0 | 0 |
| Fast R5 | 512/4 | 0 | 0 | 0 | 0 | 0 | 0 |
| Fast R5 | 2048/16 | 0 | 0 | 0 | 0 | 0 | 0 |
| Fast R5 | 1024/8 fit | 0 | 0 | 0 | 0 | 0 | 0 |
| Base | A F16 | 10 | 10 | 10 | 7 | 7 | 7 |
| Base | B Q8_0 | 9 | 9 | 9 | 7 | 7 | 7 |
| Base | C 1024/8 | 0 | 0 | 0 | 0 | 0 | 0 |
| Base | 512/4 | 0 | 0 | 0 | 0 | 0 | 0 |
| Base | 2048/16 | 0 | 0 | 0 | 0 | 0 | 0 |
| Base | 1024/8 fit | 0 | 0 | 0 | 0 | 0 | 0 |

On R5 the 4K and 8K reference responses isolate the risk. Both full caches
copied all six lines. Even the recent 96% record failed with sharing. At 16K
an F16 response copied an earlier device's entire row. At 32K some baseline
responses echoed headings and exhausted the fixed 33-token budget. An exact
miss alone does not distinguish truncation, format and retrieval failure.

## Memory

Direct sum of materialized K/V array bytes after prefix prefill. Both models
have the same geometry. The independent size check for N tokens is
`4096 × (N + 35 × min(N,W+S))` bytes for shared FP16. Full K/V costs 4,096
or 2,176 bytes per layer per token. The fitted adapter is separate.

| KV MiB | 4K | 8K | 16K | 32K |
|---|---:|---:|---:|---:|
| A F16 | 576.0 | 1152.0 | 2304.0 | 4608.0 |
| B Q8_0 | 306.0 | 612.0 | 1224.0 | 2448.0 |
| C 1024/8 | 157.09375 | 173.09375 | 205.09375 | 269.09375 |
| 512/4 | 86.546875 | 102.546875 | 134.546875 | 198.546875 |
| 2048/16 | 298.1875 | 314.1875 | 346.1875 | 410.1875 |
| 1024/8 fit | 157.09375 | 173.09375 | 205.09375 | 269.09375 |

Each cell below is **process peak RSS / MLX peak MiB**, rounded up to the
nearest MiB. RSS is Darwin ru_maxrss including GGUF load. The MLX high-water
mark starts after warm-up. Both accumulate through the given checkpoint
including response generation, with the maximum taken across runs. Unified
memory accounting differs. Do not add these numbers. GGUF loading sets a
large RSS floor. The MLX path materializes attention scratch and a separate
suffix state while keeping the prefix immutable. Peak reductions cannot be
extrapolated to an optimized ring buffer.

| Weights | Cache | 4K | 8K | 16K | 32K |
|---|---:|---:|---:|---:|---:|
| Fast R5 | A F16 | 16392 / 9038 | 16392 / 10316 | 16392 / 12682 | 16392 / 17546 |
| Fast R5 | B Q8_0 | 16392 / 8545 | 16392 / 9235 | 16392 / 10585 | 16392 / 13228 |
| Fast R5 | C 1024/8 | 16392 / 8418 | 16392 / 8494 | 16392 / 8579 | 16392 / 9155 |
| Fast R5 | 512/4 | 16392 / 8335 | 16392 / 8425 | 16392 / 8486 | 16392 / 8996 |
| Fast R5 | 2048/16 | 16393 / 8605 | 16393 / 8698 | 16393 / 8897 | 16393 / 9536 |
| Fast R5 | 1024/8 fit | 16393 / 8496 | 16393 / 8521 | 16393 / 8678 | 16393 / 9288 |
| Base | A F16 | 16393 / 9038 | 16393 / 10316 | 16393 / 12682 | 16393 / 17546 |
| Base | B Q8_0 | 16393 / 8545 | 16393 / 9235 | 16393 / 10585 | 16393 / 13228 |
| Base | C 1024/8 | 16393 / 8418 | 16393 / 8494 | 16393 / 8579 | 16393 / 9155 |
| Base | 512/4 | 16393 / 8335 | 16393 / 8425 | 16393 / 8486 | 16393 / 8996 |
| Base | 2048/16 | 16393 / 8605 | 16393 / 8698 | 16393 / 8897 | 16393 / 9473 |
| Base | 1024/8 fit | 16393 / 8496 | 16393 / 8521 | 16393 / 8678 | 16393 / 9291 |

## Observed timings on the shared Mac

Apple M5 Max, Mac17,6, 128 GiB, 40 GPU cores, 6 Super and 12 Performance
CPU cores, macOS 27.3. Python 3.11, MLX 0.33.0, Transformers 5.27.1 and
NumPy 2.4.6. AC, automatic mode, Low Power Mode off. We ran under
`caffeinate -dims` and checked power, thermal state, GPU, process names and
KiCad Python's `tools/bench.py --check-env` before and after each block.
All 30 blocks started and ended at nominal or fair thermal state with
no throttling reported. Maximum clock drift was 1.62 ms.
The router workload detector can report an exclusive slot while other
AI or test processes are active. Treat every run as **in use**. These are
diagnostic observations only. The discarded first attempt incurred severe
allocator pressure. The retained MLX runs limit the free buffer cache to
1 GiB. That cap excludes live arrays.

MLX ran ABC, BCA, CAB for each model, in fresh processes per arm. Each pass
discarded a 2,560-token prefill and a short cached generation. Each round
used the same prefix and rotated through the three query positions in sync
across arms. Timed prefill is the sum of synchronized tiles through N,
excluding intervening probes. Cached TTFT measures the suffix through the
first greedy token. Response includes 32 more decode steps even after EOS.
Decode rate excludes the first token. MLX reuses an in-memory prefix.
The window and fit screens ran once each, including all three positions,
with no timing interpretation. Development work overlapped some functional
screens. The controller waited for development work before commencing
the base timing rotation, so the R5 fit block's environment timestamps
include idle time. No timing comparison uses that screen.

Medians of three runs follow. The accompanying [results](results.json) include every observation, minimum,
median, maximum, range and fractional spread (max − min) / median.

### Fast R5 on MLX

| Arm | K | Prefill ms | Prefill tok/s | TTFT ms | Response ms | Decode tok/s |
|---|---:|---:|---:|---:|---:|---:|
| A F16 | 4 | 893.87 | 4582.32 | 41.67 | 873.96 | 38.73 |
| A F16 | 8 | 2110.2 | 3882.09 | 61.33 | 1008.19 | 33.71 |
| A F16 | 16 | 5683.29 | 2882.84 | 98.3 | 1619.6 | 21.04 |
| A F16 | 32 | 16844.61 | 1945.31 | 179.1 | 2715.28 | 12.56 |
| B Q8_0 | 4 | 758.97 | 5396.79 | 39.22 | 946.95 | 35.24 |
| B Q8_0 | 8 | 1856.51 | 4412.58 | 62.58 | 1196.68 | 28.26 |
| B Q8_0 | 16 | 5797.14 | 2826.22 | 114.77 | 1909.0 | 17.77 |
| B Q8_0 | 32 | 18097.57 | 1810.63 | 205.09 | 3253.52 | 10.5 |
| C 1024/8 | 4 | 838.76 | 4883.38 | 53.27 | 979.93 | 34.53 |
| C 1024/8 | 8 | 2031.39 | 4032.7 | 79.86 | 1265.2 | 27.03 |
| C 1024/8 | 16 | 5614.0 | 2918.42 | 149.65 | 1889.99 | 18.39 |
| C 1024/8 | 32 | 18933.53 | 1730.69 | 266.25 | 3197.57 | 10.89 |

### Base on MLX

| Arm | K | Prefill ms | Prefill tok/s | TTFT ms | Response ms | Decode tok/s |
|---|---:|---:|---:|---:|---:|---:|
| A F16 | 4 | 880.24 | 4653.26 | 41.32 | 873.28 | 38.37 |
| A F16 | 8 | 2073.35 | 3951.09 | 60.14 | 1017.18 | 33.32 |
| A F16 | 16 | 5582.76 | 2934.75 | 96.98 | 1657.82 | 20.47 |
| A F16 | 32 | 16397.59 | 1998.34 | 172.89 | 2772.3 | 12.33 |
| B Q8_0 | 4 | 819.85 | 4996.05 | 42.33 | 947.81 | 35.34 |
| B Q8_0 | 8 | 1953.13 | 4194.28 | 63.08 | 1196.74 | 28.23 |
| B Q8_0 | 16 | 5320.33 | 3079.51 | 109.54 | 1912.74 | 17.75 |
| B Q8_0 | 32 | 16162.99 | 2027.35 | 197.26 | 3300.96 | 10.31 |
| C 1024/8 | 4 | 1000.01 | 4095.96 | 59.93 | 996.7 | 34.08 |
| C 1024/8 | 8 | 2379.52 | 3442.71 | 90.02 | 1291.64 | 26.51 |
| C 1024/8 | 16 | 6458.72 | 2536.73 | 149.29 | 1918.27 | 18.05 |
| C 1024/8 | 32 | 19234.2 | 1703.63 | 266.59 | 3281.65 | 10.59 |

### Fast R5 on native Slot-0

The additional AB, BA, AB check uses the actual HyperRoute prewarm, reuse
and snapshot paths and ggml Metal FlashAttention. The temporary worker
accepts synthetic IDs directly and batches prefill at 512. The production
worker's single-row microbatch and tokenization path differ. Each pass
discards a 1,024-token warm-up and starts a fresh prewarm at each length.
We verified the exact reused token count on every request. Native TTFT
includes IPC through the first streamed text. Responses run to EOS or 72
tokens, with throughput measured between first and last streamed chunks.
This makes response duration distinct from the fixed MLX decode test.

| Arm | K | Prefill ms | Prefill tok/s | TTFT ms | Response ms | Decode tok/s |
|---|---:|---:|---:|---:|---:|---:|
| A F16 | 4 | 758.82 | 5397.83 | 196.74 | 737.26 | 59.21 |
| A F16 | 8 | 2069.31 | 3958.81 | 267.43 | 845.16 | 55.7 |
| A F16 | 16 | 6242.26 | 2624.69 | 424.8 | 1147.09 | 48.56 |
| A F16 | 32 | 20538.35 | 1595.45 | 724.19 | 2062.92 | 39.65 |
| B Q8_0 | 4 | 772.96 | 5299.12 | 202.45 | 756.71 | 58.0 |
| B Q8_0 | 8 | 2120.41 | 3863.4 | 277.5 | 863.65 | 54.78 |
| B Q8_0 | 16 | 6432.06 | 2547.24 | 451.42 | 1096.18 | 50.01 |
| B Q8_0 | 32 | 21294.44 | 1538.81 | 753.04 | 2014.96 | 42.21 |

| Native | 4K | 8K | 16K | 32K |
|---|---:|---:|---:|---:|
| A F16 strict | 111 | 111 | 001 | 000 |
| A F16 line present | 111 | 111 | 011 | 111 |
| B Q8_0 strict | 111 | 111 | 001 | 000 |
| B Q8_0 line present | 111 | 111 | 011 | 111 |

A F16 returned 7/12 exact responses and 11/12 containing the complete correct line. The 4K
NVMe snapshot occupied 604,029,840 bytes. The restored response matched the warm response.

B Q8_0 returned 7/12 exact responses and 11/12 containing the complete correct line. The
4K NVMe snapshot occupied 320,914,320 bytes. The restored response matched the warm
response.

### Exact identifier retrieval control

On R5 with MLX Q8_0, finding the exact label and supplying a six-line chunk gave **12/12**
exact responses with 124–157 prefix tokens. The lookup used only the label and source
text. Every label uniquely identifies a nearby row. Fuzzy search, semantic retrieval and
OCR remain untested.

## What a port would cost

I checked the local [lfarrand/llama.cpp source at 17b3658](https://github.com/lfarrand/llama.cpp/tree/17b3658aaf7df0821b551bedb5a940e4df0a51c5)
and HyperRoute at `2829a362f608ff4308aba81e9cd347aa33ee9af8`.
The SDK library digest is recorded separately. A source checkout alone does
not prove which commit built a dylib.

1. Define versioned GGUF metadata for donor indices, attention mode, windows,
   sinks, head grouping and any trained parameters. Refuse mismatched or
   missing tensors. Make this a separately qualified pack. The model's own
   Q/K norms, position transforms and output projection still apply.
2. In `src/models/qwen3.cpp`, `src/models/qwen3moe.cpp` and
   `src/llama-graph.cpp`, give the attention graph both local and donor views.
   Limit microbatches to the dependency distance. At t the latest donor row
   is t − W. A plain layer alias would expose the wrong rows. Commit the
   donor after the tile and prevent reads across sequence or board boundaries.
3. In `src/llama-kv-cache.cpp` and the memory interfaces, allocate a full donor
   stream per sequence plus non-overlapping sink and ring storage per consumer.
   Preserve absolute positions, validity, write cursors and any partially
   committed tile on sequence copy, removal, shift, save and restore. A suffix
   can overwrite window entries needed by a warm prefix. Use copy-on-write or
   a saved window for rollback, including speculative rejection and cancellation.
4. A correctness implementation can gather and mask as here. A production
   Metal path should avoid copying the long donor into every consumer. Extend
   ggml op shape checks, scheduling, buffer arguments and dispatch in
   `ggml/src/ggml-metal/ggml-metal-ops.cpp` and the pipeline definitions. Cover
   tiled prefill and vector decode in `kernels/fa_common.metal` and
   `fa_vec_common.metal`, including F16 and Q8_0 specializations. Read each
   zone once, skip empty ranges and merge softmax numerators with their
   log-sum-exp weights. Independent softmaxes summed directly give wrong
   answers. Preserve the 128-wide GQA mapping, including ring wrap. A fused
   optimization would need a CPU oracle and equivalent CUDA, HIP and Vulkan
   paths or explicit fallbacks. Test per-token logits and generated rows at
   S, W, S+W, wrap and tile edges.
5. Update HyperRoute's `ai_kv_quant_planner.cpp` for separate donor and local
   bytes, scratch, slots, adapter weights and the true key/value width. On
   Fast, hidden size divided by query heads gives 80, while the head dimension
   is 128. Audit the native worker's geometry fallback. The existing
   `ai_native_worker_protocol.cpp` only admits f16, q8_0 and q4_0. Sharing is an
   independent policy. A Q8_0 donor needs signed block reads with its own
   scales before any learned mapping, plus fresh accuracy qualification.
6. Extend `KvPrefixKey` in `ai_kv_offload_manager.hpp` and the worker's key
   construction. Bind snapshots to the pack, adapter, layout version, donor
   map, W/S, positions, KV precision, board, rules and evidence. Update
   `llama_state_seq_*` serialization and HyperRoute's target/draft boundaries
   in `ai_native_worker_main.cpp`. Check identity and sizes before restore,
   reject stale state, preserve disk encryption and test interrupted restore,
   edits, cold versus warm generation and offload round trips. Idle eviction
   frees a resident context. It does not shrink the active attention history.

## Recommended alternative

Retain full history for active requests. Use F16 as the reference and only
enable Q8_0 on a model and backend that passes the per-answer gate. Item 779
reported historical parity. It cannot clear a different export. Items 767
and 768 provide the quantization planner and prefix/offload manager. Slot-0
amortizes repeated board prefill. Idle RAM or NVMe eviction addresses residency
between requests. Neither changes the model's attention rule.

For long documents retrieve the exact component, pin table and rating rows
with units, revision and source coordinates. Verify quoted fields against the
source or abstain. Keep those rows intact when compacting discussion. Item 921
was mentioned in the brief but does not occur in the plan at this base. Only literal
identifier retrieval was tested. General document search and
compaction remain unmeasured.
Revisit sharing only with separately trained Fast weights, no new development
losses or guesses, perfect exact retrieval on a larger disjoint safety set,
a tested snapshot format and exclusive native backend measurements. A linear
fit failing here cannot rule out expensive end-to-end adaptation.

## Reproduction

Run [the benchmark](benchmark_lastkv.py) with a private scratch directory
`OUT` outside the checkout. `R5` points to the
Round 5 workspace, `SDK` to the local llama.cpp SDK and `PY` to the existing
MLX Python. Run from this sweep directory. The only scoring inputs are
`val.json` and `dev.json` at the workspace root and synthetic records built by
the script. The tokenizer is in `models/Qwen3-4B`. Weight names are in
`FILES` in the script. No network access, external LastKV code or new
dependencies are needed on this machine.

```sh
export HF_HUB_OFFLINE=1 TOKENIZERS_PARALLELISM=false
"$PY" -B benchmark_lastkv.py "$R5" "$OUT" --check
for model in r5 base
do
  caffeinate -dims "$PY" -B benchmark_lastkv.py "$R5" "$OUT" --dev "$model"
done
caffeinate -dims "$PY" -B benchmark_lastkv.py "$R5" "$OUT"
caffeinate -dims "$PY" -B benchmark_lastkv.py "$R5" "$OUT" --retrieve
caffeinate -dims "$PY" -B benchmark_lastkv.py "$R5" "$OUT" --slot "$SDK"
"$PY" -B benchmark_lastkv.py "$R5" "$OUT" --collect
```

Use a new output directory for a new run. Completed arm files are reused for
resumption. The native development pass requires the Round 5 `batch-worker`.
The Slot-0 check links the existing Round 5 CMake objects and libraries with
the local SDK. It compiles an experiment-only executable into the scratch
directory. The checked-in worker source is unchanged. The report carries
observations, aggregate statistics, synthetic outputs and failure indices.
No development text or model weights are included.
