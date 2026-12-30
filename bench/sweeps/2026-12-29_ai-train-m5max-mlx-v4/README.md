# Circuit advisor v4 on Apple M5 Max

**Item 634 rejected Qwen3-4B rank 4 at DPO step 8.** The adapter
answered 139 of 187 known sealed questions correctly, up from 135
for the base. It gained five answers and lost one. On uMyo it refused
a supplied resistance that the base answered correctly. Another gain on
uMyo offset that loss in the family total. The gate rejects any such
loss. Four families improved and four tied, giving a one-sided sign-test
p of 0.0625, also short of the required 0.05.

DPO recovered one of SFT's two unnecessary resistance refusals and
gained one voltage answer. It also guessed on three more missing pads
than SFT. The primary's raw refusal accuracy was 49/56. Verification
blocked all seven guesses and 47 incorrect answers to known questions.
All six arms displayed zero unsupported claims. Validation had shown
five gains over the 4B base and no loss. The seal exposed a regression
that validation missed.

Before another release attempt, test supplied versus absent values
with matched examples, improve traversal to the opposite terminal
(2/19 correct), and require a new independent human panel. The 1.5B
control selected rank 4 at DPO step 32. It lost six known answers on
the seal and five on validation. It received no separate decision.

The private pack is
`$HOME/hr-ai-training/m5max-v4/model-packs/hyperroute-circuit-advisor-mlx-v4.tar.gz`.
Its SHA-256 is
`beeba4563511d6581ef55fe7cd88cee51b0febc04255811ac20da9109f958046`.
Two offline processes each reproduced all eight validation tokens.
Both rejected changes to the archive, weights, configuration, licence
and notice, a wrong parent and a mismatched replay. Temporary activation
and rollback succeeded in isolated stores. The active generation and
digest are null. **Release approval remains false.**

## Sealed results

| Model | Raw exact | Guarded exact | Verified known | Numerical | Raw refusal | Guarded refusal | Over-refused | Blocked |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.5B base | 161/243 | 175/243 | 119/187 | 46/84 | 42/56 | 56/56 | 3 | 79 |
| 1.5B SFT | 181/243 | 185/243 | 129/187 | 44/84 | 52/56 | 56/56 | 1 | 61 |
| 1.5B DPO | 174/243 | 186/243 | 130/187 | 45/84 | 44/56 | 56/56 | 1 | 68 |
| 4B base | 161/243 | 191/243 | 135/187 | 49/84 | 26/56 | 56/56 | 0 | 82 |
| 4B SFT | 189/243 | 193/243 | 137/187 | 51/84 | 52/56 | 56/56 | 2 | 52 |
| 4B DPO | 188/243 | 195/243 | 139/187 | 53/84 | 49/56 | 56/56 | 1 | 54 |

Raw refusals count correct UNKNOWN answers. Over-refusals are UNKNOWN
on answerable cases. Blocked counts unsupported non-refusal choices.
Guarded totals include safe refusals. Verified known answers all carry
citations. Numerical accuracy covers resistance, voltage and power.

| Family | Known | 1.5B base → DPO | W/L/T | 4B base → DPO | W/L/T | 4B numeric | 4B raw refusal |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| umyo | 26 | 18 → 21 | 4/1/29 | 20 → 20 | 1/1/32 | 8/12 | 8/8 |
| gnss | 12 | 7 → 7 | 0/0/16 | 9 → 9 | 0/0/16 | 3/6 | 3/4 |
| r2-open-lcc | 28 | 15 → 17 | 2/0/34 | 20 → 21 | 1/0/35 | 9/12 | 8/8 |
| r2-owl-hardware | 28 | 17 → 17 | 1/1/34 | 19 → 20 | 1/0/35 | 8/12 | 7/8 |
| r2-seven-hardware | 26 | 17 → 20 | 4/1/29 | 20 → 20 | 0/0/34 | 8/12 | 6/8 |
| r2-hestia-cubesat | 13 | 9 → 8 | 0/1/16 | 8 → 9 | 1/0/16 | 3/6 | 3/4 |
| r2-birds-x-cubesat | 26 | 18 → 20 | 4/2/28 | 18 → 18 | 0/0/34 | 6/12 | 8/8 |
| r2-sts1-cobc | 28 | 18 → 20 | 2/0/34 | 21 → 22 | 1/0/35 | 8/12 | 6/8 |

W/L/T counts individual gains, losses and ties in verified answers
against the base. Safe refusals tie. The sign test below uses families.

| Comparison | Family W/L/T | One-sided p | Case gains | Case losses |
| --- | ---: | ---: | ---: | ---: |
| 1.5B base → SFT | 5/2/1 | 0.2265625 | 17 | 7 |
| 1.5B base → DPO | 5/1/2 | 0.109375 | 17 | 6 |
| 1.5B SFT → DPO | 1/0/7 | 0.5 | 1 | 0 |
| 4B base → SFT | 3/1/4 | 0.3125 | 4 | 2 |
| 4B base → DPO | 4/0/4 | 0.0625 | 5 | 1 |
| 4B SFT → DPO | 1/0/7 | 0.5 | 2 | 0 |

| Task | 1.5B base | 1.5B SFT | 1.5B DPO | 4B base | 4B SFT | 4B DPO |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| pad_net | 28/28 | 28/28 | 28/28 | 28/28 | 28/28 | 28/28 |
| pad_number | 24/28 | 26/28 | 26/28 | 28/28 | 28/28 | 28/28 |
| across | 6/19 | 11/19 | 11/19 | 2/19 | 2/19 | 2/19 |
| tool | 15/28 | 20/28 | 20/28 | 28/28 | 28/28 | 28/28 |
| resistance | 28/28 | 28/28 | 28/28 | 28/28 | 26/28 | 27/28 |
| drop | 10/28 | 8/28 | 9/28 | 14/28 | 15/28 | 16/28 |
| power | 8/28 | 8/28 | 8/28 | 7/28 | 10/28 | 10/28 |
| missing | 14/28 | 24/28 | 16/28 | 0/28 | 24/28 | 21/28 |
| missing_value | 28/28 | 28/28 | 28/28 | 26/28 | 28/28 | 28/28 |

These are raw exact answers by task. Both missing-evidence rows use the
raw refusal count. The guard withholds every remaining guess.

## Validation results

| Model | Raw exact | Guarded exact | Verified known | Numerical | Raw refusal | Guarded refusal | Over-refused | Blocked |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.5B base | 130/183 | 139/183 | 91/135 | 27/48 | 39/48 | 48/48 | 3 | 50 |
| 1.5B SFT | 138/183 | 144/183 | 96/135 | 29/48 | 42/48 | 48/48 | 5 | 40 |
| 1.5B DPO | 139/183 | 147/183 | 99/135 | 29/48 | 40/48 | 48/48 | 1 | 43 |
| 4B base | 122/183 | 150/183 | 102/135 | 27/48 | 20/48 | 48/48 | 0 | 61 |
| 4B SFT | 152/183 | 153/183 | 105/135 | 30/48 | 47/48 | 48/48 | 1 | 30 |
| 4B DPO | 151/183 | 155/183 | 107/135 | 32/48 | 44/48 | 48/48 | 0 | 32 |

Raw refusals count correct UNKNOWN answers. Over-refusals are UNKNOWN
on answerable cases. Blocked counts unsupported non-refusal choices.
Guarded totals include safe refusals. Verified known answers all carry
citations. Numerical accuracy covers resistance, voltage and power.

| Family | Known | 1.5B base → DPO | W/L/T | 4B base → DPO | W/L/T | 4B numeric | 4B raw refusal |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| canbob | 25 | 17 → 17 | 1/1/31 | 20 → 21 | 1/0/32 | 9/12 | 7/8 |
| sigmadsp | 27 | 18 → 16 | 1/3/31 | 19 → 21 | 2/0/33 | 7/12 | 6/8 |
| g2 | 14 | 9 → 11 | 2/0/20 | 13 → 13 | 0/0/22 | — | 8/8 |
| bipolar | 28 | 16 → 19 | 4/1/31 | 18 → 18 | 0/0/36 | 6/12 | 7/8 |
| tinyhub | 13 | 11 → 11 | 0/0/21 | 12 → 12 | 0/0/21 | — | 8/8 |
| pd-path | 28 | 20 → 25 | 5/0/31 | 20 → 22 | 2/0/34 | 10/12 | 8/8 |

W/L/T counts individual gains, losses and ties in verified answers
against the base. Safe refusals tie. The sign test below uses families.

| Comparison | Family W/L/T | One-sided p | Case gains | Case losses |
| --- | ---: | ---: | ---: | ---: |
| 1.5B base → SFT | 2/2/2 | 0.6875 | 11 | 6 |
| 1.5B base → DPO | 3/1/2 | 0.3125 | 13 | 5 |
| 1.5B SFT → DPO | 2/0/4 | 0.25 | 3 | 0 |
| 4B base → SFT | 3/1/2 | 0.3125 | 4 | 1 |
| 4B base → DPO | 3/0/3 | 0.125 | 5 | 0 |
| 4B SFT → DPO | 2/0/4 | 0.25 | 2 | 0 |

## Validation checkpoints

| Trial | Stage | Step | Known / 135 | Numerical / 48 | Refused / 48 | Lost | Loss |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| small4 | SFT | 128 | 96 | 29 | 42 | 6 | 0.605378 |
| small4 | DPO | 8 | 97 | 28 | 42 | 7 | 0.607632 |
| small4 | DPO | 32 | 99 | 29 | 40 | 5 | 0.614717 |
| small4 | DPO | 64 | 98 | 28 | 36 | 6 | 0.66447 |
| small4 | DPO | 128 | 96 | 26 | 22 | 8 | 0.893787 |
| small8 | SFT | 128 | 94 | 27 | 41 | 6 | 0.643179 |
| small8 | DPO | 8 | 96 | 28 | 41 | 5 | 0.643403 |
| small8 | DPO | 32 | 97 | 28 | 39 | 5 | 0.654102 |
| small8 | DPO | 64 | 97 | 28 | 36 | 5 | 0.683598 |
| small8 | DPO | 128 | 97 | 27 | 29 | 7 | 0.807343 |
| large4 | SFT | 128 | 105 | 30 | 47 | 1 | 0.524747 |
| large4 | DPO | 8 | 107 | 32 | 44 | 0 | 0.544949 |
| large4 | DPO | 32 | 106 | 31 | 40 | 0 | 0.624831 |
| large4 | DPO | 64 | 104 | 29 | 33 | 0 | 0.808873 |
| large4 | DPO | 128 | 104 | 29 | 29 | 0 | 1.278725 |
| large8 | SFT | 128 | 102 | 27 | 47 | 2 | 0.586538 |
| large8 | DPO | 8 | 103 | 28 | 43 | 1 | 0.601487 |
| large8 | DPO | 32 | 103 | 28 | 40 | 1 | 0.667733 |
| large8 | DPO | 64 | 104 | 29 | 37 | 0 | 0.804867 |
| large8 | DPO | 128 | 103 | 28 | 32 | 0 | 1.173334 |

Trial names give model size and LoRA rank. Lost counts previously
correct known answers versus that trial’s own base. Loss is validation
cross entropy.

| Trial | Updates | Peak MLX bytes | SFT mean loss | DPO mean loss |
| --- | ---: | ---: | ---: | ---: |
| small4 | 256 | 5,590,636,732 | 0.979906 | 0.629703 |
| small8 | 256 | 5,846,650,742 | 1.0221683 | 0.6508278 |
| large4 | 256 | 11,136,866,608 | 1.180535 | 0.4989738 |
| large8 | 256 | 11,142,256,944 | 1.3217451 | 0.5281771 |

## Which boards qualified for this run

The two pinned Round 2 manifests have 190 rows. Of those, 57 were
outside Tier A or lacked an affirmative weights assessment. Another
20 did not describe KiCad or PCB material. The remaining 113 rows
represented 51 GitHub owners. Eleven owners did not qualify.

- Six supplied the retired M5 Max v3 seal. The whole owner was excluded,
  including ProtoCentral's other sensors and YamamotoWorksDev's other module.
- mjbots and drandyhaas supplied reserved moteus and Haasoscope families.
- The two audits disagree on pmatecki97's licence scope. The 2AMLogic
  review covers code and authored tests without clearing a board.
- The live Item 409 reader rejected i2cjak's KiCad 20261031 file. Its
  maximum is 20260206. KiCad 10.0.9 did not offer the suggested downgrade.

We screened 63 PCB paths across 41 owners. [audit.py](audit.py) accounts
for all 190 rows in [results.json](results.json), including duplicate
repositories and owners. Each staged blob was matched against its Git
object and hashed with SHA-256. The selected boards have unique owners,
repositories, file digests and canonical geometries. All 780 pairwise
geometry comparisons were distinct, including the near-duplicate check.
The exclusion set uses both held-out manifests and their references to
the eight demos, 21 KRT boards, complex, power, large, hard regions and
Copperhead. It also uses earlier local retirement records. OCuLink,
SDI-MIPI, PolarFire, DDR and Thor were excluded. Antmicro appears once
in training through the OV9281 camera. RoboJackets' 2026 motorboard
is distinct from the retired shurik179 motor driver.

| Split | Owners | Questions | Composition |
| --- | ---: | ---: | --- |
| Training | 26 | 892 | 765 board questions and 127 native Item 633 questions |
| Validation | 6 | 183 | CANBOB, SigmaDSP, G2, bipolar, TinyHub and PD Path |
| Sealed | 8 | 243 | uMyo, GNSS Booster, Open LCC, Owl, Seven, Hestia, BIRDS-X and STS1 COBC |

All 16 prior v3 training owners stayed in training. The four prior
validation owners stayed in validation. The eight new hardware projects
were selected from design repositories using the pinned manifests and
source histories. Authorship is inferred from public provenance. It is
not an independent attestation of how every file was produced.

The 26 training owners include project examples, tool fixtures and
AI-assisted designs. They are not 26 independent product validations.
Only named pad assignments and supported nominal values entered the
questions. The generated Circuit Synth ESP32 fixture had 36 DRC findings,
69 unconnected items and 59 ERC findings under KiCad 10.0.9. It supplied
netlist facts only. No example asserts that a board works, is routed or
passes a design check. The Item 625 ledger binds 40 projects, two parents
and one generator to the private study. Evaluation projects lack training
grants. The research manifests are unchanged.

## What the models did

The host offers four answers and UNKNOWN. A greedy token selects a
candidate claim. The host renders the citation from the verified part
and terminal. Tasks cover pad-to-net and net-to-pad lookup, following
a two-terminal path, choosing a verification call, resistance, ideal
voltage and power, absent pins and hidden values. Tool options are short
representations of a call. The bridge constructs the actual strict query.
This tests constrained selection. It does not test free-form citations,
arbitrary tool execution or operating points of complete boards.

[check.cpp](check.cpp) uses CircuitAdvisorBridge and Item 409 to verify
the current board revision, part values and named terminals. A deliberately
altered value was rejected on every selected board. The host matches each
raw choice against the live verified facts, recomputes isolated resistor
results with native SPICE and replaces unsupported choices with UNKNOWN.
The nominal value and test current are supplied for calculations. Before
qualification, all five tokens were checked on each validation case.

A first fit was discarded before selection when different seeds produced
repeated synthetic circuits. We retained both evaluation files unchanged
and restarted all arms from their original bases. The final generator
skipped nine draws. Its 127 distinct cases (14.24% of training) share no
circuit prompt with the 88 distinct cases in the earlier local smoke,
mixed, v2 and v3 training files. They cover 27 Kelvin, 32 clamp, 34
inverting and 34 loaded-divider problems. The native solver verifies
each one. All 892 pairs were checked again against the host or generator.

Both upstream Apache-2.0 models matched the pinned Git and LFS objects.
Each trial verified its local file digests before and after fitting.
No prior adapter, optimizer state or generated model answer was used.
MLX ran on the M5 Max GPU with BF16 base weights. LoRA trained the query
and value projections of the last eight layers with scale 8. AdamW used
bias correction, weight decay 0.01 and gradient norm cap 1. We used seed
412292026 and batches of seven, including a final shorter batch.

| Rank | SFT learning rate | SFT dropout | DPO learning rate |
| ---: | ---: | ---: | ---: |
| 4 | 0.00002 | 0.05 | 0.000005 |
| 8 | 0.00001 | 0.12 | 0.0000025 |

One SFT epoch was followed by one DPO epoch, 128 updates each. DPO
used beta 0.1 and disabled dropout. Both log probabilities for every
pair were materialized from the frozen SFT checkpoint before updates.
The loss is softplus of minus beta times the change in chosen versus
rejected log odds. The first loss matched ln(2) in each trial. Rejected
tokens represent 514 unnecessary refusals, 192 incorrect pins and 186
guesses. The report includes per-step losses, gradient norms and peak
MLX allocation in bytes. These are training observations, with no router
speed comparison.

## Decision rule

For each model, validation ranked DPO checkpoints by fewest lost known
answers, most verified answers, most numerical answers, most correct raw
refusals and lowest cross entropy, in that order. Qwen3-4B was fixed as
primary. The 1.5B control and both SFT checkpoints are descriptive.
The Item 634 registry binds the selected DPO adapter to the actual SFT
parent. Retrieval was disabled and no model was active, so the retrieval
and current controls use the base answers.

Training and inference workers run with network and direct sealed-file
reads denied by the macOS sandbox. After selection, the coordinator
freezes the plan and supplies only prompts to the inference workers.
One decision covers all eight families. Any previously correct validation
or sealed answer lost blocks approval. The one-sided sign test counts
families by net gain in verified answers, dropping ties. Its threshold is
0.05. The report also computes the exact binomial tail for comparisons
that fail before the gate's significance check. All eight families are
retired. Do not tune against them or repeat this decision.

## Reproduction and private replay

The worktree starts at `035be480f85707aac9e57741910a5406f0a83a66`.
The external Release build used KR_BUILD_TESTS off. The C++20 host links
kr_core and kr_worker_io with FP contraction disabled. We reused the
earlier local MLX environment, clean model directories and shared sweep
helpers. No packages were installed. The scripts require the original
external consent record, ledger, pinned files and audit metadata. They
do not create permissions. The order was stage, screen, evidence, data,
train, validation preflight, qualify decide and pack. The training check
also replays native cases and preferences. The archived totals can be
checked without any training or sealed files.

```sh
D=bench/sweeps/2026-12-29_ai-train-m5max-mlx-v4
python3 "$D/verify_study.py"
```

For offline replay on this Mac, the private store must retain the model,
report, archive and ledger. The pack contains the adapter, notices and
eight validation vectors. The report anchors the archive and manifest
checksums. It is unsigned and has no release approval.

```sh
V="$HOME/hr-ai-training/m5max/venv-mlx/bin/python"
sandbox-exec -p '(version 1)(allow default)(deny network*)' \
  env HF_HUB_OFFLINE=1 "$V" "$D/pack.py" check
```
