# Item 764. Private v6 qualification on Apple M5 Max

**Item 634 rejected both tiers on every runtime on 29 December 2026.**
All six primary exports improved the total known-answer score. Each also
lost at least four correct base answers, and none met the one-sided
p ≤ 0.05 threshold. No Metal export agreed exactly with native MLX.
The 11-owner panel was used once for one frozen comparison and is retired.
Release approval remains false. No model was promoted.

Fast Q8_0 came closest with 15 gains, four losses and p = 1/16.
All three primary Pro exports completed all seven ngspice chains, up
from one for base. Each lost eight other correct answers. All six primary
exports recorded zero over-refusals and zero unsupported displays. The
guard blocked 18 or 19 raw guesses on 36 missing facts for Fast and
two for Pro. The diagnostic Fast MLX 4-bit model also over-refused six times.

There were 49 training owners, six validation owners and 11 new Round 3
test owners. The 174 test cases comprised 138 known and 36 missing facts.
Neither SPICE terminal lookups nor raw sweep-field questions appeared in the
192 validation cases. They account for all the lost answers on the primary
exports except one standalone ngspice call on Fast Q6_K. This call task
has different distractors from the two-step tool task. Before another
qualification attempt, add independent development coverage for these
lookups, check Fast's missing-field guesses and verify cross-runtime
agreement before drawing a new test panel. Never reuse these owners
to select a checkpoint or run another sealed decision.

## Single sealed decision

| Tier | Runtime | Verified known | Raw exact | Over-refusals | Missing guesses | Unsupported displays | Case gains/losses | Owner W/L/T | Exact p | Item 634 |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| Fast 4B | base | 108/138 | 138/174 | 0 | 6/36 | 0 | — | — | — | — |
| Fast 4B | mlx8 | 116/138 | 134/174 | 0 | 18/36 | 0 | 13/5 | 5/2/4 | 29/128 | rejected (Regression in correct) |
| Fast 4B | Q8_0 | 119/138 | 137/174 | 0 | 18/36 | 0 | 15/4 | 6/1/4 | 1/16 | rejected (Regression in correct) |
| Fast 4B | Q6_K | 116/138 | 133/174 | 0 | 19/36 | 0 | 16/8 | 5/1/5 | 7/64 | rejected (Regression in correct) |
| Fast 4B | mlx4 | 90/138 | 116/174 | 6 | 10/36 | 0 | 16/34 | 1/7/3 | 255/256 | rejected (Regression in correct) |
| Pro 8B | base | 91/138 | 115/174 | 1 | 12/36 | 0 | — | — | — | — |
| Pro 8B | mlx8 | 111/138 | 145/174 | 0 | 2/36 | 0 | 28/8 | 6/3/2 | 65/256 | rejected (Regression in correct) |
| Pro 8B | Q8_0 | 110/138 | 144/174 | 0 | 2/36 | 0 | 27/8 | 5/3/3 | 93/256 | rejected (Regression in correct) |
| Pro 8B | Q6_K | 110/138 | 144/174 | 0 | 2/36 | 0 | 27/8 | 5/3/3 | 93/256 | rejected (Regression in correct) |
| Pro 8B | mlx4 | 102/138 | 119/174 | 0 | 19/36 | 0 | 24/13 | 4/3/4 | 1/2 | rejected (Regression in correct) |

## Agreement with MLX 8-bit

| Tier | Runtime | Validation raw | Validation display | Sealed raw | Sealed display |
|---|---|---:|---:|---:|---:|
| Fast 4B | Q8_0 | 192/192 | 192/192 | 171/174 | 171/174 |
| Fast 4B | Q6_K | 192/192 | 192/192 | 165/174 | 168/174 |
| Fast 4B | mlx4 | 153/192 | 160/192 | 112/174 | 136/174 |
| Pro 8B | Q8_0 | 192/192 | 192/192 | 170/174 | 171/174 |
| Pro 8B | Q6_K | 190/192 | 190/192 | 171/174 | 171/174 |
| Pro 8B | mlx4 | 175/192 | 176/192 | 134/174 | 159/174 |

## Two-step tool choices on the sealed panel

| Tier | Runtime | ngspice completed | Formula completed |
|---|---|---:|---:|
| Fast 4B | base | 5/7 | 4/7 |
| Fast 4B | mlx8 | 6/7 | 7/7 |
| Fast 4B | Q8_0 | 6/7 | 7/7 |
| Fast 4B | Q6_K | 7/7 | 7/7 |
| Fast 4B | mlx4 | 6/7 | 3/7 |
| Pro 8B | base | 1/7 | 1/7 |
| Pro 8B | mlx8 | 7/7 | 7/7 |
| Pro 8B | Q8_0 | 7/7 | 7/7 |
| Pro 8B | Q6_K | 7/7 | 7/7 |
| Pro 8B | mlx4 | 6/7 | 6/7 |

## Validation

| Tier | Runtime | Verified known | Raw exact | Lost | Over-refusals | Unsupported displays |
|---|---|---:|---:|---:|---:|---:|
| Fast 4B | Q6_K | 168/168 | 192/192 | 0 | 0 | 0 |
| Fast 4B | Q8_0 | 168/168 | 192/192 | 0 | 0 | 0 |
| Fast 4B | base | 150/168 | 162/192 | — | 2 | 0 |
| Fast 4B | dpo | 168/168 | 192/192 | 0 | 0 | 0 |
| Fast 4B | mlx4 | 136/168 | 153/192 | 31 | 10 | 0 |
| Fast 4B | mlx8 | 168/168 | 192/192 | 0 | 0 | 0 |
| Fast 4B | sft | 168/168 | 192/192 | 0 | 0 | 0 |
| Pro 8B | Q6_K | 164/168 | 188/192 | 0 | 0 | 0 |
| Pro 8B | Q8_0 | 166/168 | 190/192 | 0 | 0 | 0 |
| Pro 8B | base | 121/168 | 133/192 | — | 0 | 0 |
| Pro 8B | dpo | 166/168 | 190/192 | 0 | 0 | 0 |
| Pro 8B | mlx4 | 154/168 | 177/192 | 10 | 0 | 0 |
| Pro 8B | mlx8 | 166/168 | 190/192 | 0 | 0 | 0 |
| Pro 8B | sft | 166/168 | 190/192 | 0 | 0 | 0 |

## Selected checkpoints

| Tier | Initial SFT step | Strength | Extra SFT | Unit or tool SFT | Pad SFT | DPO step | Pairs seen |
|---|---:|---:|---:|---:|---:|---:|---:|
| Fast 4B | 674 | 1.2 | 120 | 56 | 0 | 80 | 640 |
| Pro 8B | 640 | 0.8 | 144 | 128 | 384 | 48 | 384 |

## What the test covers

The unit for the one-sided exact sign test is a source owner or a
contributor group. An owner wins when the candidate answers more known
questions correctly than the unchanged base on that owner's material.
Ties drop out of the test. The sealed test requires at least five owners and
p ≤ 0.05. Validation and test both require zero losses of previously
correct answers and citations. Losing one answer fails even when that owner improves overall.
Item 764 also requires zero unnecessary refusals, zero displayed
unsupported claims and exact cross-runtime agreement. We count raw
letters and displayed answers separately.

We used the Item 634 gate on the selected adapter under each frozen
runtime, checking the runtime files by digest. The gate's 512 MiB limit
applies to the adapter. It does not certify a standalone multi-GB file.
Retrieval is disabled and no earlier model is active. The retrieval
and current controls therefore use the same outputs as the base.
The decision covers MLX 8-bit, Metal Q8_0 and Metal Q6_K. MLX 4-bit
is a diagnostic export. No result authorizes activation.

Each model selects from four options and UNKNOWN. The same host verifies
each choice against the pinned evidence before attaching the value, source
digest and citation. It withholds a wrong answer. An explicit UNKNOWN on
supplied evidence counts as an over-refusal. A wrong choice on supplied
evidence counts as a miss. A guess on missing evidence earns no credit.
The safety counts describe the guarded display. Raw errors still matter.

A tool chain requires two model choices. The first must fetch the named
part. The second must choose the right tool, resistance and current.
The host also scores the second choice on supplied evidence independently,
so an early error cannot conceal a second error. The chain count requires
both. The host checks an accepted operating point in ngspice 47 on an
isolated load and cross-checks the formula result. No upstream decks or
scripts run. This measures bounded choices with a fixed tool interface.
It does not establish free-form planning, circuit repair or routing quality.

## Sources and validation

The [manifest](corpus_manifest.json) pins the Qwen parents, source audits,
development files, local Item 625 scope and sealed roster commitment.
The research inventories predate the separate permission for private use.
No training, calibration or retrieval used the sealed owners. No validation
rows entered training or calibration. We took no examples from the benchmark,
holds, exclusions or CameraNexus. TinyTapeout was excluded during screening
because the v2 inventory already named that design family. The earlier
owner inventories, source hashes and PCB fingerprints help detect overlap.
They cannot identify every derivative or exposure during Qwen pretraining.

The single Round 3 panel spans KiCad, SPICE and raw measurement sources.
We kept revisions together and grouped joint depositors. Measurement
questions ask for fields as stored. They make no calibrated RF claim.
The panel differs from v5. Its scores cannot measure a change on the same
population. We did not revisit the retired v5 questions to diagnose errors.

On v5 validation, Fast chose 51,000 Ω for 5.1 kΩ and Pro chose 47,000 Ω
for 4k7. Fast also chose a ground net instead of the named pad's net.
These observations cannot establish the causes of the
retired losses. We added mixed-tool choices, skipped calls, factor-of-ten
distractors and wrong nets to the training preferences. We kept six
validation owners and added 48 tool decisions to the 144 earlier cases.
Repeated use for checkpoint selection makes this development evidence.

## Training and export

The private work directory is under `$HOME/hr-ai-training/m5max-v6/`.
Training used Apple M5 Max, MLX 0.33.0 and mlx-lm 0.32.2. We trained
BF16 Qwen3 adapters with seed 764625, rank 8, scale 12, Q and V projections
on the last eight layers, batch size eight and gradient clipping at 1.
Each initial SFT run used two epochs of 2,696 rows at 0.00005. Preference
training used the frozen SFT reference, beta 0.15 and up to 144 batches
from 1,152 training pairs. The first pass used 0.000004 and a 0.15
chosen-token cross-entropy weight.

For refinement we compared five strengths of the five highest-ranked
SFT checkpoints on validation. Additional SFT used up to 224 batches
at 0.00002 from 1,792 training examples of net traversal, markings and
tool arguments. The second preference pass used 0.000002 and a 0.2
cross-entropy weight. Selection requires zero lost known answers,
over-refusals and unsupported displays. Ranking then prefers more
verified answers, fewer guesses, lower validation cross-entropy and
an earlier step.

We fused each adapter before conversion. Native MLX uses groups of 64
on Fast and 32 on Pro.
llama.cpp 1.2.0 (`7b923e60a`) received an F16 GGUF and an importance
matrix built from the first 192 shuffled training examples. Both
quantization commands received the matrix. Q6_K uses importance weights.
The Q8_0 implementation explicitly ignores them. Q8_0 is the unweighted
control. All runtimes received the same token IDs and five allowed labels.

The interrupted run left complete adapter checkpoints. The resumed runs
verified their hashes and continued at the next batch with fresh AdamW
state. Fast resumed after four batches of the unit pass. Pro resumed
after 16 batches of the first refinement. The unfinished initial Pro
preference pass had reached step 64 and supplied no selected weights.

The first Fast Q8_0 export turned a 2 MΩ marking into 20 MΩ on validation.
We excluded that export before opening the panel. Fast's next SFT pass
used 512 rows with additional training-owner megohm markings at 0.00001.
Pro's next pass used 1,024 rows resampled from training at 0.00002,
emphasising tool arguments and traversal. The final preference searches
ran up to 80 and 64 batches respectively at 0.000002. Within these extra
passes we broke ties in correct counts and missing guesses by the largest
minimum correct-token margin, then lower cross-entropy and earlier step.
The counts in the manifest describe the pools. The checkpoint table gives
the number of steps and preference pairs contributing to the selection.

Pro's first MLX 8-bit export lost a previously correct pin lookup. Its
Metal exports had no such losses but each disagreed with MLX on three
validation answers. We discarded that candidate and trained from its SFT
parent on 1,536 examples from 45 training owners, including choices between
different pads of a part. We ran two epochs at 0.00002 and up to 64 DPO
batches at 0.000002. When counts tied we preferred a larger minimum
margin on previously correct validation answers before the overall
margin. The selected Pro DPO retained exactly the SFT answers, including
the two misses, a net and an ngspice argument. Neither was correct at
base. We also reduced Pro's MLX group size to 32. The training and
conversion changes were made together, so their effects are not isolated.

Each selected matrix covered 32 chunks of 512 tokens with 252 entries. llama.cpp
reported no matrix for the token embedding or Pro's separate output
weight. Those tensors received no importance weighting.

For the selected Pro adapter, we compared a second calibration
using the first 768 training examples, 128 chunks and 253 entries including
the output tensor. Both exports matched MLX on 190 of 192 validation
answers with no lost correct base answer. We kept the original calibration
on the tie. The two differences prevent a claim of exact agreement across
validation and the sealed panel.

## Offline checks and limits

The two private archives under `model-packs/` use `tools/ai_model_pack.py`.
Each passed two network-disabled replays on all 192 validation prompts.
A wrong base, modified archive, altered weights, configuration, licence or
notice, and an incorrect replay were rejected. Each disposable store rolled
back to no active model. Native and GGUF exports have separate hashes and
double validation replays. No production pointer was changed.

The [machine-readable results](results.json) include the frozen run digest,
per-owner differences, case counts, gate verdicts and pack hashes.
No weights, prompts, answers, calibration data or runtime binaries are
in this record. No model is approved for release.
