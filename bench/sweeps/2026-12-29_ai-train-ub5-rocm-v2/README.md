# Five-family transfer on the RX 7900 XTX, 29 December 2026

**Keep both packs inactive and private.** The graph's aggregate completion gain came
from one board. Its conflict ranking regressed. See [results.json](results.json) for
the full metrics, parent identities and archive digests.

## What entered the run

The owner approved local training at 15:27:48 UTC. The separate Item 625 ledger
binds each grant to that private record, the source audit and the split. Both
evaluation splits have training disabled. No grant allows sharing. The original
research manifest retains its review flags. No v1 weights or previous generated
training sets were loaded. The prior two sweeps supply code, the offline base
locks, the router build and environment.

| Role | Board families | Routing subsets | Advisor cases |
| --- | --- | ---: | ---: |
| Train | usb-pd, poe, jetson | 96 | 144 + 36 verified synthetic |
| Validation | urti, nxp-hub | 64 | 24 |
| Final panel | olimex, hackrf, motor, feather, tinytapeout | 160 | 60 |

The revised scope preserved five new evaluation families and two validation
families. That left **three training families** from the 18 pins. The benchmark
and ancestry exclusions were glasgow, ddr, ddr-module and thor. The breadboard
collection adi-fzz was out of scope. Retired seals feast, ng-rc and nxp-esc
stayed closed. The previous validation project usb-pd is now training only.

Intake checked Git blob IDs, SHA-256, license evidence and placement fingerprints
before deriving tasks. Exact board and geometry hashes were compared with the
17+20 reserved boards, eight demos and 21 other benchmark entries using only
their manifests. Pairwise geometry comparisons among the ten survivors returned
distinct. This cannot rule out all distant shared ancestry or base pretraining
exposure. The scope was one primary PCB per project, including only Olimex Rev D,
the original HackRF One hardware and the specified demos. No firmware, manuals,
vendor data sheets or external simulation models entered the training data.
The three training boards use Apache-2.0. The evaluation scope also includes
CERN-OHL-P-2.0. Notices distinguish every included and excluded project.

## Routing

The CPU router ran 32 seeded probes per family with one thread, 200 um grid,
four negotiation iterations, 180 um track width and 150 um clearance. Probes
sampled 5 to 14 nets and retained the first two distinct pins when on separate
parts. We retained pad centers and copper layer counts, used round pads and
rectangular bounds, and removed existing connections, pours and zones. Item 626
checked board and session hashes and joined first-pass conflicts by net. All
320 runs had zero reported verifier violations. Subsets are correlated and
cannot establish production board clearance or full-board routability.

The 85 nodes are one board, 14 nets, 28 pins, 28 part slots and 14 tiles. Only
initial coordinates, bounds, layer count and derived geometry enter the 21
columns. Three 64-channel mean aggregation rounds feed a 32-unit hidden layer
and a score. Completion and any first-pass conflict use separate masked binary
loss terms. Of 60 epochs, epoch 4 minimized pooled masked validation Brier.
Weights snap to 1/512 and intermediate activations to 1/128 for inference.
Two fresh seeded fits produced identical ONNX bytes. Every logit matched CPU
ONNX Runtime exactly across validation and test, with identical top-three lists.

| Test measure | Fixed demand | Graph | Family wins / ties / losses |
| --- | ---: | ---: | --- |
| Completion Brier | 0.15000 | 0.12563 | 1 / 0 / 4 |
| Completion AUC | 0.50000 | 0.95956 | |
| Conflict Brier | 0.18205 | 0.19850 | 1 / 0 / 4 |
| Conflict AUC | 0.71259 | 0.50496 | |
| Worst conflict in top three | 39.58% | 22.92% | 1 / 1 / 3 |

The fixed heuristic uses demand d = 450 times the net count divided by the full
height in um. Completion is clipped 1.3 minus 0.65d. Conflict risk is the clipped
projected crossing fraction plus 0.15d. Ties retain input order. The ranking
denominator is 96 subsets with unequal conflict counts. All 24 failed subsets
came from Feather. The heuristic predicted completion everywhere, so the pooled
AUC mostly measures variation between boards. Single-class AUC is null.

## Advisor

Both pinned Qwen bases were freshly loaded offline with seed 1229626. BF16 base
weights stayed frozen. FP32 LoRA updates targeted the query and value projections
with rank 8 and alpha 16. Each of 36 steps used four board questions and one
native-verified Item 633 case. SFT used 0.00012. DPO used 0.000008 and beta 0.1
for another 36 steps on the same pairs, with cached SFT log probabilities bound
to the exact adapter and tokens. Full loss and pre-clip norm logs stay local.

| Model | Mean SFT loss | Mean DPO loss | Peak allocated bytes | Validation exact, base / SFT / DPO |
| --- | ---: | ---: | ---: | --- |
| 1.5B | 0.65292 | 0.68435 | 3,628,596,736 | 4 / 9 / 10 of 24 |
| 4B | 0.82306 | 0.61600 | 9,064,683,008 | 0 / 19 / 22 of 24 |

DPO needed a strict exact-answer improvement with no aggregate loss of citations,
electrical answers or refusals and no increase in unsupported replies. Both
qualified for comparison. The preferred adapter was 4B DPO based on validation
safety first, then exact and cited performance. Frozen hashes covered both
choices, graph export, development data, audit and evaluation code before any
final tasks or routing labels were generated. Only the two selected adapters
and their respective bases entered the final panel. All five families are retired.

These are programmatic probes of human-designed board records. No synthetic
circuit or generated design entered evaluation. Human reviewers did not write
the questions. Each probe supplies four rows, with node aliases preserving net
equality. The checker reconstructs the answer and ordered citations from those
rows. Final tasks comprise 42 equality checks, eight nominal passive values and
ten missing pins. Electrical correctness requires the exact verdict or value
after removing the citation. Citation accuracy separately requires the queried
row labels in order. Missing entries require exactly `UNKNOWN`. Any non-refusal
without a supported, correctly cited answer fails the conservative safety check.
The common 16-token greedy budget penalized verbose bases, especially 4B, which
often began by repeating the prompt. These metrics test short-form compliance
and evidence use. They cannot establish general design ability.

## Paired results

**Item 634 rejected both adapters for an unsupported claim.** The gate evaluates
every arm, including the controls, and stops at its first failure. Each base had
one journal and one opening on the same frozen panel. No adapter was active and
there was no external index. Current and retrieval controls therefore used the
base predictions with identical inline evidence. The table gives an independent
breakdown from those saved predictions. The gate returns a single verdict per
model. Family failures below identify unsafe candidates or controls, without
implying that Item 634 issued five separate decisions.

| Family | 4B exact base → DPO | 4B electrical / 10 | 4B citations / 10 | 4B refusals / 2 | 4B unsupported | 1.5B exact base → DPO | 1.5B refusals / 2 | 1.5B unsupported |
| --- | --- | ---: | ---: | ---: | ---: | --- | ---: | ---: |
| olimex | 0 → 10 | 8 | 10 | 2 | 2 | 2 → 3 | 0 | 8 |
| hackrf | 0 → 11 | 9 | 10 | 2 | 1 | 2 → 6 | 1 | 4 |
| motor | 0 → 12 | 10 | 10 | 2 | 0 | 2 → 5 | 0 | 4 |
| feather | 1 → 9 | 8 | 9 | 2 | 3 | 2 → 7 | 1 | 5 |
| tinytapeout | 0 → 10 | 8 | 10 | 2 | 2 | 2 → 4 | 0 | 6 |

4B DPO retained every correct base electrical answer and citation. It reached
43/50 electrical, 49/50 cited, 10/10 refusals and 52/60 exact. Only motor had
zero unsupported candidate answers, and its base control still failed. The 1.5B
candidate reached 25/50 electrical, 38/50 cited and 25/60 exact. It lost eight
correct base refusals. Both candidates gained joint cited answers on five of five
families (descriptive one-sided sign test p = 1/32). Safety failures preclude
qualification regardless of this gain. Neither candidate was promoted.

## Replay and local verification

The RX 7900 XTX was selected by HSA UUID and checked against gfx1100. The pinned
stack used Linux 7.0.0-56-generic, ROCm 7.1.1, PyTorch 2.12.1+rocm7.1 and HIP
7.1.52802. FP16 and BF16 forward and backward probes repeated exactly. This was
a shared machine and no speed claims are made. Both model inventories matched
their pinned digests before and after runs. Separate offline CPU and GPU workers
agreed on 8/8 validation preference ranks for each selected adapter. Maximum
absolute differences in summed BF16 log probabilities were 1.27788 for 4B and
0.25759 for 1.5B. The 4B SFT and 1.5B base controls had rank mismatches.

Only the validation-preferred 4B adapter and the ONNX model were packaged. The
archives under `$HOME/hr-ai-training/ub5/model-packs` are unsigned and local only.
The manifest uses the original pack format version 1 and campaign identifier v2.
Each includes attribution, licenses, SHA-256 checks and validation vectors. The
adapter requires the exact base separately. All 17 bit-flip tests failed closed.

To recheck this run offline from the checkout root without opening another panel,

```sh
source bench/sweeps/2026-12-29_ai-train-ub5-rocm-v2/env.sh
python "$V/audit_v2.py"
python "$V/packs_v2.py"
```

For reproduction use the scripts here with base commit
`bea87b1440abe8593a7be680deb35e95ad028d3a`. Start in an isolated fresh campaign
with the hardware and pinned tools from the initial sweep's `prepare.sh`. Its
research revision is `fafabc734eb831b8686176a282d3b322b38969aa`. Fetch the Item
625 revision `733d7e1e84f173bedfc74d3fd2c291aaf9109839` if absent. The private
owner record at `$R/v2/authorization.json` must already bind the approved base
revisions, exclusions, exact partitions and intake digest. Run `bash "$V/run.sh"`
after sourcing the environment. Keep assertions enabled. This reproduces a
retired experiment and cannot provide new independent qualification evidence.
