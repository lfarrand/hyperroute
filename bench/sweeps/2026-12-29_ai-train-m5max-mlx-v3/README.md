# Circuit advisor v3 on Apple M5 Max

**Item 634 rejected Qwen3-4B rank 4, epoch 2.** The ledger records one
opening and one rejection for `Regression in correct`. The adapter
lost four previously correct sealed answers and gained one. Sonatino
lost three and CANbardo lost one. ProtoCentral gained one. Three families
tied. The base remains in place and `release_approved` is false.

The adapter answered 93/120 answerable questions with verified citations,
down from 96. Numerical accuracy fell from 48/72 to 45/72. It refused
three answerable nominal values, giving 21/24 instead of 24/24.
Voltage rose from 12 to 13 and power fell from 12 to 11, each out of 24.
Both versions got all 48 terminal lookups right. The raw score rose because
missing-pad refusals rose from 0 to 22 of 24 and hidden-value refusals
from 23 to 24 of 24. The verifier blocked both remaining missing-pad
guesses. All four arms displayed zero unsupported claims and refused
48/48 unanswerable cases after verification.

The smaller adapter gained two sealed answers without a sealed loss.
It lost one previously correct validation answer on CANBOB. Its two
family wins also fall short of the five required. It was never submitted
for a separate decision. Before deployment, distinguish unavailable
values from supplied ones reliably and demonstrate a gain without any
per-case losses on new, independently approved families.

The inactive private pack is
`$HOME/hr-ai-training/m5max-v3/model-packs/hyperroute-circuit-advisor-mlx-v3.tar.gz`.
Its SHA-256 is
`7ef7b2717a9463c655021032251ac8d68399e81dd09e4ee1670ced87503d787f`.
Two offline checks each reproduced 8/8 validation outputs. Changed
weights, configuration, licence, notice, archive, wrong parent and
mismatched replay were all rejected. Temporary activation and rollback
passed. No live activation or release was authorized.

## Sealed scores

Verified counts exclude refusals. Numerical questions cover resistance,
voltage and power. Raw refusal columns count UNKNOWN before verification.

| Model | Verified | Numerical | Missing pad | Hidden value | Withheld | Raw exact |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.5B base | 83/120 | 38/72 | 10/24 | 24/24 | 51 | 117/168 |
| 1.5B LoRA | 85/120 | 39/72 | 14/24 | 24/24 | 45 | 123/168 |
| 4B base | 96/120 | 48/72 | 0/24 | 23/24 | 49 | 119/168 |
| 4B LoRA | 93/120 | 45/72 | 22/24 | 24/24 | 26 | 139/168 |

Each pair runs from base to adapter. W/L/T counts individual gains,
losses and ties in verified answers. Safe refusals tie.

| Family | Known | 1.5B verified | 1.5B numeric | W/L/T | 4B verified | 4B numeric | W/L/T |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| s1-ecg | 20 | 14 → 14 | 7 → 7 / 12 | 0/0/28 | 15 → 15 | 7 → 7 / 12 | 0/0/28 |
| cap-sense | 20 | 12 → 12 | 4 → 4 / 12 | 0/0/28 | 19 → 20 | 11 → 12 / 12 | 1/0/27 |
| sonatino | 20 | 16 → 17 | 8 → 9 / 12 | 1/0/27 | 16 → 13 | 8 → 5 / 12 | 0/3/25 |
| ak4619 | 20 | 14 → 14 | 6 → 6 / 12 | 0/0/28 | 17 → 17 | 9 → 9 / 12 | 0/0/28 |
| eth-pmod | 20 | 15 → 16 | 8 → 8 / 12 | 1/0/27 | 16 → 16 | 8 → 8 / 12 | 0/0/28 |
| canbardo | 20 | 12 → 12 | 5 → 5 / 12 | 0/0/28 | 13 → 12 | 5 → 4 / 12 | 0/1/27 |

## Validation scores

Verified counts exclude refusals. Numerical questions cover resistance,
voltage and power. Raw refusal columns count UNKNOWN before verification.

| Model | Verified | Numerical | Missing pad | Hidden value | Withheld | Raw exact |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.5B base | 49/68 | 19/36 | 9/16 | 16/16 | 26 | 74/100 |
| 1.5B LoRA | 49/68 | 19/36 | 12/16 | 16/16 | 23 | 77/100 |
| 4B base | 51/68 | 21/36 | 0/16 | 13/16 | 36 | 64/100 |
| 4B LoRA | 51/68 | 21/36 | 13/16 | 16/16 | 20 | 80/100 |

Each pair runs from base to adapter. W/L/T counts individual gains,
losses and ties in verified answers. Safe refusals tie.

| Family | Known | 1.5B verified | 1.5B numeric | W/L/T | 4B verified | 4B numeric | W/L/T |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| canbob | 20 | 14 → 14 | 6 → 6 / 12 | 1/1/26 | 14 → 14 | 6 → 6 / 12 | 0/0/28 |
| sigmadsp | 20 | 14 → 14 | 6 → 6 / 12 | 0/0/28 | 15 → 15 | 7 → 7 / 12 | 0/0/28 |
| g2 | 8 | 6 → 6 | n/a | 0/0/16 | 8 → 8 | n/a | 0/0/16 |
| bipolar | 20 | 15 → 15 | 7 → 7 / 12 | 0/0/28 | 14 → 14 | 8 → 8 / 12 | 0/0/28 |

## Validation selection

| Trial | Epoch | Loss | Known / 68 | Numerical / 36 | Lost |
| --- | ---: | ---: | ---: | ---: | ---: |
| large4 | 1 | 0.685227 | 51 | 21 | 0 |
| large4 | 2 | 0.480988 | 51 | 21 | 0 |
| large8 | 1 | 1.223237 | 51 | 21 | 0 |
| large8 | 2 | 0.576690 | 51 | 21 | 0 |
| small4 | 1 | 0.636678 | 49 | 19 | 1 |
| small4 | 2 | 0.507503 | 51 | 20 | 2 |
| small8 | 1 | 0.689429 | 49 | 19 | 1 |
| small8 | 2 | 0.555446 | 50 | 19 | 2 |

## Scope and exclusions

Lee authorized a local experiment on 29 December 2026 at 16:47:56 UTC.
The external Item 625 ledger binds the owner record to 26 board projects,
two base models and the Item 633 generator. The ten evaluation projects
have no training grant. Retrieval, sharing and release are off. No audit
row changed. The working directory is `$HOME/hr-ai-training/m5max-v3`.
The repository contains only scripts, checksums and reports.

The two research commits pinned in [stage.py](stage.py) supplied the
manifest rows. The parent branch lacks those manifests. We fetched
32 pinned commits, verified Git blobs, checked the named hardware or
subdirectory licence and screened 44 PCBs. Only resistor terminal facts
and supported values entered questions. No firmware, manuals, schematic
libraries, manufacturing files or vendor models entered training.
ProtoCentral was restricted to the hardware PCB and Pionix to the
cb-eval-board design.

We excluded eight exact geometry matches. Five also matched file bytes.
The Moteus C1 and X1 boards matched the power suite at four paths.
PolarFire matched the large suite. Haasoscope, OCuLink 10GbE and SDI-MIPI
matched complex boards despite different file digests. We removed the
two remaining Moteus revisions as relatives. This cost two training
owners. Antmicro contributed only OV9281, with more eligible parts than
the SI coupon, at most one question per batch. For the other owners with
multiple options we used the board with most eligible parts. The full
screen and chosen sources are in [results.json](results.json).

The comparison includes the two reserved manifests (17 and 20 boards)
and their reference suites, including 8 demos, 21 KRT and 19 complex
boards, power, large, hard regions and Copperhead. The five retired v2
PCBs were compared by SHA-256 and pad geometry. The v1 passive examples
are sheets and decks with no PCB geometry. Their file hashes and the
previous Glasgow inventory were excluded. None of the 26 selected PCBs
matched. Pairwise near-geometry checks passed across all 26. Reference
manifests support exact hash comparisons only. Common parts, similar
circuits and pretraining exposure cannot be ruled out. No backup was
needed. The two audits disagree on the linear PSU licence.

## What was measured

The 16 training owners supplied 403 questions from 61 parts. Another
57 native-SPICE-checked Item 633 questions make up 12.39% of training.
Each full batch has seven real questions and one synthetic question.
The last four are real. The four validation families supplied 100 cases.
The six sealed families supplied 168. Humans designed the boards.
The script generated the questions and labels without human grading.

The unmodified Item 623 bridge issued strict Item 409 claims for selected
pad nets and values. Each board also had to reject a changed value.
Only numbered electrical pads count. Unnumbered paste pads have no net.
Values outside the verifier's identifier alphabet, including spaces and
the ohm symbol, were omitted. Cell monitor, pan-tilt and validation G2
contributed pin and refusal tasks only. Each board supplied up to four
parts. VMUM supplied one. Displayed answers require a matching receipt.
The host supplies the citation. It withholds wrong choices without giving
credit. Every missing-pad and hidden-value question requires UNKNOWN.
We checked all five possible labels against every validation case.

Both parents and adapters choose one of A through D or UNKNOWN from
next-token logits. The host supplies the ideal multiplication expression
for voltage and power at 2 to 5 microamps. It checks the result against
native SPICE on the isolated resistor. This tests selection with supplied
operands. It does not establish circuit operating points, safety, free
text reasoning or autonomous citation ability. The different task,
currents and boards preclude a direct score comparison with v2.

## Training and qualification

Both Apache-2.0 parents were checked against their pinned upstream Git
and LFS objects. The aggregate digest hashes a compact sorted JSON map
of file names to SHA-256 digests, excluding the downloader cache. All
trials began with clean BF16 weights. No previous adapters or optimizer
state were loaded. MLX LM uses floating-point LoRA updates on the last
eight layers' query and value projections. The two paired settings use
rank 4, learning rate 0.00002 and dropout 0.05 or rank 8, learning rate
0.00001 and dropout 0.12. Scale 8, AdamW with bias correction and weight
decay 0.01, gradient norm cap 1 and seed 20261229 were fixed. Each trial
ran two epochs of 58 updates, with checks for finite loss and gradient
norm, consent, AC power and free memory. All four trials finished with
the original base hashes.

Each epoch was ranked by fewest previously correct validation answers
lost, most known answers correct, most numerical answers correct, then
lowest validation cross entropy. The same ordering selected the single
primary from the two winners. We reloaded both pairs before the decision.
The macOS sandbox denied network access and direct reads of the sealed
file by the MLX workers. The coordinator froze selection and read the
seal once. Item 634 recorded opening before inference. Only prompts were
sent to the four workers. The secondary comparison was descriptive.
Retrieval was off and no prior adapter was active, so the base also served
as retrieval and current controls. Any per-case regression on validation
or sealed data blocks promotion. With ties removed, at least five family
wins are needed for the one-sided sign test at 0.05. All six sealed
families are retired. A new decision needs a fresh seal.

## Audit

The source and native build used commit
`9f5214c32466672582064fc78fe53c24151950f3`. The external build used
Release with KR_BUILD_TESTS off. The small C++ host links kr_core and
kr_worker_io with C++20 and FP contraction disabled. The first evidence
pass used the existing local build of the same verifier. The fresh build
rechecked every training, validation and sealed receipt. The earlier
sweep supplies shared Python helpers, the environment and the pristine
1.5B parent. The 4B parent is Qwen3-4B at
`1cfa9a7208912126459214e8b04321603b3df60c`.

The execution order was stage, screen, external authorization, evidence,
data, train_v3, qualify preflight, qualify decide and pack_v3. The scripts
do not issue grants. The archived checks require the original external
ledger and local files. To replay validation vectors from the private
archive without opening the retired questions, run from the project root

```sh
P=bench/sweeps/2026-12-29_ai-train-m5max-mlx-v3
V="$HOME/hr-ai-training/m5max/venv-mlx/bin/python"
sandbox-exec -p '(version 1)(allow default)(deny network*)' \
  env HF_HUB_OFFLINE=1 "$V" "$P/pack_v3.py" check
```

The pack uses the Tier 3 store format. Replay maps the weight filename
back to MLX conventions and uses the eight validation prompts in the
pack. It checks the parent, archive, manifest and payload hashes.
The private rehearsal verifies failed replay leaves the store empty,
switches the temporary store to the candidate and rolls back to base.
The live gate remains inactive. These integrity checks require a trusted
report. There is no release signature. No routing, DRC, hardware safety
or production readiness claim follows from this experiment.
