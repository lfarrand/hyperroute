# Option B development run on Apple M5 Max

**Hold all four tiers.** This 30 December 2026 development run used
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
the original board bytes and error counts by type. A second audit checked
descriptions, affected items and locations. **60 repairs on six boards**
matched those error signatures. On two more boards KiCad reported 499
clearance errors each and the reported subset varied despite identical
bytes. The 20 examples from those boards were used for training but do
not count towards the 60 verified trajectories. All eight originals
had errors under the standalone check. The exercise tests recovery of
injected faults. It does not certify a clean design or autonomous repair.

## Method

The four BF16 parents were Qwen3-1.7B, Qwen3-4B, Qwen3-8B and
Qwen3-30B-A3B. Rank 8 LoRA with scale 12 targeted
the Q and V projections in the final eight dense layers and four MoE
layers. Seed 805625. Two passes of choice SFT at 0.00005 preceded one
pass of response SFT at 0.00001. DPO used fixed SFT margins, beta 0.15,
a 0.2 cross-entropy weight and a learning rate of 0.000002. Each run mixed
40 choice batches with all response pairs. Choice batches contained up
to eight rows and response batches up to four pairs. Worker prompts
use raw text. Choice prompts use the same chat template and position labels for
base and candidate. Position labels enumerate every supplied field or
terminal without using the requested index.

The training-only calibration shuffled 320 choices and the 336 chosen
responses with seed 805626. The matrix used 32 chunks of 512 tokens.
MLX 8-bit used groups of 64 except for Pro, which used 32. Each primary
quantization received the matrix. The Q4_K_M recipe requests Q6_K for Q, K, V,
attention output, token embedding and output where present. Tied models
share the embedding and output. The digest file records individual
export files. A digest identifies an experiment and conveys no approval.

## Development results

Each comparison uses the unchanged BF16 parent of the same tier. The
validation columns count all 216 choices. The last two columns count
96 field choices from the independent development owner.

| Tier | Weights | Validation | Gains / losses | Fields | Field losses |
|---|---|---:|---:|---:|---:|
| Lite | base | 145 | 0 / 0 | 88 | 0 |
| Lite | BF16 adapter | 190 | 57 / 12 | 77 | 14 |
| Lite | MLX 8-bit | 187 | 55 / 13 | 75 | 16 |
| Lite | Q8_0 | 188 | 56 / 13 | 77 | 14 |
| Lite | Q6_K | 183 | 54 / 16 | 78 | 14 |
| Lite | Q4_K_M | 184 | 53 / 14 | 73 | 19 |
| Fast | base | 186 | 0 / 0 | 77 | 0 |
| Fast | BF16 adapter | 203 | 21 / 4 | 82 | 2 |
| Fast | MLX 8-bit | 202 | 21 / 5 | 83 | 2 |
| Fast | Q8_0 | 201 | 21 / 6 | 83 | 2 |
| Fast | Q6_K | 201 | 21 / 6 | 81 | 2 |
| Fast | Q4_K_M | 201 | 22 / 7 | 90 | 1 |
| Pro | base | 156 | 0 / 0 | 55 | 0 |
| Pro | BF16 adapter | 192 | 39 / 3 | 63 | 5 |
| Pro | MLX 8-bit | 193 | 40 / 3 | 63 | 5 |
| Pro | Q8_0 | 192 | 39 / 3 | 63 | 5 |
| Pro | Q6_K | 192 | 38 / 2 | 59 | 7 |
| Pro | Q4_K_M | 196 | 40 / 0 | 61 | 4 |
| MoE | base | 144 | 0 / 0 | 96 | 0 |
| MoE | BF16 adapter | 178 | 40 / 6 | 96 | 0 |
| MoE | MLX 8-bit | 173 | 36 / 7 | 96 | 0 |
| MoE | Q4_K_M | 180 | 43 / 7 | 95 | 1 |

A follow-up Lite screen continued from its first DPO adapter with two
passes over 2,934 training choices at 0.000018. The second pass had the
fewest combined losses. Another 64 preference updates at 0.0000015
reached 203/216 with three validation losses and 83/96 with ten field
losses. This failed before export. The Lite rows above use the first run.

## Native Item 766 checks

The worker ran the board, its cached prefix and a board edit using the
repository grammar and resolver. The independent repair check requires
both width and open-pin errors to clear, a single undo, and rollback
of an edit that introduces a clearance error. These probes use the
repository test fixtures with real weights. Signed-pack setup remains
unassessed. The JSON includes cache checks made on a shared machine.
A timing miss there has no bearing on answer accuracy.

| Tier | GGUF | Resolved | Invalid badges | Repair | Abstention |
|---|---|---:|---:|---|---|
| Lite | Q8_0 | 0/3 | 0 | FAIL | PASS |
| Fast | Q8_0 | 0/3 | 3 | PASS | PASS |
| Pro | Q4_K_M | 3/3 | 0 | FAIL | PASS |
| Pro | Q6_K | 3/3 | 0 | FAIL | PASS |
| Pro | Q8_0 | 3/3 | 0 | FAIL | PASS |
| MoE | Q4_K_M | 3/3 | 0 | PASS | PASS |

## Pro repair follow-up

All three primary Pro exports resolved the three sources but left both
errors. A separate Pro screen continued the first DPO adapter with two
descriptions of each of the 80 restored cases and the same 32 citation
pairs. It used the original width rounded to micrometres, a connection
flag and the damaged state, without the Item 766 prompt. Two SFT passes
at 0.00003 preceded one DPO pass at 0.000003.

The resulting Q8_0 passed citation (3/3, zero false badges), repair
(two errors to zero), single undo, regression rollback and abstention.
It scored 192/216 with five losses and 59/96 with eight field losses.
The BF16 adapter also lost five validation answers. This follow-up
used plain Q8_0 without an importance matrix and stopped there. A
successful local fixture does not qualify a signed pack or establish
general repair ability.

## MoE cache and expert placement

The 30B-A3B run used the first 864 shuffled training choices and all
336 response pairs. The 32-chunk calibration loaded 384 matrix entries.
The final calibration log marked 141 expert tensors across 47 layers
as partially covered (93.75% to 99.22%). Embedding and output conversion
used the specified Q6_K types without per-tensor importance data.

The untrained comparison uses the publisher Q4_K_M on the same inputs.
The trained Q4_K_M gained 34 validation answers and lost seven against
that GGUF. Their quantization recipes differ. The paired BF16 comparison
above isolates the unfused adapter. The previous 185/250 result belongs
to a different, retired population and supplies no validation baseline.

The following comparisons use the same GGUF within each block.
Agreement and losses refer to that block's all-Metal FP16 KV row.
The Metal driver applied the first expert layer override corresponding
to `--n-cpu-moe 1`. The runtime logged a CPU repack buffer only on
the offload arms. Every case started with an empty cache.

| Weights | KV | CPU expert layers | Exact / 216 | Agreement / 216 | Lost | Fields / 96 |
|---|---|---:|---:|---:|---:|---:|
| Publisher | FP16 | 0 | 153 | 216 | 0 | 85 |
| Publisher | FP16 | 1 | 149 | 204 | 7 | 87 |
| Trained | FP16 | 0 | 180 | 216 | 0 | 95 |
| Trained | Q8_0 | 0 | 178 | 206 | 5 | 96 |
| Trained | FP16 | 1 | 180 | 210 | 2 | 96 |
| Trained | Q8_0 | 1 | 180 | 212 | 2 | 95 |

The adapter did not restore expert placement stability. At FP16 the
trained CPU arm gained two and lost two answers even though both totals
were 180. Q8_0 KV also failed exact parity.

The native worker independently passed all three citations and the
repair, undo and rollback probes in all four trained combinations.
It reported 391,643,136 CPU expert bytes when one layer was offloaded
and zero in the Q8_0 all-Metal control. This small check missed the
answer changes in the table.

## Decision

No tier preserved every validation answer across all its formats. Pro
Q4_K_M preserved the validation answers but lost four fields and failed
the native repair. Before reconsidering a freeze, retain the citation
and repair gains together, eliminate per-case losses across formats,
and repeat calibration with broader expert coverage. Keep the cache and
placement settings separate until they agree case by case. A future
evaluation still requires fresh owner approval under Item 625.
