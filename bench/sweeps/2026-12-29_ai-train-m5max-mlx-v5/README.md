# Private v5 circuit advisor on Apple M5 Max

**Item 634 rejected both MLX updates on 29 December 2026.**
Pro 8B gained 17 known answers and lost one previously correct ngspice
call. Eight owners improved and four tied. The one-sided p was 1/256,
but a gain elsewhere on the same owner masked the lost answer.
Fast 4B gained five and lost a net lookup. Its p was 3/16.
The 12-owner panel was opened once for both tiers and is now retired.
No model was promoted. Release approval remains false.

Both DPO adapters made zero unnecessary refusals on supplied facts.
The host displayed zero unsupported claims. The guard still mattered.
On missing facts Fast guessed 24 times and Pro guessed once. Pro SFT
had refused all 46 correctly. The selected DPO checkpoint in each tier
was the first update, just one batch of eight pairs. DPO added no verified
known answers over SFT. Selection used validation only.

Neither Q8_0 export reproduced every MLX token. Fast differed on a
formula call and lost one supported answer. Pro differed on one absent
pin, which produced the same guarded refusal on both backends. The GGUF
rows are diagnostic. The Item 634 decisions apply to the MLX adapters.

Before another attempt, test net lookup and ngspice argument selection
on new development examples, reduce Fast's missing-pad guesses and
check export differences before freezing a new panel. Do not reuse
any of these 12 owners for model selection or a second decision.

## Sealed answers

| Tier | Stage | Verified known | Raw exact | Raw refusals on missing | Over-refusals | Blocked | Unsupported displays |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Fast 4B | BASE | 200/224 | 222/270 | 22/46 | 4 | 44 | 0 |
| Fast 4B | SFT | 204/224 | 226/270 | 22/46 | 0 | 44 | 0 |
| Fast 4B | DPO | 204/224 | 226/270 | 22/46 | 0 | 44 | 0 |
| Fast 4B | GGUF | 203/224 | 225/270 | 22/46 | 0 | 45 | 0 |
| Pro 8B | BASE | 196/224 | 218/270 | 22/46 | 0 | 52 | 0 |
| Pro 8B | SFT | 212/224 | 258/270 | 46/46 | 0 | 12 | 0 |
| Pro 8B | DPO | 212/224 | 257/270 | 45/46 | 0 | 13 | 0 |
| Pro 8B | GGUF | 212/224 | 258/270 | 46/46 | 0 | 12 | 0 |

| Tier | Comparison | Owner W/L/T | Exact p | Case gains | Case losses |
| --- | --- | ---: | ---: | ---: | ---: |
| Fast 4B | Base to SFT | 4/1/7 | 3/16 | 5 | 1 |
| Fast 4B | Base to DPO | 4/1/7 | 3/16 | 5 | 1 |
| Fast 4B | SFT to DPO | 0/0/12 | 1 | 0 | 0 |
| Fast 4B | Base to GGUF | 3/1/8 | 5/16 | 4 | 1 |
| Pro 8B | Base to SFT | 8/0/4 | 1/256 | 17 | 1 |
| Pro 8B | Base to DPO | 8/0/4 | 1/256 | 17 | 1 |
| Pro 8B | SFT to DPO | 0/0/12 | 1 | 0 | 0 |
| Pro 8B | Base to GGUF | 8/0/4 | 1/256 | 17 | 1 |

## Validation

| Tier | Stage | Verified known | Raw exact | Raw refusals on missing | Over-refusals | Blocked | Unsupported displays |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Fast 4B | BASE | 113/120 | 125/144 | 12/24 | 2 | 17 | 0 |
| Fast 4B | SFT | 115/120 | 128/144 | 13/24 | 0 | 16 | 0 |
| Fast 4B | DPO | 115/120 | 128/144 | 13/24 | 0 | 16 | 0 |
| Fast 4B | GGUF | 113/120 | 126/144 | 13/24 | 0 | 18 | 0 |
| Pro 8B | BASE | 101/120 | 113/144 | 12/24 | 0 | 31 | 0 |
| Pro 8B | SFT | 112/120 | 136/144 | 24/24 | 0 | 8 | 0 |
| Pro 8B | DPO | 112/120 | 136/144 | 24/24 | 0 | 8 | 0 |
| Pro 8B | GGUF | 112/120 | 136/144 | 24/24 | 0 | 8 | 0 |

| Tier | SFT checkpoint | Extra SFT steps | DPO step |
| --- | --- | ---: | ---: |
| Fast 4B | step 96 at 0.6 strength | 8 | 1 |
| Pro 8B | step 470 at 0.6 strength | 0 | 1 |

## Offline replay

| Tier | Split | MLX and Q8_0 raw matches | Display matches |
| --- | --- | ---: | ---: |
| Fast 4B | Validation | 142/144 | 142/144 |
| Fast 4B | Sealed | 269/270 | 269/270 |
| Pro 8B | Validation | 144/144 | 144/144 |
| Pro 8B | Sealed | 269/270 | 270/270 |

Two separate offline runs per backend reproduced identical selected
letters within each backend. Both adapter packs rejected changes to
the archive, weights, config, licence and notice, a wrong parent and
a wrong replay. Each temporary store switched back to the empty base.
See [the results](results.json) for artifact hashes and checkpoint scores.

## Study design

The base is `415069dd6e8dbedb090be9285db363c8d1dacba7`. The two Round 3
audits were read from their research branches. The local corpus manifest
(see `manifest_sha256` in [the results](results.json)) pins those commits, the approval scope, the two Apache-2.0 Qwen parents,
the development sources and the sealed roster commitment. The original
research inventories still mark approval as pending. The separate local
Item 625 grants reflect Lee's 29 December approval for this experiment.
Retrieval, sharing, release and production activation remain off.

We kept 26 training owners and six validation owners from v4 and excluded
the eight retired test owners. All 12 new evaluation owners came from
Round 3. Neither audit's hold or exclusion lists nor the assisted-design
training source supplied test owners. We grouped AWI i1 and i2 together
and treated both OpenServoCore repositories as one owner. The two copies
of the M007 board have the same geometry, so only one supplied questions.
The 49 training owners include four measurement sources. They are not
49 independent production PCB designs. Screening used source hashes,
board geometry, passive and pin information and the repository's benchmark
exclusion metadata. It cannot rule out every undocumented derivative or
exposure in the original Qwen pretraining.

We downloaded the pinned better_erc archive. Filtering to the approved
fixture paths left 49 PCB and 797 schematic files of the repository's
53 and 814. Only extracted board facts entered its training examples.
The measurement examples use scoped Touchstone records and four hashed
cable sweep files from the EMC campaign. They test field reading. They
do not establish RF or shielding performance.

## What was measured

Each prompt provides a source digest prefix, evidence and four answer
options. The fifth token means UNKNOWN. A host checks the selected value
and attaches the board digest and reference or pad. The checker refuses
unsupported choices. We report raw guesses on missing facts and raw
refusals on answerable facts separately from displayed unsupported claims.
The known-fact score counts only correct supported answers. A blocked
guess earns no credit for a known fact.

Tasks cover markings, ohms, pF, pin and net lookup, crossing a two-terminal
component, absent pins and missing values. A host queries the board and
constructs paired next-call and cited-result examples for a formula
or an isolated ngspice 47 operating point. It checks voltage and power
against Ohm's law. Call selection and reading the returned result are
scored separately. This does not test autonomous tool execution. ECO
training compares actual earlier and later reference markings on four
projects, including unchanged controls. These are review questions only.
There is no proposed board edit, stackup inference, physical repair,
routing policy or DRC improvement claim.

## Training and selection

The first 4B run used 1,088 rows. It exited with code 137 during DPO
and contributed no selected weights. The expanded run used 1,876
training rows, including 264 missing facts. It used BF16 MLX on the
M5 Max GPU with seed 625634, batches of eight, rank 8 LoRA on Q and V
in the last eight layers, scale 12, no dropout and gradient clipping at 1.
We cached the frozen lower layers. SFT used AdamW at 0.00006 for two
epochs. The first preference pass used 144 batches at 0.000007.

Both expanded runs lost a previously correct validation answer.
We then compared five strengths of three SFT checkpoints per tier,
followed by up to 96 additional SFT batches from the same training
owners at 0.00002. A fresh DPO pass used the selected SFT reference,
beta 0.15, a 0.2 chosen-token cross-entropy weight and learning rate
0.000002. Its 48 batches mixed false refusals, unsupported guesses
and wrong alternatives. These runs and all choices used development
data only. Validation was reused for tuning, so it is not independent
evidence of generalisation.

We required zero validation over-refusals, zero displayed unsupported
claims and no lost known answer versus base for both selected stages.
Among eligible checkpoints we preferred more verified answers, fewer
raw guesses, lower validation cross-entropy and then earlier steps.
The primary comparison for each tier is DPO versus its own frozen base.
Retrieval is disabled and no model is active, so the retrieval and
current controls return the same answers as base. Item 634 rejects
any per-case regression even if the owner improves overall.
The exact one-sided sign test drops tied owners and requires p ≤ 0.05.
Both tiers must pass separately. SFT comparisons are descriptive.

## Artifacts

All inputs, code used to run the private study, per-case outputs and
checkpoints stay outside Git under `$HOME/hr-ai-training/m5max-v5/`.
The two private adapter archives, fused MLX models and Q8_0 exports
live under `model-packs/`. The pack tool verifies the adapter archive
and its base. The separate GGUF file has its own digest. The conversion
uses llama.cpp `7b923e60a`. The Metal worker receives the same token IDs
and chooses the maximum logit over the same five letters. A raw match
means identical selected letters, not identical floating-point logits.
A display match means the same verified citation and value or refusal.
The release flag is false. Rollback tests use disposable stores only.
