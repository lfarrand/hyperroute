# Mixed PCB and circuit experiments on ub-5, 29 December 2026

**Keep both models inactive.** On a held-out motor controller, the 4B DPO adapter
got 21 of 22 passive values and all 22 evidence labels right. It answered 100 uF
for a 10 uF capacitor. The control trained solely on real designs got all 22 right.
Item 634 rejected both mixed adapters for an unsupported claim. No release or
promotion was authorized.

## Inputs and consent

The owner authorized local experimental training at 14:13:03 UTC on 29 December.
The isolated Item 625 ledger binds the private consent record to the exact review
digest, approved model revisions and source options. Training is disabled for both
evaluation projects. Sharing is disabled for all nine grants. The signed-off scope
was conveyed by the owner in chat. No release key or digital signature was used.

All 29 reviewed blobs were fetched at the pinned revisions and checked against Git
object IDs and the full review SHA-256
`9909b0a7f758c4e3efae0f91061dd8d39f769c27649b7c3af1132927dc4ca2c0`.
The inventory and research manifest retain their original review flags. All source
copies, grant records, training rows, checkpoints and archives remain outside Git.

| Family | Files reviewed | Permission and role |
| --- | ---: | --- |
| Glasgow rev C3 | 6 | Apache-2.0 option, train |
| Antmicro USB-C | 6 | Apache-2.0, validation |
| Passive simulation examples | 11 | CC0-1.0, train |
| RC measurement decks | 3 | BSD-3-Clause, train as one network |
| NXP motor controller | 3 | Apache-2.0 option under SHL-2.1, test |

Only numeric component entries and original pad geometry were used. Notices and
README files were for provenance. No firmware, vendor documents, third-party models
or external deck commands entered training. Only the two reserved suite manifests
were read for exclusions. Both the 17-board and 20-board suites stayed closed.

## Routing

Each real layout supplied 48 subsets of 5 to 14 actual two-terminal nets. We kept
pad positions, board outline and four layers, removed existing wiring and zones,
renamed duplicate unnumbered artwork placeholders, and used common experimental
rules. The router ran one thread, 200 um pitch, four negotiation iterations,
0.18 mm width and 0.15 mm clearance. Item 626 verified trace identities and
joined conflict incidences by net. All included sessions finished with zero router
verifier violations. The trials measure subset completion, without independent
full-board refill or DRC. Subsets of the same board are correlated.

The graph also used all 1,225 generated layouts from the prior campaign. The
train, validation and test splits were 716, 270 and 383 layouts. Only geometry
known before dispatch enters the graph. The 85 nodes are a board, 14 net slots,
28 pins, 28 parts and 14 tiles. Three 64-channel mean aggregation rounds feed a
32-unit hidden layer and a score. The scorer uses normalized horizontal positions,
span, layer flag and bounding-box overlap in addition to the initial campaign's
features. The channel projection uses the full height for the real boards.
The conflict label here is any first-pass incidence. Glasgow's maximum was 32,
below the prior pilot's threshold of 40. These scores cannot be compared directly
with the earlier task. We inspected trace availability and conflict ranges across
all three boards during setup, so the transfer results are exploratory.

| Test metric | Fixed demand | Graph |
| --- | ---: | ---: |
| All completion Brier | 0.12257 | 0.07936 |
| All completion AUC | 0.88565 | 0.96996 |
| All conflict Brier | 0.19279 | 0.05193 |
| All conflict AUC | 0.89331 | 0.97133 |
| All worst-net hits in top three, 351 rankable | 53.28% | 52.14% |
| NXP completion Brier | 0.39583 | 0.32519 |
| NXP completion AUC | 0.50000 | 0.62069 |
| NXP conflict Brier | 0.19008 | 0.31521 |
| NXP conflict AUC | 0.72142 | 0.80447 |
| NXP worst-net hits in top three, 34 rankable | 32.35% | 50.00% |

Real-board conflict calibration regressed. The aggregate is dominated by generated
boards. The model and comparator both use the initial campaign's stable tie rule.
Epoch 58 minimized masked validation Brier. Every test logit and top-three list
matched CPU ONNX Runtime exactly. A second training run reproduced the ONNX bytes.

## Circuit advisor

Fresh fits on both pinned bases used rank 8, alpha 16, query and value projections,
BF16 base weights, FP32 trainable updates and seed 1229626. Each of 32 optimizer
updates accumulated four human-design entries and one independently verified
Item 633 case. The 128 real entries came from Glasgow (104), passive simulation
examples (21) and one RC network (3). All 32 synthetic cases passed native SPICE.
The independent control trained on the same 128 real entries alone. The mixed SFT
rate was 0.00012. DPO ran another 32 updates at 0.000008 with beta 0.1 and cached
frozen SFT log probabilities bound to the adapter hash and exact token sequences.
The 4B mean losses were 0.90212 and 0.57483. Peak allocation was 8,897,512,960 bytes.

Validation and sealed examples use only human-authored designs. The questions,
distractors and reference checks are programmatic lookups from those designs.
No Item 633 case entered either partition. These are not independently authored
human Q&A or human-reviewed preferences. Electrical accuracy compares nominal
values with equivalent SI units accepted. Citation checks the local evidence label.
Exact output includes formatting and two missing-entry abstentions per partition.
The experiment tests reading supplied records, without proving general design skill.

| Sealed NXP results | Electrical / 22 | Citation / 22 | Exact / 24 |
| --- | ---: | ---: | ---: |
| 1.5B base | 3 | 0 | 2 |
| 1.5B real-only SFT | 19 | 17 | 16 |
| 1.5B mixed SFT | 18 | 17 | 15 |
| 1.5B mixed DPO | 18 | 20 | 17 |
| 4B base | 11 | 19 | 5 |
| 4B real-only SFT | 22 | 22 | 24 |
| 4B mixed SFT | 21 | 22 | 22 |
| 4B mixed DPO | 21 | 22 | 23 |

DPO won among the mixed fits on validation for both bases. Selection prioritized
correct refusals, exact output, citations, strict value format and preferences in
that order. The 4B adapter scored 19/22 electrical and 22/22 citations on validation,
losing one previously correct value there. It lost no correct base values or
citations on the sealed design. The two sealed cases without the requested
component both received UNKNOWN from DPO. Forced preferences saturated at 24/24
on the 4B base and cannot establish improvement.

Each Item 634 journal committed its plan before the offline checker scored the
sealed design. The current model and retrieval controls used the unchanged base
with identical inline evidence because there was no active adapter or external
index. The gate checks every arm, so rejection does not identify a specific arm.
Both seals are retired. The single held-out family also falls short of five.
No resampling or tuning used sealed scores.

The initial campaign's RX 7900 XTX environment and base locks were reused. Fresh
workers rechecked the base hashes. On six validation pairs per arm, CPU and GPU
agreed on all ranks. For 4B DPO the maximum absolute log probability difference
was 1.12617. The packed GPU replay matched its stored scores exactly. Both packs
are unsigned and private. All 15 one-bit tamper tests rejected modified bytes.

## Reproduce and verify

Start at commit `418d20510fdeb232ee594e255ce821b651f8f29f` plus this sweep. The
prior sweep supplies the environment, base locks, router and generated data.
Fetch the staging and ledger revisions if absent. Use an isolated approved run
with the private owner authorization record already present. The scripts do not
issue owner authorization or reset an opened seal.

```sh
git fetch origin t3/ai-train-m5max-mlx-lora t3/item-625-local-ai-certification
M=bench/sweeps/2026-12-29_ai-train-ub5-rocm-mixed
bash "$M/run.sh"
```

For the existing run, source `"$M/env.sh"` at the repository root, then run
`python "$M/audit.py"` and `python "$M/check_packs.py"`. The archives live under
`$HOME/hr-ai-training/ub5/model-packs`. [results.json](results.json) records their
digests, parent revisions, training summaries, validation and test metrics.
