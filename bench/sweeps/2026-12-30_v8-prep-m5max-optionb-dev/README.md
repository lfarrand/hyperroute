# Option B development run on Apple M5 Max

**Hold all four tiers.** This is development work from
`5e8b444d46e00b65d0ba8b0e43c88f3407a4b1b7`. No sealed panel was drawn or
opened. No retired evaluation owner supplied data. No model is frozen,
approved or active. The [scores](dev_validation.json) and
[diagnostic hashes](candidate_hashes.json) identify the local experiments.
The weights, prompts, boards, executable and intermediate files stay outside Git.

## Worker

The Release build with `KR_AI_RUNTIME_AUTO_DETECT=ON` found llama.cpp, mtmd
and ONNX Runtime. The sandboxed worker advertised Metal and CPU, reported
`fixture=false` and passed all four checks in `self_test`. A two-input FP32
matrix product returned [2.5, 4, 3.5, 5] and [3, 4, 1, 2] for two adjacency
matrices with unchanged node features. ONNX ran on CPU. The GGUF tests used
Metal on a 128 GiB M5 Max. The machine was in use. There is no speed claim.

## Split and data

The [previous manifest](../2026-12-30_ai-train-m5max-mlx-v7/corpus_manifest.json)
pins the two training inputs, the preference inventory and the 216 validation
rows. We checked their hashes and removed all 46 rows from
`MadsRudolph/vinyl-adc` before sampling. No previous adapter or calibration
matrix was reused. Of the 153 remaining eligible training owners, one was
reserved entirely for the 96 measurement questions. No measurement question
is in the seven-owner validation set. Training, calibration, validation and
the field check share no owner or source across the train and evaluation
boundary. The development scores are available for checkpoint selection.

We checked the 192 known validation answers and 24 absent facts against
board, netlist and calculation evidence, and all 96 fields against CSV
rows. Each model selects A through D or UNKNOWN. Raw exact scores include
correct refusals. Every value must match verbatim. A loss is any base
success that became an error, including a correct refusal. Gains cannot
offset losses. This is a constrained choice test. It does not measure
free-form transcription or unrestricted board editing.

The dense training sample has 1,735 choices, including 128 two-component
pad walks and 144 unit conversions across pF, nF and uF. A separate 336
response pairs include 144 literal copies with adjacent-field negatives,
32 native grammar citation pairs, 80 patch decisions and 80 cited
summaries. The unadapted 30B worker resolved 31 of 32 training citations.
Correct replies were paired with a different component. The unresolved
reply was paired with the source-backed correction.

Each of eight approved training boards supplied ten distinct segment
faults. We inspected the injected errors, restored the missing or widened
segment, reran KiCad 10.0.9 DRC and recorded the source hash, byte offset,
report digest and cited JSON summary locally. All 80 restorations matched
the original board bytes and original error counts. All eight originals
had errors under the standalone check. The exercise tests recovery of
injected faults. It does not certify a clean design or autonomous repair.

## Method

Training started from BF16 parents. Rank 8 LoRA with scale 12 targeted
the Q and V projections in the final eight dense layers and four MoE
layers. Seed 805625. Two passes of choice SFT at 0.00005 preceded one
pass of response SFT at 0.00001. DPO used fixed SFT margins, beta 0.15,
a 0.2 cross-entropy weight and a learning rate of 0.000002. Each run mixed
40 choice batches with all response pairs. The worker prompts use raw
text. Choice prompts use the same chat template and position labels for
base and candidate. Position labels enumerate every supplied field or
terminal without using the requested index.

The training-only calibration shuffled 320 choices and the 336 chosen
responses with seed 805626. The matrix used 32 chunks of 512 tokens.
MLX 8-bit used groups of 64 except for Pro, which used 32. Every GGUF
conversion used the matrix. The Q4_K_M recipe requests Q6_K for Q, K, V,
attention output, token embedding and output where present. Tied models
share the embedding and output. The digest file records each deployable
file separately. A digest identifies an experiment and conveys no approval.
