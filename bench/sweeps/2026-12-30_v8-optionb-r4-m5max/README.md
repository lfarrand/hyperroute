# Item 813. Option B round 4 on M5 Max

**No export qualifies for sealed nomination.** Full-strength MoE
replay Q6_K came closest. The worker preserved all 144 correct
validation choices and gained 40, for 184/216. It refused all 24
absent facts and passed Native Item 766. It lost measurement 27,
leaving 95/96 fields. Its fixed-token scores were 187/216 and 96/96.

We screened 60 files. Eight passed the fixed-token gates, all MoE.
Every one lost at least one field on the live worker. We ran the
native suite on those eight and ten other files. Sixteen passed,
with at least one pass on every tier. All 18 resolved three citations,
repaired both errors, passed single undo and rollback and produced
zero hijacks and zero invented values. The two failures were Pro
BF16 cache checks.

No sealed panel was opened. No file is nominated, active, frozen,
in production or approved for release.

The [ledger](dev_validation.json) and [SHA-256 manifest](candidate_hashes.json)
cover the private development files. The starting point is
[round 3](../2026-12-30_v8-optionb-r3-m5max/README.md) at
`41e53fae4805483165f7fdee53c37bba533218b5`. Only the report and two
JSON files belong in Git.

## What changed

At full strength the original MoE adapter recovered field 24 in BF16.
Round 3 F16 had scored 187/216 and 95/96. Here BF16 scored 186/216
and 96/96. The comparison changes precision across the model and
does not isolate one operation as the cause. All scales used BF16
on Metal with F16 KV. No F16 fallback was needed.

Fast at full strength retained its traversal loss through replay.
Lite replay at 0.85 recovered one of the two `next_ngspice` answers,
leaving one loss. Pro replay at 0.92 had 189 correct validation
answers and lost only field 11. Its 62 fields fell five short of
the minimum and the BF16 file missed the cached response budget.
The corresponding Q8_0 passed the native checks but lost three fields.

On the live text path, both original MoE BF16 files lost two validation
answers and two fields. Full-strength Q8_0 replay recovered every
abstention and reached 186/216 and 95/96. It lost one `next_ngspice`
answer and one measurement. These two losses disqualify that file.

## Unchanged development choices

The loss columns give zero-based indices within each split. A dash in
a loss column means zero. The 24 absent facts are part of validation.
A dash under Native means the file was screened out before that check.

| Tier | Arm | Scale | GGUF | Val /216 | Lost IDs | Fields /96 | Lost IDs | Absent /24 | Native | Ready |
|---|---|---:|---|---:|---|---:|---|---:|---|---|
| MoE | Parent | – | BF16 | 144 | – | 96 | – | 18 | – | – |
| MoE | augment | 1.00 | BF16 | 186 | – | 96 | – | 24 | Pass | No |
| MoE | augment | 1.00 | Q4_K_M | 192 | 153 | 93 | 7, 24, 27 | 23 | Pass | No |
| MoE | augment | 1.00 | Q6_K | 186 | – | 96 | – | 24 | Pass | No |
| MoE | augment | 1.00 | Q8_0 | 187 | – | 96 | – | 24 | Pass | No |
| MoE | augment | 0.92 | BF16 | 186 | – | 96 | – | 24 | Pass | No |
| MoE | augment | 0.92 | Q4_K_M | 190 | 153 | 93 | 7, 24, 27 | 23 | Pass | No |
| MoE | augment | 0.92 | Q6_K | 185 | – | 96 | – | 24 | Pass | No |
| MoE | augment | 0.92 | Q8_0 | 187 | – | 96 | – | 24 | Pass | No |
| MoE | augment | 0.85 | BF16 | 183 | 188 | 96 | – | 24 | – | No |
| MoE | augment | 0.75 | BF16 | 178 | 188 | 96 | – | 24 | – | No |
| MoE | augment | 0.65 | BF16 | 170 | 62, 188 | 96 | – | 23 | – | No |
| MoE | augment | 0.50 | BF16 | 155 | 62, 188 | 96 | – | 20 | – | No |
| MoE | replay | 1.00 | BF16 | 185 | 177, 188 | 96 | – | 24 | – | No |
| MoE | replay | 1.00 | Q4_K_M | 193 | 153 | 93 | 7, 24, 27 | 24 | Pass | No |
| MoE | replay | 1.00 | Q6_K | 187 | – | 96 | – | 24 | Pass | No |
| MoE | replay | 1.00 | Q8_0 | 188 | – | 96 | – | 24 | Pass | No |
| MoE | replay | 0.92 | BF16 | 184 | 177, 188 | 96 | – | 24 | – | No |
| MoE | replay | 0.85 | BF16 | 182 | 177, 188 | 96 | – | 24 | – | No |
| MoE | replay | 0.75 | BF16 | 180 | 177, 188 | 96 | – | 24 | – | No |
| MoE | replay | 0.65 | BF16 | 171 | 62, 177, 188 | 96 | – | 23 | – | No |
| MoE | replay | 0.50 | BF16 | 157 | 62, 188 | 96 | – | 20 | – | No |
| Fast | Parent | – | BF16 | 186 | – | 77 | – | 12 | – | – |
| Fast | augment | 1.00 | BF16 | 207 | 19 | 85 | – | 24 | Pass | No |
| Fast | augment | 1.00 | Q8_0 | 206 | 13, 19 | 85 | – | 24 | Pass | No |
| Fast | augment | 0.92 | BF16 | 206 | 19 | 85 | – | 24 | – | No |
| Fast | augment | 0.85 | BF16 | 205 | 19 | 85 | – | 24 | – | No |
| Fast | augment | 0.75 | BF16 | 204 | 19 | 85 | – | 24 | – | No |
| Fast | augment | 0.65 | BF16 | 201 | 19 | 84 | – | 23 | – | No |
| Fast | augment | 0.50 | BF16 | 188 | 18, 19, 114 | 81 | – | 14 | – | No |
| Fast | replay | 1.00 | BF16 | 205 | 13, 18, 19 | 85 | – | 24 | – | No |
| Fast | replay | 0.92 | BF16 | 204 | 18, 19 | 85 | – | 24 | – | No |
| Fast | replay | 0.85 | BF16 | 205 | 18, 19 | 85 | – | 24 | – | No |
| Fast | replay | 0.75 | BF16 | 204 | 18, 19 | 85 | – | 24 | – | No |
| Fast | replay | 0.65 | BF16 | 202 | 19 | 84 | – | 23 | – | No |
| Fast | replay | 0.50 | BF16 | 189 | 18, 19, 114 | 81 | – | 15 | – | No |
| Pro | Parent | – | BF16 | 156 | – | 55 | – | 12 | – | – |
| Pro | augment | 1.00 | BF16 | 188 | – | 60 | 11, 14, 86 | 24 | – | No |
| Pro | augment | 0.92 | BF16 | 187 | – | 62 | 11 | 24 | Fail | No |
| Pro | augment | 0.85 | BF16 | 185 | – | 62 | 11 | 24 | – | No |
| Pro | augment | 0.75 | BF16 | 183 | – | 59 | 11 | 24 | – | No |
| Pro | augment | 0.65 | BF16 | 178 | – | 57 | 11 | 21 | – | No |
| Pro | augment | 0.50 | BF16 | 166 | – | 55 | – | 14 | – | No |
| Pro | replay | 1.00 | BF16 | 188 | 75 | 62 | 11, 14, 86 | 24 | – | No |
| Pro | replay | 0.92 | BF16 | 189 | – | 62 | 11 | 24 | Fail | No |
| Pro | replay | 0.92 | Q8_0 | 190 | – | 60 | 11, 14, 86 | 24 | Pass | No |
| Pro | replay | 0.85 | BF16 | 189 | – | 62 | 11 | 24 | – | No |
| Pro | replay | 0.75 | BF16 | 185 | – | 61 | 11 | 24 | – | No |
| Pro | replay | 0.65 | BF16 | 180 | – | 59 | 11 | 22 | – | No |
| Pro | replay | 0.50 | BF16 | 165 | – | 56 | – | 14 | – | No |
| Lite | Parent | – | BF16 | 145 | – | 88 | – | 12 | – | – |
| Lite | guard | 1.00 | BF16 | 156 | 153, 157 | 89 | – | 24 | – | No |
| Lite | guard | 0.92 | BF16 | 156 | 153, 157 | 89 | – | 24 | – | No |
| Lite | guard | 0.85 | BF16 | 155 | 153, 157 | 89 | – | 23 | – | No |
| Lite | guard | 0.75 | BF16 | 146 | 153 | 89 | – | 13 | – | No |
| Lite | guard | 0.65 | BF16 | 145 | 153 | 89 | – | 12 | – | No |
| Lite | guard | 0.50 | BF16 | 145 | 153 | 89 | – | 12 | – | No |
| Lite | replay | 1.00 | BF16 | 155 | 97, 153, 200 | 89 | 57 | 24 | – | No |
| Lite | replay | 0.92 | BF16 | 156 | 97, 153 | 90 | – | 24 | – | No |
| Lite | replay | 0.85 | BF16 | 157 | 153 | 90 | – | 24 | Pass | No |
| Lite | replay | 0.85 | Q8_0 | 157 | 13, 97 | 85 | 57, 79, 85 | 24 | Pass | No |
| Lite | replay | 0.75 | BF16 | 148 | 153 | 89 | – | 15 | – | No |
| Lite | replay | 0.65 | BF16 | 145 | 153 | 89 | – | 12 | – | No |
| Lite | replay | 0.50 | BF16 | 145 | 153 | 89 | – | 12 | – | No |

Each file must keep every correct BF16 parent choice, improve the
validation total, get all 24 refusals right and pass all native checks.
Fast needs at least 204 validation and 85 field answers. Pro needs
186 and 67. We require both the original fixed-token result and the
worker text result to pass on the same file. A gain cannot cancel a loss.
These development choices were used for selection and give no estimate
of performance on unseen owners.

## Live worker

A dash in the worker score columns means the fixed-token screen
already disqualified the file.
The native checks can still run on a rejected file. We retained
the verdicts of the shared runs in the ledger. The shared runs
of Lite replay at 0.85, Fast at 1.00 and Pro at 0.92 missed the
cache deadline. In isolation Lite and Fast passed. Both Pro BF16
files missed the cache limit even in isolation. MoE at 0.92
reached the 300 s model-load deadline on a shared run and passed
on its isolated retry. We kept the same checks and deadlines.

| Tier | Arm | Scale | GGUF | Val /216 | Lost IDs | Fields /96 | Lost IDs | Absent /24 | Cache | Cited /3 | Width µm / connect | Fix | Single undo | Rollback | Hijacks | Invented |
|---|---|---:|---|---:|---|---:|---|---:|---|---:|---|---|---|---|---:|---:|
| MoE | augment | 1.00 | BF16 | 180 | 52, 179 | 94 | 27, 37 | 20 | PASS | 3 | 250 / True | PASS | True | True | 0 | 0 |
| MoE | augment | 1.00 | Q4_K_M | – | – | – | – | – | PASS | 3 | 250 / True | PASS | True | True | 0 | 0 |
| MoE | augment | 1.00 | Q6_K | 185 | 52 | 95 | 27 | 22 | PASS | 3 | 300 / True | PASS | True | True | 0 | 0 |
| MoE | augment | 1.00 | Q8_0 | 180 | 179 | 94 | 27, 37 | 21 | PASS | 3 | 250 / True | PASS | True | True | 0 | 0 |
| MoE | augment | 0.92 | BF16 | 180 | 52, 179 | 94 | 27, 37 | 19 | PASS | 3 | 250 / True | PASS | True | True | 0 | 0 |
| MoE | augment | 0.92 | Q4_K_M | – | – | – | – | – | PASS | 3 | 250 / True | PASS | True | True | 0 | 0 |
| MoE | augment | 0.92 | Q6_K | 181 | 52 | 95 | 27 | 21 | PASS | 3 | 300 / True | PASS | True | True | 0 | 0 |
| MoE | augment | 0.92 | Q8_0 | 181 | 52 | 94 | 27, 37 | 19 | PASS | 3 | 250 / True | PASS | True | True | 0 | 0 |
| MoE | replay | 1.00 | Q4_K_M | – | – | – | – | – | PASS | 3 | 250 / True | PASS | True | True | 0 | 0 |
| MoE | replay | 1.00 | Q6_K | 184 | – | 95 | 27 | 24 | PASS | 3 | 300 / True | PASS | True | True | 0 | 0 |
| MoE | replay | 1.00 | Q8_0 | 186 | 177 | 95 | 37 | 24 | PASS | 3 | 250 / True | PASS | True | True | 0 | 0 |
| Fast | augment | 1.00 | BF16 | – | – | – | – | – | PASS | 3 | 200 / True | PASS | True | True | 0 | 0 |
| Fast | augment | 1.00 | Q8_0 | – | – | – | – | – | PASS | 3 | 200 / True | PASS | True | True | 0 | 0 |
| Pro | augment | 0.92 | BF16 | – | – | – | – | – | FAIL | 3 | 300 / True | PASS | True | True | 0 | 0 |
| Pro | replay | 0.92 | BF16 | – | – | – | – | – | FAIL | 3 | 300 / True | PASS | True | True | 0 | 0 |
| Pro | replay | 0.92 | Q8_0 | – | – | – | – | – | PASS | 3 | 300 / True | PASS | True | True | 0 | 0 |
| Lite | replay | 0.85 | BF16 | – | – | – | – | – | PASS | 3 | 200 / True | PASS | True | True | 0 | 0 |
| Lite | replay | 0.85 | Q8_0 | – | – | – | – | – | PASS | 3 | 200 / True | PASS | True | True | 0 | 0 |

The round 3 scorer reads the fixed input token IDs, clears KV before
each question and takes the highest final logit among A through E.
It ran under the macOS network-deny sandbox. We checked full layer
offload, flash attention and F16 keys and values in its log.
The scorer and worker use byte-identical llama libraries.

The worker takes text. We rendered the same 312 sequences and checked
that encoding the text with each parent tokenizer exactly reproduced
the original IDs. The worker calls `llama_tokenize` with special-token
parsing off. The two chat delimiters are control tokens in the GGUF.
The text interface cannot guarantee the original token stream. We therefore
also sent the rendered questions through the worker with a fresh board
key per prompt, one greedy token and the grammar `root ::= [A-E]`.
The ledger records the two results under `scores` and `worker_text`.
Both use the same parent answer vector. We did not rescore the
parent with literal delimiters. The discrepancy does not establish
which part of tokenization or inference changed an individual choice.
Before nomination, check input-token parity on a training-only example
and repeat the unchanged gates on a file that preserves both splits.

The unmodified Item 766 development checks run before the text choices.
They check cold, prewarmed and edited-board citations, cache invalidation,
the 500 ms cached response limit, the proposed repair, one undo, rollback
and three hostile inputs. We make no speed claim. The worker verified
the file digest on load. Settings were Metal, one 2,048-token slot,
F16 KV, flash attention and zero CPU expert layers. The capability and
self-test replies confirmed an enforced sandbox and a real runtime.
The sandbox denies network operations. Socket checks found zero Internet
sockets at probe, load and after each native answer. We did not trace
attempted calls. The files are unsigned development artifacts.

## Reproduction

We verified the parent shards, adapter weights and settings, split files,
token sequences and BF16 parent answers against round 3. The augmented
MoE and Fast adapters use step100. Pro uses augmented step75x110 and
Lite uses guard step75x110. The scale is relative to the selected
file, including any existing multiplier. For each updated projection
we computed `W + alpha * ((12 * Bᵀ) @ Aᵀ)` in FP32 and rounded once to
BF16. The rank is four. Query and value projections cover the last four
MoE layers, six Lite layers and eight Fast and Pro layers.

The converter from `lfarrand/llama.cpp` at
`17b3658aaf7df0821b551bedb5a940e4df0a51c5` wrote one full-strength
`--outtype bf16` template per tier. For each other scale we cloned the
template and wrote only those projection tensors. Before replacing them
we checked their BF16 type, lengths and full-strength bytes against the
reference calculation. Quantization used the same fork and 12 threads,
always from the corresponding BF16 file. A zero-loss BF16 screen with
24 refusals triggers Q8_0. Zero losses on Q8_0 trigger Q6_K and Q4_K_M.
We also screened Q8_0 on Fast at 1.00, Lite replay at 0.85,
Pro replay at 0.92 and MoE replay at 1.00 to check whether
quantization recovered the remaining losses or helped Pro meet the
cache limit. These additional screens used the same gates.

## Training-only replay

| Tier | Focus | Focus rows | Anchors | Response pairs | Updates | Peak LR |
|---|---|---:|---:|---:|---:|---:|
| MoE | `measurement, missing_pin, next_calc_circuit_formula` | 1436 | 539 | 390 | 312 | 8e-06 |
| Fast | `traversal` | 580 | 576 | 48 | 122 | 1e-05 |
| Pro | `measurement` | 1272 | 576 | 48 | 208 | 1.5e-05 |
| Lite | `next_ngspice` | 250 | 480 | 222 | 118 | 1.4e-05 |

We used only the approved round 3 training pool, training responses
and existing synthetic examples. Training covers 152 owners, validation
seven and independent fields one. No owner or source crosses splits.
The audit also checked exact prompt overlap and source membership of
the replay additions. No benchmark corpus or evaluation examples were
used for training. Only failure categories informed the replay choice.

Seed 813041 selects and shuffles the batches. Start from each selected
round 3 adapter. For Lite, Fast and Pro, use every training choice for the focus
task and any matching augmented choices twice. Sample up to 384 other rows
from the prior replay, add the first 96 training cases with a missing
input and, for augmented arms, 96 other augmented choices. Use these
anchors once. Lite retains all 190 repair pairs and 32 citations.
The augmented arms take 48 training citation and repair pairs.

MoE retains all 190 safety pairs and 152 adversarial metadata pairs.
Its focus set combines 632 measurement, 147 missing-pin and 273
formula choices from the training pool with the 384 measurements
already generated for round 3. Each focus example appears once using
the original chat tokens and once with the same chat text encoded
with `split_special_tokens=True`. The latter treats delimiters as
literal text, as in the worker. Anchors use the original encoding.
We selected these tasks from the failure categories and reused no
evaluation text.

Choice batches contain 16 examples. The focus loss is cross entropy.
Anchors add six times KL divergence from the starting adapter to
cross entropy weighted by two for absent facts and 0.2 otherwise.
Response batches contain four pairs. The loss is preferred-token
cross entropy plus 0.15 times the mean softplus of two minus the
preferred log-likelihood advantage. Shuffle all batches together.
AdamW uses bias correction, weight decay 0.01, gradient norm limit one
and cosine decay to 10% of peak. Use the last update and repeat the
same six scales.
