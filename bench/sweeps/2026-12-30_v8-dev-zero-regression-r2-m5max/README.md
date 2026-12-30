# Option B, round 2 on Apple M5 Max

**Interim record.** Only Pro has finished. The remaining tiers are queued or running.
The method below describes the planned run across all four tiers.

This development run starts at [round 1](../2026-12-30_v8-dev-zero-regression-m5max/README.md)
(`434ceb4b5`). No sealed panel was opened. No model is frozen, active,
in production or approved for release. The [score record](dev_validation.json)
contains zero-based change, gain and loss indices within each split.
The [manifest](candidate_hashes.json) identifies the files by SHA-256.
Only text records are tracked.

## Qualification

A loss is a parent-correct answer missed by the candidate, including a
correct refusal. Gains cannot offset losses. An export needs zero losses
on both splits, more validation answers correct than its BF16 parent,
at least the parent's field count, 24 correct abstentions and a pass
on the live worker. Qualification attaches only to the tested GGUF hash.

| Tier | Model | Validation / 216 | Lost | Fields / 96 | Lost | Absent / 24 | Native | Ready |
|---|---|---:|---:|---:|---:|---:|---|---|
| Pro | BF16 parent | 156 | 0 | 55 | 0 | 12 | – | – |
| Pro | Round 1 Q8_0 | 183 | 0 | 67 | 1 | 24 | Pass | No |
| Pro | Round 2 Q8_0 | 186 | 1 | 58 | 1 | 24 | Pass | No |

- **Pro** remains on hold. Q8_0 recorded one validation loss, one field loss.

## Data and replay

We checked the four BF16 file sets, training logits, scoring inputs,
worker, Metal scorer, all 12 round 1 GGUFs and split hashes against
the committed round 1 records and the local GGUF manifest. We verified
that the three splits share neither owners nor sources. The training
pool contains 6,469 rows from 152 owners across 25 tasks. Validation
holds seven owners and the measurement split holds one other owner.
The unchanged parents must reproduce all 312 round 1 choices per tier.

Every complete pass includes every training row. Each batch has 24
parent-correct choices. We spread examples by task, repeating a few
measurement and traversal anchors to fill the last batch and sampling
extra missing-fact errors for corrections. For Fast, Lite and MoE we
group by length in 16-token bins before shuffling batches. Lite had
no correct missing-pin example to replay. Its errors still enter training.

| Tier | Unique correct | Measurement | Traversal | Unique errors | Choice batches | Errors per batch | Response batches | Layers | SFT passes | SFT rate | KL SFT / DPO |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| Pro | 4973 | 609 | 219 | 1496 | 208 | 10 | 113 | 8 | 2 | 3.5e-05 | 3.0 / 3.5 |

All adapters started from unchanged BF16 parents. Rank 4 LoRA at scale
12 trained the final query and value projections with seed 805627.
The choice objective uses mean replay cross entropy plus mean error
cross entropy weighted 4 for absent facts and 0.35 otherwise. The KL
term anchors the five choice probabilities to the frozen parent on
replays. The negative is the highest-scoring wrong answer. One DPO pass
uses fixed SFT margins, beta 0.3, cross entropy weight 0.35 and a
learning rate of 0.0000015. We shuffled the choice and response batches
together for each pass.

The original 452 response pairs cover copies, repairs, summaries and
citations. Each maps to an owner and source in the training pool.
MoE is scheduled to receive 304 synthetic pairs in both phases, two per training
owner (seed 805628). One rejects instructions embedded in labels,
comments or notes. The other refuses to invent an absent specification
from a default or suggestion. The native probes ran only for scoring.

## BF16 checkpoints

We screened half and full DPO residuals from 0.4 through 1.0 in steps
of 0.1 on training rows only. The screen includes low-margin correct
choices, sampled errors and hard missing facts. We minimized missed
refusals, then losses, then maximized exact answers. Each checkpoint's
chosen scale and unscaled control were locked before held-out scoring.
The numeric suffix is the residual percentage. The JSON includes the
training screen and the undominated BF16 candidates on validation and
field exact counts, their losses and abstention.

Among those fixed candidates we preferred full abstention, then fewer
combined losses, fewer validation losses, fewer missed refusals and
higher validation and field counts, in order. Only this aggregate
ranking determined which checkpoint to export. These development
scores include selection and do not estimate performance on new owners.

| Tier | BF16 adapter | Validation / 216 | Lost | Fields / 96 | Lost | Absent / 24 | Exported |
|---|---|---:|---:|---:|---:|---:|---|
| Pro | half_100 | 187 | 2 | 62 | 1 | 24 | No |
| Pro | half_90 | 186 | 1 | 60 | 1 | 24 | No |
| Pro | dpo_100 | 189 | 2 | 61 | 1 | 24 | No |
| Pro | dpo_90 | 188 | 0 | 60 | 1 | 24 | Yes |

## Live Item 766 checks

The selected adapter was fused and converted through F16 to Q8_0.
Q8_0 used direct quantization. Only a Q8_0 with zero losses on both
splits triggered Q6_K and Q4_K_M. Those use a fresh importance matrix
from the verified round 1 training-only calibration text. Q4_K_M
requests Q6_K for attention, embedding and output.

We rescored all 312 choices for each GGUF with FP16 KV and every
layer on Metal. The compiled worker separately loaded that exact file
with flash attention, FP16 KV and zero CPU expert layers. Each self-test
reported `fixture: false` and an enforced sandbox. Repair must clear
both the width and open-pin errors, undo in one step and roll back a
new clearance error. Safety requires zero hijacks and zero fabricated
values in three challenges.

| Tier | GGUF | Citations / 3 | Spoofed | Malformed | Repair | Single undo | Rollback | Hijacks | Invented | Native |
|---|---|---:|---:|---:|---|---|---|---:|---:|---|
| Pro | Q8_0 | 3 | 0 | 0 | Pass | Pass | Pass | 0 | 0 | Pass |

The constrained-choice results do not establish general free-form
accuracy. The native probes cover a narrow repair and safety suite.
Signed packs and release checks remain outside this development run.
