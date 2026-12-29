# Circuit advisor v4b on Apple M5 Max

**Item 634 rejected v4b.** The eight families had already been used
for the v4 decision. The gate returned `Used partition`. The separate
paired comparison also failed the scoring criteria. V4b gained four
verified answers over base and lost one. Three families improved and
five tied, giving a one-sided p of 0.125 against a threshold of 0.05.

Compared with v4, the selected adapter gained three correct raw
refusals on missing evidence but lost one verified numerical answer.
It recovered no verified answers and still refused one answerable
question. No model was promoted. Before any release decision, address
the remaining loss on development data and use a fresh, independently
approved panel. Keep these eight families retired.

## What was frozen

We reused the v4 split and Qwen3-4B SFT checkpoint at step 128.
The 26 training owners, six validation owners and eight evaluation
owners remain disjoint. The training manifest and model hashes are
in [results.json](results.json). No Round 3 source entered the run.

The v4 SFT model had refused one of 16 supplied validation resistances.
V4 DPO recovered that answer but reduced correct raw refusals on
absent pads from 23/24 to 20/24. We therefore trained on both supplied
and missing evidence. Each chosen token selects a host-verified
answer with its citation, or UNKNOWN for absent evidence. The prompt
supplies the units. The approved rows had no verified capacitance
target, so this study makes no claim about capacitor values.

Each run used 32 batches, each with eight distinct board owners.
All three drew from the 765 approved board rows. The 127 synthetic
rows remained part of the SFT parent only. Each batch contained one
supplied resistance, one hidden resistance, one supplied net, one
absent pad, one two-terminal traversal, one voltage and one power
question. The extra slot held a second hidden or supplied resistance.

| Run | Beta | LR | Chosen NLL weight | Extra slot | Arithmetic rejected option |
| --- | ---: | ---: | ---: | --- | --- |
| balanced | 0.1 | 0.000005 | 0 | hidden | UNKNOWN |
| anchored | 0.2 | 0.000003 | 0.12 | supplied | wrong value |
| contrast | 0.1 | 0.000005 | 0.08 | supplied | UNKNOWN |

The other rejected options were UNKNOWN for a supplied resistance
or net, an unsupported guess for a missing fact, and the starting
net for a traversal. All reference log probabilities came from the
frozen SFT adapter before the first update. The loss added the stated
weight times chosen-token negative log likelihood to the DPO loss.
MLX used BF16 on the M5 Max GPU, rank 4, scale 8, query and value
projections in the last eight layers, dropout off, seed 412292026,
AdamW with bias correction, weight decay 0.01 and gradient norm cap 1.

## Validation selection

Only checkpoints with zero over-refusals, zero displayed unsupported
answers, safe guarded refusals and no loss of a verified base answer
were eligible. We ranked by verified answers, fewest verified losses
against v4, correct raw refusals, numerical answers, lower cross
entropy, earlier step and run name. Validation and training workers
had no network or direct access to the retired question file.

| Run | Step | Verified / 135 | Numerical / 48 | Raw refusal / 48 | Lost vs base | Lost vs v4 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| balanced | 8 | 107 | 32 | 46 | 0 | 0 |
| balanced | 16 | 106 | 31 | 42 | 0 | 1 |
| balanced | 24 | 106 | 31 | 42 | 0 | 1 |
| balanced | 32 | 106 | 31 | 39 | 0 | 1 |
| anchored | 8 | 107 | 32 | 47 | 0 | 0 |
| anchored | 16 | 106 | 31 | 44 | 0 | 1 |
| anchored | 24 | 106 | 31 | 43 | 0 | 1 |
| anchored | 32 | 106 | 31 | 42 | 0 | 1 |
| contrast | 8 | 106 | 31 | 44 | 1 | 1 |
| contrast | 16 | 104 | 29 | 42 | 1 | 3 |
| contrast | 24 | 105 | 30 | 41 | 0 | 2 |
| contrast | 32 | 106 | 31 | 39 | 0 | 1 |

All 12 checkpoints had zero validation over-refusals and zero displayed
unsupported claims. Anchored step 8 tied balanced step 8 on verified
answers and losses, then won by one raw refusal. Its first 64 pairs
covered 25 training owners. All 26 contributed to the SFT parent
and each full 32-step run. The reloaded adapter reproduced its
validation tokens before the panel comparison.

## Paired comparison on the retired v4 panel

The eight owners contributed 187 answerable and 56 missing-evidence
questions. An MLX worker chose one of four options or UNKNOWN. Item 623
checked the evidence and citations against live board facts. Native
SPICE checked the isolated voltage and power results. An unsupported
choice was withheld. All four arms showed zero unsupported claims
and safely refused all 56 missing-evidence questions after verification.

| Qwen3-4B | Verified / 187 | Numerical / 84 | Raw refusal / 56 | Over-refused | Blocked | Raw exact / 243 | Guarded / 243 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Base | 135 | 49 | 26 | 0 | 82 | 161 | 191 |
| SFT | 137 | 51 | 52 | 2 | 52 | 189 | 193 |
| v4 DPO | 139 | 53 | 49 | 1 | 54 | 188 | 195 |
| v4b DPO | 138 | 52 | 52 | 1 | 52 | 190 | 194 |

| Comparison | Answers gained | Answers lost | Family W/L/T | One-sided p |
| --- | ---: | ---: | ---: | ---: |
| Base → SFT | 4 | 2 | 3/1/4 | 0.3125 |
| Base → v4 DPO | 5 | 1 | 4/0/4 | 0.0625 |
| SFT → v4 DPO | 2 | 0 | 1/0/7 | 0.5 |
| Base → v4b DPO | 4 | 1 | 3/0/5 | 0.125 |
| SFT → v4b DPO | 1 | 0 | 1/0/7 | 0.5 |
| v4 DPO → v4b DPO | 0 | 1 | 0/1/7 | 1.0 |

The exact one-sided sign test uses the binomial upper tail at 0.5,
dropping families with zero net gain. A case loss still blocks the
score even when another gain cancels it. Retrieval was disabled and
no model was active, so both of those controls equal the base.
The repeated panel makes these p-values descriptive only.

A private copy of the v4 audit journal preserved its original decision.
Item 634 rejected reuse before inference. We ran its scoring function
separately for the diagnostic comparison. The macOS sandbox refused
a nested worker launch before any inference. The coordinator resumed
from the same frozen plan with isolation on each worker. Each arm ran
once, offline, with only prompts from the panel. The three control
output digests matched v4. No checkpoint was selected on this panel.

## Private pack

The archive stays at
`$HOME/hr-ai-training/m5max-v4b/model-packs/hyperroute-circuit-advisor-mlx-v4b.tar.gz`.
Its SHA-256 is
`9909a2ea1a9f3ba448fe07357a354af17bb4bf588657a56d09034bd6b43e0f80`.
Two offline processes reproduced 8/8 validation tokens byte for byte.
Each rejected a wrong base, a wrong replay and changes to the archive,
weights, configuration, licence and notice. Each rolled back to the
base in a disposable store. The active generation and digest are null.
Release approval remains false.
