# StudyPC mixed local training, 29 December 2026

**Keep the advisor off.** The base and candidate both answered no on all 48
held-out questions. Each scored 15/48 (31.25%). A yes-only answer would have
scored 33/48. The item 634 paired scorer returned inconclusive gain. The
holdout is retired. No deployment or release is approved.

StudyPC was in use. Training and qualification only, no timing claim.
Windows, RX 9070 XT 16 GB, DirectML device 0, driver 32.0.33002.161.
This sweep builds on `b387fd29c2feecda6ae4101dba6a6ccd293da18e`.
[Results](results.json) include exact metrics, versions, training curves,
fingerprints, model digests and the two local archive digests.

## Inputs and consent

Lee approved local experiments at 2026-12-29 14:13:03 UTC. The local owner
decision and seven item 625 consent records cover the two base choices, five
source families and item 633. No project sharing or release. The pinned
research manifest remains unchanged. The local ledger binds the decision and
file inventory by digest. It records consent, with no claim of engineering
certification or publisher signature.

[Staging](stage.cjs) verifies the exact 29-file inventory in the M5 Max
record at `edf8f7e9ab1a8eb560bf2349111d30d31514acca` and each file hash.
Inventory SHA-256 is `9909b0a7f758c4e3efae0f91061dd8d39f769c27649b7c3af1132927dc4ca2c0`.
Only selected design facts enter the datasets. Licences and readme files
are evidence only. No firmware, third-party simulation models, user data,
datasheets or reserved boards were loaded. The source hashes and three
layout fingerprints had zero matches against the 17 item 134 and 20
additional reserved manifest entries. The check reads exclusion metadata only.

| Family | Grant used | Partition | Tier 2 windows | Tier 3 facts |
| --- | --- | --- | ---: | ---: |
| Glasgow rev C3 | Apache-2.0 option | Train | 512 | 108 |
| Simulation examples, nine passive sheets | CC0-1.0 | Train | 0 | 26 |
| Two RC measurement decks | BSD-3-Clause | Train | 0 | 4 |
| Antmicro USB-C Power Adapter | Apache-2.0 | Validation | 128 | 74 |
| NXP MR-ESC-MCXA-AM32 hardware | Apache-2.0 option under SHL-2.1 | Holdout | 128 | 48 |

## Tier 2

The model ranks four possible terminal locations. Each real layout contributes
distinct 12 by 12 windows of front-layer track centreline occupancy at 0.25 mm.
Windows may overlap. Test endpoints are sampled on free cells. A unit grid
search scores reachability, absence of detours and short connections. This
measures layout-derived proxies only. It ignores pads, track widths, clearance,
board boundaries and other layers. No change to the router or DRC claim.

Training used 512 real windows and 1,024 original synthetic maps. DirectML
mean squared error fell from 0.254445 to 0.100569. Two unrounded exports differed
in low bits. Rounding trained weights to multiples of 1/4096 changed scores
by at most 0.000174 on the synthetic training probe. Two fresh training runs
then exported byte-identical ONNX. Final CPU and DirectML rankings matched on
all 512 evaluation maps, maximum absolute score difference 1.79e-7.
All six profiled nodes ran on DirectML, with CPU fallback disabled.

| Evaluation | Top 1 | Top 2 | Reachability AUC | Brier |
| --- | ---: | ---: | ---: | ---: |
| Antmicro | 107/128 | 117/128 | 0.7839 | 0.1529 |
| NXP | 113/128 | 120/128 | 0.8957 | 0.1966 |
| Original synthetic | 198/256 | 234/256 | 0.8982 | 0.1057 |

## Tier 3

The full training batch contains 138 facts from human designs and 34
independently checked item 633 examples (19.77%). Validation and holdout
contain no synthetic circuits. Each human question asks whether a populated
passive meets a fixed nominal threshold (1 kohm, 1 uF or 10 uH). The prompt
template and labels are mechanical transcriptions of design values. Every
held-out value matches the PCB and schematic. There are no generated test
circuits and no independent human judgement ratings. The two RC decks
share four deduplicated components. Families are disjoint across partitions.

The frozen Qwen2.5-1.5B-Instruct backbone ran on CPU. The RX trained a
rank-8 update to the final down projection (83,968 parameters) on cached
activations. The base SHA-256 stayed unchanged. This establishes hybrid
training only. Full-device, 4B, QLoRA and Vulkan runs are outside this sweep.

At step 100 train loss fell from 0.658105 to 0.654411 and validation loss
from 0.814796 to 0.793640. Fresh offline CPU replay agreed on 246/246
decisions, maximum logit difference 1.34e-5. Loss reduction did not transfer
to the NXP questions. The one held-out family falls below the five-family
minimum. Only the item 634 scoring function ran. Before reconsidering the
advisor, address the constant answer on development data, then obtain fresh
human families, run the full approval procedure and qualify board safety.

## Reproduce locally

Use an external HR_AI_HOME and the Python 3.11 environment from the
[control](../2026-12-29_ai-train-studypc-rx9070xt/README.md), including its
pinned base snapshot and external caches. Fetch the M5 Max record above,
item 625 at `733d7e1e84f173bedfc74d3fd2c291aaf9109839` and the control's
item 633 and 634 revisions. Run these scripts from this directory except
for staging. Keep each Python stage in its own process.

1. From the repository root, run Node 26 on [stage.cjs](stage.cjs).
2. [consent.py](consent.py) checks the separate local owner-decision.json
   and item 625 library. Only an authorized owner decision may initialize
   a fresh ledger with the enroll argument. Never overwrite an existing
   decision. Keep the control data directory and the base outside the checkout.
3. With both HF_HUB_OFFLINE and TRANSFORMERS_OFFLINE set to 1, run
   `python mixed.py` with each argument in order. Use `dataset`, `tier2`,
   `tier2` again to check repeatability, `tier3`, `replay`, then `packs`.
   [The script](mixed.py) refuses reuse of recorded holdout observations.
   Use fresh families for any subsequent model decision.
4. The model-packs directory under HR_AI_HOME holds the separate archives.
   Each same-stem folder contains LICENSE.txt, NOTICE.txt and MODEL_CARD.md.
   The complete card is also the archive's NOTICE.txt for compatibility.
   Only synthetic prompts are replay vectors. Both packs passed independent
   digest verification, inactive staging, tamper rejection, CPU replay,
   activation and rollback to off. The nine core archives remain unchanged.
