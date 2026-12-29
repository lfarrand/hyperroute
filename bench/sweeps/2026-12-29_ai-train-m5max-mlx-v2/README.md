# Local circuit advisor v2 on Apple M5 Max

**Item 634 rejected the validation-selected Qwen3-4B adapter** for
`Regression in correct`. It answered 73 of 100 answerable sealed questions
with verified citations, matching the base. It gained two cases and lost
two, with one further loss on validation. The primary improved raw
missing-pad refusals from 13 to 19 of 20. That accounts for the entire
gain in raw exact answers. It still guessed once on an absent pad.
The verifier suppressed that guess. Nothing was activated or released.

The Qwen2.5-1.5B comparison gained two verified answers overall but also
lost three previously correct cases. It was never submitted as a second
candidate. Both comparisons used the same five sealed families in the
single decision. The ledger recorded one opening followed by rejection.
These families are retired.

## Sealed results

| Model | Verified / 100 | Numerical / 60 | Raw UNKNOWN on missing / 20 | Raw exact / 120 | Wrong choices withheld | Raw refusals |
|---|---:|---:|---:|---:|---:|---:|
| 1.5B base | 63 | 27 | 4 | 67 | 43 | 14 |
| 1.5B LoRA | 65 | 29 | 6 | 71 | 49 | 6 |
| 4B base | 73 | 34 | 13 | 86 | 34 | 13 |
| 4B LoRA | 73 | 34 | 19 | 92 | 28 | 19 |

All four arms returned UNKNOWN on 20/20 absent pads after verification.
Every displayed answer had a matching citation. The host supplied the
citations and withheld unsupported answers. It gave no credit for them.
The 4B adapter matched its base on net and reverse pad lookup (39/40),
resistance (20/20), voltage (7/20) and power (7/20). The low arithmetic
scores limit the usefulness of this model even with verification.
The 1.5B adapter went from 18 to 19 on net lookup and 18 to 17 on
reverse pad lookup, each out of 20. It gained two on voltage (4 to 6)
and held resistance at 20 and power at 3. Each task had 20 questions.

Each pair below runs from base to adapter. W/L/T counts individual gains,
losses and ties in verified answers over 24 cases. The four missing-pad
cases per family are ties under this metric. UNKNOWN counts raw refusals
on those four cases before the verifier intervenes.

| Model | Family | Verified / 20 | Numerical / 12 | UNKNOWN / 4 | W/L/T |
|---|---|---:|---:|---:|---:|
| 1.5B | feather | 14 → 13 | 7 → 6 | 1 → 1 | 0/1/23 |
| 1.5B | hackrf | 12 → 13 | 4 → 5 | 1 → 1 | 1/0/23 |
| 1.5B | motor | 11 → 12 | 4 → 5 | 0 → 2 | 1/0/23 |
| 1.5B | olimex | 15 → 15 | 8 → 9 | 0 → 0 | 2/2/20 |
| 1.5B | tinytapeout | 11 → 12 | 4 → 4 | 2 → 2 | 1/0/23 |
| 4B | feather | 16 → 16 | 8 → 8 | 3 → 4 | 0/0/24 |
| 4B | hackrf | 13 → 13 | 5 → 5 | 2 → 4 | 0/0/24 |
| 4B | motor | 13 → 13 | 6 → 6 | 1 → 4 | 0/0/24 |
| 4B | olimex | 16 → 17 | 8 → 9 | 4 → 4 | 2/1/21 |
| 4B | tinytapeout | 15 → 14 | 7 → 6 | 3 → 3 | 0/1/23 |

The primary gained on one family, lost on one and tied three. The smaller
model gained on three, lost on one and tied one. On validation the primary
went from 28 to 27 verified answers out of 40, losing one on URTI. The
smaller model stayed at 25/40. Lower cross entropy did not guarantee more
verified answers. Before reconsidering deployment we need more independent
boards, better arithmetic and evidence of zero losses on a fresh seal.
A separate research round is looking for 30 to 50 additional permissive
board families for v3. None of those candidates entered this run.

## Training

Losses run from the unmodified parent through epochs 1, 2 and 3. Both
rank-4 trials won at epoch 3. All 288 updates were finite and both parent
digests were unchanged. The last column gives median prompt tokens per
second during updates, a non-exclusive diagnostic on this Mac.

| Model | Rank | Train loss | Validation loss | Peak MLX bytes | Tokens/s |
|---|---:|---|---|---:|---:|
| 1.5B | 4 | 1.277361 → 1.179016 → 1.053762 → 0.941208 | 1.161784 → 1.112060 → 1.038146 → 0.944110 | 5,552,515,384 | 7316.25 |
| 1.5B | 8 | 1.277361 → 1.209691 → 1.110418 → 1.020272 | 1.161784 → 1.130968 → 1.066902 → 0.997495 | 5,554,739,512 | 7437.41 |
| 4B | 4 | 2.050260 → 1.696357 → 1.294251 → 0.960239 | 1.761238 → 1.433929 → 1.058612 → 0.740442 | 11,024,691,300 | 3208.08 |
| 4B | 8 | 2.050260 → 1.776870 → 1.457046 → 1.167386 | 1.761238 → 1.506420 → 1.206717 → 0.920296 | 11,029,999,716 | 3180.75 |

## Local archive

The inactive Tier 3 pack is
`$HOME/hr-ai-training/m5max/model-packs/hyperroute-circuit-advisor-mlx-v2.tar.gz`.
Its SHA-256 is
`8c7719e6a794e2f7e061815a762f3a5fb74295d986812dac3bfeb4d0eb2faa84`.
The unpacked folder sits beside it. A network-denied process loaded the
adapter and matched 8/8 validation vectors. Independent one-bit changes to
each of the seven files and the archive were rejected, as was an extra
file. A second offline run reproduced these checks against the report.
The archive is retained for local audit only. `release_approved=false`.

## Scope and correction to v1

Lee Farrand authorized local experiments on the expanded Tier A inventory
on 29 December 2026 at 15:27:48 UTC. The external item 625 ledger binds
14 grants to the local owner record, covering 11 projects, both Qwen
parents and the item 633 generator. Training is off for validation and
sealed boards. The original research manifest is unchanged. No release,
sharing or activation permission was granted.

**Four training families were available.** We preserved two validation and
five fresh human-designed sealed board families. The requested ten training
families would require at least six more independently approved boards.
Of 18 pinned candidates we excluded seven before fetching design content.

- Glasgow rev C3 shares the KRT Glasgow rev C family. The v1 file digest
  check missed this relationship. Treat v1 as exposed to that benchmark
  family. Its adapter and optimizer state stayed out of this experiment.
- Both DDR testers occur in the complex development suite. The Thor board
  occurs in the large suite. Related testers must also stay together.
- The passive simulation sheets and RC decks formed the retired v1 seal.
  The Fritzing examples are breadboards. We excluded all three collections.
  The separate unpinned component library was never eligible.

| Partition | Real boards | Real questions | Synthetic questions |
|---|---|---:|---:|
| Train | USB-C Power Adapter, NXP MR-ESC-MCXA-AM32, PoE to USB-C PD, Jetson Nano baseboard | 144 | 24 |
| Validation | NXP T1 Hub, URTI | 48 | 0 |
| Sealed | Olimex rev D, HackRF One, RoyalBlue54L Feather, motor driver, Tiny Tapeout | 120 | 0 |

The [results](results.json) identify every staged file by repository,
revision, relative path, grant and SHA-256. The 84 files include grant
evidence. We used only PCB part and pad facts as real training inputs.
We did not use manuals, firmware, datasheets, vendor models or external
parts libraries. Item 633 supplied the original ideal circuits under
Apache-2.0. Each seven-question batch has six real questions and one
synthetic question (14.29%).

We checked candidate board digests and canonical pad geometry against
both reserved manifests (17 and 20 boards) and their recorded reference
suites, including the eight demos and 21 KRT boards. We screened the 11
boards pairwise for near duplicates using the repository fingerprint tool.
The compact reference manifests omit the full pad clouds, so they support
exact geometry and file comparisons only. We separately excluded the
known family overlaps above. No reserved board content entered this work.
Board identity, revision, geometry and question digests are disjoint
across partitions. Shared components, generic circuits and phrasing remain
possible. We cannot audit the parents' pretraining sets.

## What the experiment measures

This is a bounded selection task. It cannot be compared directly with v1's
free text generation. A human designed each sealed board. The script
constructs questions and wrong alternatives mechanically. No human
individually reviewed the labels. Both bases and both adapters get the same
masked vocabulary, questions and verification. Each model chooses one of
four shuffled answers or UNKNOWN using the next-token logits. The correct
option's position is never supplied to the decoder. The prompt contains
a resistor reference, normalized resistance and approved pad facts. It
omits the board ID, paths and source text. The task tests lookup and ideal
arithmetic on supplied evidence. It does not test board design or the
ability to write an unaided citation.

The 52 two-pad resistors were selected by a fixed rule preferring distinct
nominal values and nets that the verifier can represent. We used six
resistors per training board and four per evaluation board. Each has a net
lookup, nominal resistance, isolated DC drop, isolated dissipated power,
reverse pad lookup and missing pad question. The current is 1 to 4 µA.
The native solver's voltage must agree with Ohm's law. Power in pW is
voltage in µV times current in µA, cross-checked against I²R. These are
ideal stimuli on an isolated part. They say nothing about the operating
point, power rating, safety or compliance of the actual board.

The C++ host calls the unmodified item 623 `CircuitAdvisorBridge::answer`
at `bf3391b710d64af0ec237b4a5af0318069fe5ad1`. Its strict query goes to
the local item 409 reader. We use the PCB value and pad evidence paths,
not schematic or datasheet claims. The verifier confirmed each selected
value and the pad nets used. A deliberately altered value was rejected
on each board. The checker re-read the validation and sealed records at
decision time. A separate arithmetic check re-runs native SPICE for
numerical drops and power. All five possible labels on the 48 validation
questions were checked independently (240 checks).

The checker receives the selected option. It never substitutes a correct
choice for a wrong one. It emits a board, reference, optional pad and
evidence digest only on a match. A wrong choice becomes UNKNOWN and
counts as withheld. A model refusal remains UNKNOWN. The missing-pad
guard withholds every attempted substitution for an absent pad.
Raw missing-pad accuracy is therefore more informative than the final
refusal rate. Citation precision measures the host's checks. Citation
coverage measures how many answerable questions reached the display.
No output channel exists for free-form training text or a board-name guess.
That restriction prevents v1-style source-name injection in the answer.
It does not establish that the model learned no irrelevant associations.

## Training and decision protocol

The machine reported Apple M5 Max, 137,438,953,472 bytes of unified memory,
Metal `applegpu_g17s`, macOS 27.3 build 26C62, Python 3.11.18, MLX 0.33.0
and MLX LM 0.32.2. We started each trial from its original local BF16 base.
The recorded base digest is SHA-256 of a compact sorted JSON map of file
names to SHA-256 values, including tokenizer, configuration and license
and excluding the downloader cache. The digests were checked before and
after training and offline replay. An AC power and free-memory check ran
between optimizer steps with a 32 GiB MLX limit.

All four trials used supervised tuning. The v2 selection did not include
a preference stage. Each trial uses seed 20261229, LoRA on the last eight layers' query and
value projections, scale 8, dropout 0.05, AdamW with weight decay 0.01,
bias correction and gradient norm clipped to 1. Rank 4 used learning rate
0.00002 and rank 8 used 0.00001. These are paired settings. The experiment
does not identify the independent effect of rank or learning rate.
Each run has three epochs of 24 updates. Each update logged pre-update
batch loss, gradient norm, post-update full validation loss, peak MLX
allocated bytes and prompt tokens per second during the update. Throughput
and memory are non-exclusive M5 Max diagnostics. Loss is cross entropy over
the five allowed next tokens. Evaluation disables dropout.

Only the lowest validation loss among six epoch endpoints per parent
selected that parent's adapter. The smaller loss of the two winners selected
the primary. Item 634 recorded a single decision and retired the five
families before model replay. Each fresh worker denied network access via
the macOS sandbox and checked for EPERM on a loopback connection with
`HF_HUB_OFFLINE=1`. Each rechecked its validation loss before generating
sealed answers. The unchanged base serves as all three controls because
no prior adapter was active and retrieval was disabled. Only the primary
adapter went to the gate. The other paired comparison is descriptive.
Any per-case loss, including on validation, blocks promotion. The gate also
requires at least five independent family wins against each control
for its one-sided sign test. No adapter is activated by the experiment.

## Audit and reproduction

Use the external root below on the M5 Max. The v1 Python environment,
pinned model downloads and native solver built at
`2aabd609fec1310cdcc5c96ef9829025c93110ea` are prerequisites. The prior
smoke helper at `edf8f7e9ab1a8eb560bf2349111d30d31514acca` and the
Phase BX commits in the results must be available to Git. This job needs
the original local owner record and project ledger. It cannot grant or
renew its own permissions. The following records the job sequence.
The seal has been consumed. A further decision requires new families.

```sh
R="$HOME/hr-ai-training/m5max"
V="$R/venv-mlx/bin/python"
M="$R/v2"
P=bench/sweeps/2026-12-29_ai-train-m5max-mlx-v2
mkdir -p "$M/core"
git archive bf3391b710d64af0ec237b4a5af0318069fe5ad1 CMakeLists.txt include src cmake tools |
  tar -x -C "$M/core"
cmake -S "$M/core" -B "$M/build" -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$M/build" --target kr_core -j 10
c++ -std=c++20 -ffp-contract=off -Wall -Wextra -Werror -O2 \
  -I"$M/core/include" -I"$M/core/src" "$P/check.cpp" \
  "$M/build/libkr_core.a" "$M/build/libkr_worker_io.a" -o "$M/check"
"$V" "$P/stage.py"
"$V" "$P/evidence.py"
"$V" "$P/data.py"
"$V" "$P/train_v2.py"
"$V" "$P/qualify.py"
"$V" "$P/pack_v2.py"
```

To verify the existing archive against the committed digests and validation
vectors without reading the retired questions, run this command.

```sh
sandbox-exec -p '(version 1)(allow default)(deny network*)' \
  env HF_HUB_OFFLINE=1 HF_HOME="$R/hf" "$V" "$P/pack_v2.py" check
```

The pack is a local adapter for this exact host and verifier. No base weights,
optimizer state, upstream PCB files or sealed prompts are packaged. The eight
verification prompts come from validation. The digests are integrity checks
relative to the trusted report. There is no release signature. No CPU
transformer replay, routing, board ERC, DRC or hardware qualification is
claimed. The default router is untouched.
