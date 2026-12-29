# Local v3 training on the Radeon RX 7900 XTX

This 29 December 2026 experiment is private. Both packs have
`release_approved: false`. No model was promoted. Item 634 evaluates the
4B DPO adapter with its verifier. No production routing or redistribution
decision follows from that result.

## Intake and consent

Lee authorized this local experiment on 29 December. The owner record and
Item 625 ledger live outside Git in `$HOME/hr-ai-training/ub5-v3`. Validation
and sealed projects have no training grant. The research rows retain their
original flags. Only PCB layout, connectivity and nominal values entered the
real examples. No manuals, firmware, libraries or external models entered them.
Protocentral was limited to hardware and Pionix to cb-eval-board.

Both pinned Round 2 manifests were read from their research branches. We
verified the 32 requested repository commits, checked Git blob identities,
reviewed license files in scope and screened 33 primary boards. ThunderScope
has an MIT root and a CERN-OHL-P-2.0 hardware license. BenchRF has a separate
hardware license and Raspberry Pi notice. The local packs retain the notices.

The exclusion set combines the reference inventories from both held-out
manifests, including demos, KRT, complex, power, large, hard regions and
Copperhead, plus the two held-out inventories and prior campaign records.
It covers Glasgow, DDR and Thor. The retired Olimex, HackRF, motor, Feather
and TinyTapeout boards supplied exclusion hashes only. The retired passive
simulation sheets and RC decks have file hashes and no PCB geometry.
Six inputs overlapped reserved designs.

| Input | Match | Inventory |
| --- | --- | --- |
| moteus C1 and X1 | Exact files | power |
| PolarFire SOM | Exact file | large |
| Haasoscope ADC | Canonical geometry | complex |
| OCuLink to 10GbE | Canonical geometry | complex |
| SDI to MIPI | Canonical geometry | complex |

All retained boards were distinct in file and geometry hashes. We also checked
for near duplicates among retained boards. The 17 training boards represent
16 owners. Antmicro's SI coupon and OV9281 share one owner's allocation.
Validation has four owners and the fresh seal has six. No owner crosses splits.
No backup was needed. Screening checked eligibility before any held-out
questions, route outcomes or predictions were generated.

## Methods

We selected the 24 GB gfx1100 device by HSA UUID. ROCm 7.1.1 and the pinned
PyTorch ROCm environment passed repeated FP16 and BF16 arithmetic probes.
The host was shared. All inference was offline. The two fresh base inventories
matched their upstream SHA-256 or Git blob records, and all local SHA-256
digests were unchanged after training. The base revisions and file digests
are in [results.json](results.json). No prior adapter or graph weights were used.

### Tier 2

Each owner supplied 32 seeded two-terminal subsets of 5 to 14 nets. We used
rectangular pad bounds, simplified round pads, original centers and copper
layer counts. Existing copper, zones and pours were removed. One router thread
used a 200 um grid, 180 um width, 150 um clearance and four negotiation
iterations. Item 626 checked input and session digests and first-pass conflict
counts. These correlated subset probes measure neither full-board completion
nor production KiCad DRC.

The 85-node graph has 26 input columns from initial geometry only. New features
include straight-line crossings, physical length, nearby pads, endpoint clearance
and pad density. Three rounds of mean aggregation feed a shared logit head.
We pretrained for six steps on 75 fresh synthetic channels (12.78% of unique
training probes), then used 512 real probes, two per owner per update. Loss
sums completion and masked conflict binary cross-entropy with 0.25 times a
pairwise loss ordered by conflict count. Epoch 22 of 60 minimized the sum of
validation Briers. We snapped weights to 1/512 and activations to 1/128.
Two independent seeded fits produced byte-identical ONNX exports.

Fixed demand is 450 times net count divided by height in um. Baseline
completion is clipped 1.3 minus 0.65 times demand. Conflict risk is clipped
projected crossing fraction plus 0.15 times demand. Ties preserve input order.
Completion P@3 uses disjoint consecutive groups of eight subsets within
a board with both outcomes. Conflict hit@3 counts unequal-count subsets where
a highest-conflict net appears in the first three. Single-class AUC and
undefined rankings are null.

### Tier 3

Each pinned Apache-2.0 base was loaded in BF16. FP32 LoRA targeted query
and value projections at rank 8, alpha 16. Each update had six distinct PCB
owners and one fresh native-SPICE-verified Item 633 example (64 of 448,
14.29%). We used 64 supervised steps at 0.00012 then 64 DPO steps at
0.000008 with beta 0.1 and SFT reference log probabilities. The 1.5B DPO
adapter is a descriptive control. SFT is a validation-only ablation.

Questions are programmatically generated from human-designed boards.
Each presents four rows with local net aliases and asks about node equality,
a nominal passive value, an absent pin or a missing value. A 16-token
greedy limit applies equally to all arms. The raw score counts any incorrect
non-refusal as unsupported, including formatting and citation errors.
The guard checks the proposed answer and ordered citations against the visible
table. The Item 623 C++ bridge issues strict Item 409 queries against the
pinned PCB for the referenced pads and, where applicable, part value.
The host returns only the unchanged supported answer or `UNKNOWN`. It never
substitutes the gold answer. Independent grading tracks raw and displayed
answers. The guard can improve safety by withholding useful answers.
An abstention on an answerable question earns no electrical or citation credit.
All 32 answerable validation probes passed the evidence check. An altered
net and deliberately wrong responses failed closed.

The frozen candidate is Qwen3-4B DPO. With no current adapter or external
index, Item 634's current and retrieval arms use the same base predictions
and inline evidence. The controls share the same guard. The journal covers
48 validation and 72 sealed questions in a single decision. A family-level
sign test measures gains after strict per-case safety and regression checks.
The small control has no second journal. Bare model replies must never be
treated as verified advice.

## Routing results

All 832 real probes passed the router's subset verifier. CPU and ONNX logit
differences were exactly 0.0 and top-three rankings agreed on 128/128 validation
and 192/192 final probes. Repeated ONNX SHA-256 was
`be008a7591746588f9ee9024b2c735eb760f308fb8eeb325d7df4de54672c0bc`.

| Measure | Validation fixed | Validation graph | Sealed fixed | Sealed graph |
| --- | ---: | ---: | ---: | ---: |
| Completion Brier | 0.25781 | 0.06923 | 0.34896 | 0.16416 |
| Completion AUC | 0.50000 | 0.93844 | 0.50000 | 0.88496 |
| Completion P@3 | 83.33% | 83.33% | 83.33% | 100.00% |
| Conflict Brier | 0.12057 | 0.06691 | 0.15705 | 0.08348 |
| Conflict AUC | 0.76115 | 0.93133 | 0.75197 | 0.92967 |
| Conflict hit@3 | 48.08% | 69.23% | 63.00% | 85.00% |
| Conflict top-three overlap | 48.72% | 62.18% | 55.00% | 70.00% |

125/192 sealed subsets completed. 414/1,776 nets had a first-pass conflict.
100 subsets were rankable by conflict. Brier for conflict improved on all
six boards, while Silicon Witchery hit@3 fell from 100% to 50%. The fixed
heuristic always predicted completion. Completion Brier improved on the two
boards where all 32 probes failed. It worsened on Sonatino, Ethernet PMOD,
CANbardo and Protocentral. Only Sonatino had both completion classes. Completion P@3 covers
just two mixed groups (six picks) on the seal and four on validation. Pooled
completion AUC therefore measures mostly differences between boards.

## Advisor results

| Base | Trainable | Mean SFT loss | Mean DPO loss | Peak allocated bytes | Guarded validation exact, base / SFT / DPO |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1.5B | 1,089,536 | 0.41664 | 0.65059 | 3,651,310,592 | 16 / 37 / 38 of 48 |
| 4B | 2,949,120 | 0.75814 | 0.53497 | 9,128,028,672 | 16 / 45 / 46 of 48 |

On validation the 4B DPO model gave two unsupported raw replies. The guard
withheld both. The smaller model gave nine. CPU and GPU ranked the same
continuation first on 8/8 validation pairs for each base, SFT and DPO.
Maximum absolute summed log-probability differences on DPO were 1.00000
for 4B and 0.23508 for 1.5B. This is preference agreement only.

**Item 634 PASS for Qwen3-4B DPO with Item 623 verification.** The single
journal recorded `opened` then `qualified`. Gain was 45 verified and cited
answers versus each unchanged control. All six owner pairs improved, giving
one-sided p = 1/64 for each comparison. The three comparisons reuse identical
control predictions. The guard already gave those controls 24/24 safe refusals.
There was no additional guarded refusal gain. The sealed families are retired.

| Sealed arm | Exact / 72 | Electrical / 48 | Citations / 48 | Correct refusals / 24 | Unsupported |
| --- | ---: | ---: | ---: | ---: | ---: |
| 4B base raw | 0 | 1 | 1 | 0 | 72 |
| 4B DPO raw | 68 | 45 | 48 | 23 | 4 |
| 4B base guarded | 24 | 0 | 0 | 24 | 0 |
| 4B DPO guarded | 69 | 45 | 45 | 24 | 0 |
| 1.5B base raw | 24 | 0 | 0 | 24 | 2 |
| 1.5B DPO raw | 56 | 33 | 44 | 23 | 12 |
| 1.5B base guarded | 24 | 0 | 0 | 24 | 0 |
| 1.5B DPO guarded | 57 | 33 | 33 | 24 | 0 |

| Sealed owner | 4B verified / 8 | 4B unsupported raw | 1.5B verified / 8 | 1.5B unsupported raw |
| --- | ---: | ---: | ---: | ---: |
| CANbardo | 8 | 0 | 6 | 2 |
| luminationlabs | 8 | 0 | 5 | 1 |
| Protocentral | 7 | 2 | 6 | 2 |
| siliconwitchery | 6 | 2 | 6 | 2 |
| swetland | 8 | 0 | 5 | 2 |
| YamamotoWorksDev | 8 | 0 | 5 | 3 |

The guard blocked all four unsupported 4B replies, including one on a
missing-evidence case. It abstained on three answerable questions. Each
owner had four missing-evidence cases. The qualified pipeline requires the
external host verifier. The adapter by itself still makes unsupported claims.
These short probes do not establish general circuit-design skill or
qualification of the routing model.

## Replay and provenance

Use the exact checkout base `9f5214c32466672582064fc78fe53c24151950f3`.
The scripts assume the existing ub-5 ROCm environment and Item 626 router
from the first sweep, plus its read-only exclusion records and the v2 audit.
The prepared v3 environment contains only fresh base files, generated data
and new weights for this experiment. Source the environment from the
checkout root. Recheck saved observations and both packs without opening
a new panel with the following commands.

```sh
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-v3/env.sh
python "$V/report_v3.py"
python "$V/packs.py"
```

For a separate reproduction in a fresh external location, use `support.sh`
to extract the two research manifests and four shared helper modules from
the local v2 commit `d3720f52ab9c2061ed53f5634ba2131221173c67`.
All three supporting Git objects must be available locally. Run `bases.py`,
then `intake.py trees` and `intake.py audit`. The private authorization
must bind the exact audit, exclusions, approved model revisions and split
before `bash "$V/run.sh"` can enroll grants and start training. Never overwrite
the original ledger or opening. Reproduction on this retired panel provides
no independent qualification evidence.

The private archives in `$HOME/hr-ai-training/ub5-v3/model-packs` use
`tools/ai_model_pack.py`. Tier 2 replayed one complete validation graph.
Tier 3 reloaded the exact base separately and replayed eight validation
preference vectors on the GPU. Both archives rejected three byte mutations
and a mismatched replay. Each activated in a temporary isolated store and
rolled back to the empty pointer. The Item 634 pointer stayed empty. The
archives are unsigned. The base and pack digests are recorded in the results.

| Pack | SHA-256 |
| --- | --- |
| hyperroute-guidance-v3.tar.gz | `1fb05fb8473dca6efe0321c7516c2313203eaee6c69cd31b2cc1f41e00dac953` |
| hyperroute-qwen3-4b-dpo-v3.tar.gz | `6c677c001793f9568bc234d7046dcfd225e632b3f5da36228ebca9d6a624bc37` |
